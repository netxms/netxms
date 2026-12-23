/*
** NetXMS - Network Management System
** Copyright (C) 2026 Raden Solutions
**
** This program is free software; you can redistribute it and/or modify
** it under the terms of the GNU General Public License as published by
** the Free Software Foundation; either version 2 of the License, or
** (at your option) any later version.
**
** This program is distributed in the hope that it will be useful,
** but WITHOUT ANY WARRANTY; without even the implied warranty of
** MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
** GNU General Public License for more details.
**
** You should have received a copy of the GNU General Public License
** along with this program; if not, write to the Free Software
** Foundation, Inc., 675 Mass Ave, Cambridge, MA 02139, USA.
**
** File: object_changes.cpp
**
**/

#include "webapi.h"
#include <nms_users.h>
#include <unordered_set>

#define DEBUG_TAG L"webapi.objects.changes"

/**
 * Delay (milliseconds) between first queued change and sending of changes to client. All changes of an object
 * within this period are sent once.
 */
#define FLUSH_DELAY     1000

/**
 * Interval (milliseconds) of "sync" messages and checks of session's user account
 */
#define SYNC_INTERVAL   30000

/**
 * Maximum number of objects queued for single "changes" message. When more objects change before changes are
 * sent, queue is dropped and client is told to resynchronize instead.
 */
#define MAX_PENDING_OBJECTS   1000

/**
 * Create entry for changed object: object summary with effective access rights of given user and IDs of parent
 * objects readable by that user
 */
static json_t *CreateChangedObjectEntry(const NetObj& object, uint32_t userId)
{
   json_t *entry = CreateObjectSummary(object, userId);
   json_t *parentIds = json_array();
   unique_ptr<SharedObjectArray<NetObj>> parents = object.getParents();
   for(int i = 0; i < parents->size(); i++)
   {
      NetObj *parent = parents->get(i);
      if (!parent->isDeleted() && !parent->isUnpublished() && parent->checkAccessRights(userId, OBJECT_ACCESS_READ))
         json_array_append_new(parentIds, json_integer(parent->getId()));
   }
   json_object_set_new(entry, "parentIds", parentIds);
   return entry;
}

/**
 * WebSocket session streaming changes of objects readable by session's user. Changes are coalesced and sent
 * as single "changes" message per flush; every "changes" and "sync" message carries server time from which
 * client should resynchronize with GET /v1/objects/changes after reconnect.
 */
class ObjectChangeSession : public WebSocketOutputSession, public enable_shared_from_this<ObjectChangeSession>
{
private:
   uint32_t m_userId;
   bool m_active;             // Session receives change notifications (client is connected)
   Mutex m_pendingLock;       // Protects pending object set and flags below
   HashSet<uint32_t> m_pendingObjects;
   HashSet<uint32_t> m_unverifiedObjects;   // Pending objects queued without known read access, skipped when sent if not readable
   bool m_flushScheduled;
   bool m_outOfSync;          // Pending object set overflowed
   Mutex m_sendLock;          // Serializes sending of changes

protected:
   virtual void onConnect() override;
   virtual void onDisconnect() override;

public:
   ObjectChangeSession(uint32_t userId) : m_pendingLock(MutexType::FAST), m_sendLock(MutexType::FAST)
   {
      m_userId = userId;
      m_active = false;
      m_flushScheduled = false;
      m_outOfSync = false;
   }

   void onObjectChange(const NetObj& object, bool accessChange);
   void sendChanges();
   void sync();
};

/**
 * Send pending changes (called on thread pool)
 */
static void SendChanges(const shared_ptr<ObjectChangeSession>& session)
{
   session->sendChanges();
}

/**
 * Synchronize session (called on thread pool)
 */
static void SyncSession(const shared_ptr<ObjectChangeSession>& session)
{
   session->sync();
}

/**
 * Remove session if client did not connect within token validity period
 */
static void ExpireSessionToken(const shared_ptr<ObjectChangeSession>& session)
{
   if (UnregisterWebSocketOutputSession(session->getToken()))
      nxlog_debug_tag(DEBUG_TAG, 4, L"Object change session cancelled: client did not connect within %d seconds", WS_OUTPUT_TOKEN_VALIDITY);
}

/**
 * Active sessions
 */
static SharedObjectArray<ObjectChangeSession> s_sessions;
static RWLock s_sessionsLock;
static std::atomic<int32_t> s_sessionCount(0);

/**
 * Start delivery of changes when client connects. Changes made at or after the time reported in "connected"
 * message are delivered through the socket; earlier changes can be read with GET /v1/objects/changes.
 */
void ObjectChangeSession::onConnect()
{
   LockGuard sendLockGuard(m_sendLock);

   time_t now = time(nullptr);
   s_sessionsLock.writeLock();
   s_sessions.add(shared_from_this());
   s_sessionCount++;
   s_sessionsLock.unlock();
   m_active = true;

   json_t *msg = json_object();
   json_object_set_new(msg, "type", json_string("connected"));
   json_object_set_new(msg, "time", json_time_string(now));
   sendMessage(msg);
   json_decref(msg);

   nxlog_debug_tag(DEBUG_TAG, 4, L"Object change session for user [%u] connected", m_userId);
}

/**
 * Stop delivery of changes when client disconnects
 */
void ObjectChangeSession::onDisconnect()
{
   m_active = false;
   s_sessionsLock.writeLock();
   for(int i = 0; i < s_sessions.size(); i++)
   {
      if (s_sessions.get(i) == this)
      {
         s_sessions.remove(i);
         s_sessionCount--;
         break;
      }
   }
   s_sessionsLock.unlock();
   nxlog_debug_tag(DEBUG_TAG, 4, L"Object change session for user [%u] disconnected", m_userId);
}

/**
 * Queue object change. Called on every object change (often with object locks held), so only object ID is queued here;
 * whether object is sent or reported as removed is decided when changes are sent. Changes of objects not readable by
 * session's user are ignored, except deletions and access changes (user may have lost access to that object).
 * Read access is checked here only if it is known without reading the parent list; objects with unknown access are
 * queued as unverified and are not reported as removed if they are not readable when changes are sent.
 */
void ObjectChangeSession::onObjectChange(const NetObj& object, bool accessChange)
{
   if (!m_active)
      return;

   bool verified = true;
   if (!accessChange && !object.isDeleted())
   {
      uint64_t rights;
      if (object.getKnownUserRights(m_userId, &rights))
      {
         if ((rights & OBJECT_ACCESS_READ) == 0)
            return;
      }
      else
      {
         verified = false;
      }
   }

   LockGuard lockGuard(m_pendingLock);
   if (m_outOfSync)
      return;  // Client will resynchronize anyway

   uint32_t id = object.getId();
   if (m_pendingObjects.size() >= MAX_PENDING_OBJECTS)
   {
      m_pendingObjects.clear();
      m_unverifiedObjects.clear();
      m_outOfSync = true;
   }
   else if (verified)
   {
      m_pendingObjects.put(id);
      m_unverifiedObjects.remove(id);
   }
   else if (!m_pendingObjects.contains(id))
   {
      m_pendingObjects.put(id);
      m_unverifiedObjects.put(id);
   }

   if (!m_flushScheduled)
   {
      m_flushScheduled = true;
      ThreadPoolScheduleRelative(g_clientThreadPool, FLUSH_DELAY, SendChanges, shared_from_this());
   }
}

/**
 * Send pending changes to client. Sends "outOfSync" message if pending object set overflowed, and "sync" message
 * if there are no pending changes.
 */
void ObjectChangeSession::sendChanges()
{
   LockGuard sendLockGuard(m_sendLock);

   // Time is taken before pending set is drained, so all changes made before that time are either sent now or were sent before
   time_t now = time(nullptr);

   m_pendingLock.lock();
   IntegerArray<uint32_t> objects(m_pendingObjects.size());
   auto it = m_pendingObjects.begin();
   while(it.hasNext())
      objects.add(*it.next());
   m_pendingObjects.clear();
   HashSet<uint32_t> unverifiedObjects(std::move(m_unverifiedObjects));
   bool outOfSync = m_outOfSync;
   m_outOfSync = false;
   m_flushScheduled = false;
   m_pendingLock.unlock();

   if (isDisconnected())
      return;

   json_t *msg = json_object();
   if (outOfSync)
   {
      nxlog_debug_tag(DEBUG_TAG, 5, L"Object change session for user [%u] is out of sync", m_userId);
      json_object_set_new(msg, "type", json_string("outOfSync"));
   }
   else
   {
      json_t *changedObjects = json_array();
      json_t *removedObjects = json_array();
      for(int i = 0; i < objects.size(); i++)
      {
         uint32_t id = objects.get(i);
         shared_ptr<NetObj> object = FindObjectById(id);
         if ((object == nullptr) || object->isDeleted() || !object->checkAccessRights(m_userId, OBJECT_ACCESS_READ))
         {
            // Object queued without known access may have never been visible to session's user
            if (!unverifiedObjects.contains(id))
               json_array_append_new(removedObjects, json_integer(id));
         }
         else if (!object->isUnpublished())
         {
            json_array_append_new(changedObjects, CreateChangedObjectEntry(*object, m_userId));
         }
      }

      // All pending objects could be skipped as not readable
      if ((json_array_size(changedObjects) == 0) && (json_array_size(removedObjects) == 0))
      {
         json_decref(changedObjects);
         json_decref(removedObjects);
         json_object_set_new(msg, "type", json_string("sync"));
         json_object_set_new(msg, "time", json_time_string(now));
      }
      else
      {
         json_object_set_new(msg, "type", json_string("changes"));
         json_object_set_new(msg, "time", json_time_string(now));
         json_object_set_new(msg, "objects", changedObjects);
         json_object_set_new(msg, "removed", removedObjects);
      }
   }
   sendMessage(msg);
   json_decref(msg);
}

/**
 * Periodic synchronization: close session if user account was disabled or deleted, otherwise send pending changes
 * or "sync" message
 */
void ObjectChangeSession::sync()
{
   wchar_t loginName[MAX_USER_NAME];
   uint64_t systemAccessRights;
   uint32_t rcc;
   if (!ValidateUserId(m_userId, loginName, &systemAccessRights, &rcc))
   {
      nxlog_debug_tag(DEBUG_TAG, 4, L"Object change session for user [%u] closed: user account is not valid anymore", m_userId);
      sendError("Access denied");
      return;
   }
   sendChanges();
}

/**
 * Periodic synchronization of all active sessions
 */
static void SyncObjectChangeSessions()
{
   s_sessionsLock.readLock();
   for(int i = 0; i < s_sessions.size(); i++)
   {
      ThreadPoolExecute(g_clientThreadPool, SyncSession, s_sessions.getShared(i));
   }
   s_sessionsLock.unlock();

   ThreadPoolScheduleRelative(g_mainThreadPool, SYNC_INTERVAL, SyncObjectChangeSessions);
}

/**
 * Start periodic synchronization of object change sessions
 */
void InitObjectChangeSessions()
{
   ThreadPoolScheduleRelative(g_mainThreadPool, SYNC_INTERVAL, SyncObjectChangeSessions);
}

/**
 * Module hook for object changes
 */
void OnObjectChange(const NetObj& object, bool accessChange)
{
   if (s_sessionCount.load() == 0)
      return;

   s_sessionsLock.readLock();
   for(int i = 0; i < s_sessions.size(); i++)
      s_sessions.get(i)->onObjectChange(object, accessChange);
   s_sessionsLock.unlock();
}

/**
 * Handler for POST /v1/objects/changes/stream - start streaming of object changes, returns WebSocket connection token
 */
int H_ObjectChangeStreamCreate(Context *context)
{
   auto session = make_shared<ObjectChangeSession>(context->getUserId());
   uuid token = RegisterWebSocketOutputSession(session);

   // Remove session if client does not connect within token validity period
   ThreadPoolScheduleRelative(g_mainThreadPool, WS_OUTPUT_TOKEN_VALIDITY * 1000, ExpireSessionToken, session);

   json_t *response = CreateWebSocketOutputResponse(token, "/v1/objects/changes/stream");
   context->setResponseData(response);
   json_decref(response);
   return 201;
}

/**
 * WebSocket connection handler for /v1/objects/changes/stream/:token
 */
void WS_ObjectChangeStreamConnect(void *cls, MHD_Connection *connection, void *con_cls, const char *extra_in, size_t extra_in_size,
         MHD_socket sock, MHD_UpgradeResponseHandle *responseHandle)
{
   ConnectWebSocketOutputSession(static_cast<Context*>(cls), sock, responseHandle);
}

/**
 * Handler for GET /v1/objects/changes - objects readable by user and changed at or after given time.
 * Query parameters: since (required), rootObject (only objects below given object), class (comma separated list).
 */
int H_ObjectChanges(Context *context)
{
   const char *sinceParam = context->getQueryParameter("since");
   if (sinceParam == nullptr)
   {
      context->setErrorResponse("Missing \"since\" parameter");
      return 400;
   }
   time_t since = ParseTimestamp(sinceParam, -1);
   if (since == -1)
   {
      context->setErrorResponse("Invalid \"since\" parameter");
      return 400;
   }

   uint32_t rootObjectId = context->getQueryParameterAsUInt32("rootObject");
   if (rootObjectId != 0)
   {
      shared_ptr<NetObj> rootObject = FindObjectById(rootObjectId);
      if ((rootObject == nullptr) || rootObject->isDeleted())
         return 404;
      if (!rootObject->checkAccessRights(context->getUserId(), OBJECT_ACCESS_READ))
         return 403;
   }

   std::unordered_set<int> classFilter;
   const char *classFilterParam = context->getQueryParameter("class");
   if (classFilterParam != nullptr)
   {
      String(classFilterParam, "UTF8").split(L",", true,
         [&classFilter] (const String& className) -> void
         {
            int n = NetObj::getObjectClassByName(className);
            if (n != OBJECT_GENERIC)
               classFilter.insert(n);
         });
      if (classFilter.empty())
      {
         context->setErrorResponse("Invalid \"class\" parameter");
         return 400;
      }
   }

   // Time is taken before objects are scanned, so object changed during scan will be returned again on next call
   time_t now = time(nullptr);

   uint32_t userId = context->getUserId();
   unique_ptr<SharedObjectArray<NetObj>> objects = g_idxObjectById.getObjects(
      [userId, since, rootObjectId, &classFilter] (NetObj *object) -> bool
      {
         return !object->isUnpublished() && !object->isDeleted() && (object->getTimeStamp() >= since) &&
                (classFilter.empty() || (classFilter.count(object->getObjectClass()) > 0)) &&
                ((rootObjectId == 0) || object->isParent(rootObjectId)) &&
                object->checkAccessRights(userId, OBJECT_ACCESS_READ);
      });

   json_t *changedObjects = json_array();
   for(int i = 0; i < objects->size(); i++)
      json_array_append_new(changedObjects, CreateChangedObjectEntry(*objects->get(i), userId));

   json_t *response = json_object();
   json_object_set_new(response, "time", json_time_string(now));
   json_object_set_new(response, "objects", changedObjects);
   context->setResponseData(response);
   json_decref(response);
   return 200;
}
