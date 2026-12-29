/*
** NetXMS multiplatform core agent
** Copyright (C) 2003-2021 Raden Solutions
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
** File: notifications_sync.cpp
**
**/

#include "nxagentd.h"

#define DEBUG_TAG _T("notifications")
#define ONE_DAY (60 * 60 * 24)
#define SYNC_DATA_SIZE        100
#define SYNC_DATA_SIZE_TEXT   _T("100")

/**
 * Delay before next synchronization attempt after failure (milliseconds)
 */
#ifndef SYNC_RETRY_DELAY
#define SYNC_RETRY_DELAY      10000
#endif

/**
 * Number of consecutive synchronization attempts failed because of local database error after which
 * notifications held in memory are sent without storing them
 */
#define MAX_DATABASE_ERRORS   3

/**
 * Maximum number of unacknowledged traps held in memory per server. New trap added over the limit
 * pushes the oldest one to local database. Traps read from local database are not held when limit
 * is reached. Same limit is applied to notifications held because they cannot be stored.
 */
#define MAX_PENDING_TRAPS     100000

/**
 * First record ID for server not listed in local database. Database still can contain records for such
 * server (if list of servers cannot be read on startup), so ID is higher than any ID used by them.
 */
#define NEW_SERVER_RECORD_ID  0x40000000

/**
 * Offline data expiration time (in days)
 */
extern uint32_t g_dcOfflineExpirationTime;

/**
 * Notification processor queue
 */
ObjectQueue<NXCPMessage> g_notificationProcessorQueue(256, Ownership::True);
static THREAD s_notificationProcessorThread = INVALID_THREAD_HANDLE;

/**
 * Event ID generator. Server accepts event only if its ID is higher than ID of the last accepted event,
 * so IDs are assigned by notification processor thread in the order messages are taken from the queue.
 */
static uint64_t s_eventIdBase = static_cast<uint64_t>(time(nullptr)) << 32;
static uint32_t s_eventIdCounter = 0;

/**
 * Synchronization status
 */
enum class SyncStatus
{
   ONLINE = 0,
   SYNCHRONIZING = 1
};

/**
 * Trap sent to server but not yet acknowledged. Held so it can be re-delivered
 * (and deduplicated server-side) if the connection is lost before acknowledgement.
 */
struct PendingTrap
{
   uint64_t trapId;
   uint32_t recordId;    // ID of local database record this trap was read from, 0 if it was not stored
   NXCP_MESSAGE *data;   // serialized message, owned

   PendingTrap(uint64_t id, uint32_t dbRecordId, NXCP_MESSAGE *serializedData) : trapId(id), recordId(dbRecordId), data(serializedData) { }
   ~PendingTrap() { MemFree(data); }
};

/**
 * Server synchronization status. All attributes except server ID are protected by lock, which is not
 * held while message is being sent. Live notifications are sent only in ONLINE status, which is set
 * when all stored ones are sent.
 */
struct ServerRegistration
{
   const uint64_t serverId;
   Mutex lock;
   uint32_t recordId;
   SyncStatus status;
   bool syncRetryScheduled;
   int databaseErrors;                      // number of consecutive synchronization attempts failed because of database error
   int64_t sentRecordId;                    // stored records with ID up to this one are already sent but not deleted, -1 if there are none
   uint64_t acknowledgedTrapId;             // last high water mark reported by server
   uint32_t pendingTrapsSessionId;          // ID of session used for sending pending traps, 0 if they should be sent again
   ObjectArray<PendingTrap> pendingTraps;   // unacknowledged traps in the order they were sent
   ObjectArray<PendingTrap> unsavedTraps;   // notifications not stored because of database error, always newer than stored ones

   ServerRegistration(uint64_t id, uint32_t nextRecordId, SyncStatus initialStatus) : serverId(id), pendingTraps(64, 64, Ownership::True), unsavedTraps(0, 64, Ownership::True)
   {
      recordId = nextRecordId;
      status = initialStatus;
      syncRetryScheduled = false;
      databaseErrors = 0;
      sentRecordId = -1;
      acknowledgedTrapId = 0;
      pendingTrapsSessionId = 0;
   }

   void addPendingTrap(uint32_t sessionId, PendingTrap *trap)
   {
      pendingTrapsSessionId = sessionId;
      pendingTraps.add(trap);
   }

   /**
    * Make sure that record just added to database will be sent by next synchronization
    */
   void includeRecord(uint32_t id)
   {
      if (id <= sentRecordId)
         sentRecordId = static_cast<int64_t>(id) - 1;
   }

   bool isFromAcknowledgedRun(uint64_t trapId) const
   {
      return (trapId != 0) && ((trapId >> 32) == (acknowledgedTrapId >> 32));
   }

   bool isAcknowledged(uint64_t trapId) const
   {
      return isFromAcknowledgedRun(trapId) && (trapId <= acknowledgedTrapId);
   }

   /**
    * Count acknowledged traps in list of traps in the order they were sent: last trap covered by high
    * water mark reported by server and all traps before it. Upper 32 bits of trap ID identify agent process run, so
    * high water mark is compared only with traps from the same run.
    */
   int countAcknowledged(const ObjectArray<PendingTrap>& traps) const
   {
      int count = 0;
      for(int i = 0; i < traps.size(); i++)
      {
         uint64_t trapId = traps.get(i)->trapId;
         if (isAcknowledged(trapId))
            count = i + 1;
         else if (isFromAcknowledgedRun(trapId))
            break;
      }
      return count;
   }

   bool hasPendingTrapsFromOtherSession(uint32_t sessionId) const
   {
      return !pendingTraps.isEmpty() && (pendingTrapsSessionId != sessionId);
   }
};

/**
 * Registered servers. Lock protects only the list and is never held together with server's own lock.
 */
static SharedObjectArray<ServerRegistration> s_serverRegistrations(16, 16);
static Mutex s_serverRegistrationsLock;

/**
 * Find server registration by server ID. Should be called with s_serverRegistrationsLock held.
 */
static shared_ptr<ServerRegistration> FindServerRegistration(uint64_t serverId)
{
   for(int i = 0; i < s_serverRegistrations.size(); i++)
   {
      if (s_serverRegistrations.get(i)->serverId == serverId)
         return s_serverRegistrations.getShared(i);
   }
   return shared_ptr<ServerRegistration>();
}

/**
 * Find session for sending notifications to given server. Last registered session is used, because
 * server may have replaced older one after connection loss not detected by agent yet.
 */
static shared_ptr<CommSession> FindNotificationSession(uint64_t serverId)
{
   LockGuard lockGuard(g_sessionLock);
   for(int i = g_sessions.size() - 1; i >= 0; i--)
   {
      CommSession *session = g_sessions.get(i);
      if ((session->getServerId() == serverId) && session->canAcceptTraps())
         return g_sessions.getShared(i);
   }
   return shared_ptr<CommSession>();
}

/**
 * Save serialized notification message to local database for later synchronization.
 * Does not take ownership of rawMessage.
 */
static bool SaveNotificationToDatabase(DB_HANDLE hdb, uint64_t serverId, uint32_t recordId, const NXCP_MESSAGE *rawMessage)
{
   char *base64Encoded = nullptr;
   base64_encode_alloc(reinterpret_cast<const char*>(rawMessage), ntohl(rawMessage->size), &base64Encoded);
   if (base64Encoded == nullptr)
      return false;

   bool success = false;
   DB_STATEMENT hStmt = DBPrepare(hdb, _T("INSERT OR REPLACE INTO notification_data (server_id,id,serialized_data) VALUES (?,?,?)"));
   if (hStmt != nullptr)
   {
      DBBind(hStmt, 1, DB_SQLTYPE_BIGINT, serverId);
      DBBind(hStmt, 2, DB_SQLTYPE_INTEGER, recordId);
      DBBind(hStmt, 3, DB_SQLTYPE_TEXT, DB_CTYPE_UTF8_STRING, base64Encoded, DB_BIND_DYNAMIC);
      success = DBExecute(hStmt);
      DBFreeStatement(hStmt);
   }
   else
   {
      MemFree(base64Encoded);
   }
   return success;
}

/**
 * Move list of traps to local database. On database error traps stay in the list with record IDs already
 * assigned. Should be called with server locked.
 */
static bool SaveTraps(DB_HANDLE hdb, ServerRegistration *server, ObjectArray<PendingTrap> *traps)
{
   int count = traps->size();
   if (count == 0)
      return true;

   for(int i = 0; i < count; i++)
   {
      PendingTrap *trap = traps->get(i);
      if (trap->recordId == 0)
         trap->recordId = server->recordId++;
   }

   bool success = DBBegin(hdb);
   if (success)
   {
      for(int i = 0; (i < count) && success; i++)
      {
         PendingTrap *trap = traps->get(i);
         success = SaveNotificationToDatabase(hdb, server->serverId, trap->recordId, trap->data);
      }
      if (success)
         success = DBCommit(hdb);
      else
         DBRollback(hdb);
   }

   if (success)
   {
      server->includeRecord(traps->get(0)->recordId);
      traps->clear();
      nxlog_debug_tag(DEBUG_TAG, 4, _T("SaveTraps: %d trap(s) persisted for server ") UINT64X_FMT(_T("016")), count, server->serverId);
   }
   else
   {
      nxlog_debug_tag(DEBUG_TAG, 4, _T("SaveTraps: cannot save %d trap(s) for server ") UINT64X_FMT(_T("016")), count, server->serverId);
   }
   return success;
}

/**
 * Switch server to SYNCHRONIZING status and move unacknowledged traps to local database. Traps read from
 * database are saved with their original record IDs, so they stay ahead of records not sent yet (server
 * does not accept trap with ID lower than already received). On database error traps stay in memory and
 * will be sent again before stored ones. Should be called with server locked.
 */
static bool SavePendingTraps(DB_HANDLE hdb, ServerRegistration *server)
{
   server->status = SyncStatus::SYNCHRONIZING;
   if (SaveTraps(hdb, server, &server->pendingTraps))
      return true;
   server->pendingTrapsSessionId = 0;
   return false;
}

/**
 * Release pending traps acknowledged by server. Should be called with server locked.
 */
static void ReleaseAcknowledgedTraps(ServerRegistration *server)
{
   int count = server->countAcknowledged(server->pendingTraps);
   for(int i = 0; i < count; i++)
      server->pendingTraps.remove(0);   // owned entry is destroyed, releasing serialized message
   if (count > 0)
      nxlog_debug_tag(DEBUG_TAG, 7, _T("ReleaseAcknowledgedTraps: released %d acknowledged trap(s) for server ") UINT64X_FMT(_T("016")) _T(" (high water mark ") UINT64_FMT _T(")"), count, server->serverId, server->acknowledgedTrapId);
}

/**
 * Process notifications - external subagent
 */
static void ExtSubagentLoaderNotificationProcessor()
{
   nxlog_debug_tag(DEBUG_TAG, 1, _T("Notification processor started"));
   while(true)
   {
      NXCPMessage *msg = g_notificationProcessorQueue.getOrBlock();
      if (msg == INVALID_POINTER_VALUE)
         break;

      nxlog_debug_tag(DEBUG_TAG, 8, _T("NotificationProcessor: sending message to master agent"));
      if (!SendMessageToMasterAgent(msg))
      {
         nxlog_debug_tag(DEBUG_TAG, 6, _T("NotificationProcessor: failed to send message to master agent"));
         if (g_notificationProcessorQueue.size() < 10000)
         {
            g_notificationProcessorQueue.insert(msg);
            msg = nullptr; // Prevent destruction
         }
      }
      delete msg;
   }
   nxlog_debug_tag(DEBUG_TAG, 1, _T("Notification processor stopped"));
}

static void NotificationSync(const shared_ptr<ServerRegistration>& server);

/**
 * Start synchronization of stored notifications
 */
static void StartNotificationSync(const shared_ptr<ServerRegistration>& server)
{
   if (IsShutdownInProgress())
      return;

   nxlog_debug_tag(DEBUG_TAG, 4, _T("StartNotificationSync: starting background sync for server ") UINT64X_FMT(_T("016")), server->serverId);
   TCHAR key[64];
   _sntprintf(key, 64, _T("NSync-") UINT64X_FMT(_T("016")), server->serverId);
   ThreadPoolExecuteSerialized(g_commThreadPool, key, NotificationSync, server);
}

/**
 * Retry synchronization of stored notifications after failure
 */
static void RetryNotificationSync(const shared_ptr<ServerRegistration>& server)
{
   LockGuard lockGuard(server->lock);
   server->syncRetryScheduled = false;
   StartNotificationSync(server);
}

/**
 * Schedule next synchronization attempt. Should be called with server locked.
 */
static void ScheduleNotificationSyncRetry(const shared_ptr<ServerRegistration>& server)
{
   if (!server->syncRetryScheduled)
   {
      nxlog_debug_tag(DEBUG_TAG, 4, _T("ScheduleNotificationSyncRetry: next synchronization attempt for server ") UINT64X_FMT(_T("016")) _T(" scheduled"), server->serverId);
      server->syncRetryScheduled = true;
      ThreadPoolScheduleRelative(g_commThreadPool, SYNC_RETRY_DELAY, RetryNotificationSync, server);
   }
}

/**
 * Send new notification to server, or save it to local database if it cannot be sent now
 */
static void SendNotification(const shared_ptr<ServerRegistration>& server, const NXCPMessage *msg)
{
   shared_ptr<CommSession> session;
   server->lock.lock();
   if (server->status == SyncStatus::ONLINE)
   {
      session = FindNotificationSession(server->serverId);

      // Traps not acknowledged on other session should be sent again before this one
      if ((session != nullptr) && server->hasPendingTrapsFromOtherSession(session->getId()))
         session.reset();
   }
   server->lock.unlock();

   bool sent = (session != nullptr) && session->sendMessage(msg);

   DB_HANDLE hdb = GetLocalDatabaseHandle();
   LockGuard lockGuard(server->lock);

   // If session was replaced during send, message is stored and sent again after older ones
   if (sent && (server->status == SyncStatus::ONLINE) && (FindNotificationSession(server->serverId) == session))
   {
      nxlog_debug_tag(DEBUG_TAG, 8, _T("NotificationSender: Notification message successfully forwarded to server"));
      // Messages without trap ID (syslog records, SNMP traps) are not acknowledged by server
      uint64_t trapId = msg->getFieldAsUInt64(VID_TRAP_ID);
      if ((trapId == 0) || !session->serverAcksTraps() || (hdb == nullptr))
         return;

      // Retain a copy until server acknowledges; saved to database if session is closed or replaced before that
      server->addPendingTrap(session->getId(), new PendingTrap(trapId, 0, msg->serialize(true)));
      if (server->isAcknowledged(trapId))
         ReleaseAcknowledgedTraps(server.get());   // acknowledgement was received before trap was added

      // Backpressure safety valve: spill oldest unacknowledged trap to database if buffer grows too large
      if (server->pendingTraps.size() > MAX_PENDING_TRAPS)
      {
         PendingTrap *trap = server->pendingTraps.get(0);
         uint32_t recordId = (trap->recordId != 0) ? trap->recordId : server->recordId++;
         bool saved = SaveNotificationToDatabase(hdb, server->serverId, recordId, trap->data);
         if (saved)
            server->includeRecord(recordId);
         server->pendingTraps.remove(0);
         nxlog_debug_tag(DEBUG_TAG, 5, _T("NotificationSender: pending trap buffer overflow for server ") UINT64X_FMT(_T("016")) _T(", oldest trap %s"),
            server->serverId, saved ? _T("spilled to database") : _T("cannot be saved and will not be sent again if lost"));
      }
      return;
   }

   if (hdb == nullptr)
      return;

   if (server->status == SyncStatus::ONLINE)
   {
      SavePendingTraps(hdb, server.get());
      StartNotificationSync(server);
   }

   // While there are unsaved notifications new ones are added after them, to keep correct order
   auto trap = new PendingTrap(msg->getFieldAsUInt64(VID_TRAP_ID), server->recordId++, msg->serialize(true));
   if (server->unsavedTraps.isEmpty() && SaveNotificationToDatabase(hdb, server->serverId, trap->recordId, trap->data))
   {
      nxlog_debug_tag(DEBUG_TAG, 6, _T("NotificationSender: Notification message saved to database"));
      delete trap;
      return;
   }

   nxlog_debug_tag(DEBUG_TAG, 6, _T("NotificationSender: Notification message cannot be saved to database and is held in memory"));
   server->unsavedTraps.add(trap);
   if (server->unsavedTraps.size() + server->pendingTraps.size() > MAX_PENDING_TRAPS)
   {
      server->unsavedTraps.remove(0);
      nxlog_debug_tag(DEBUG_TAG, 4, _T("NotificationSender: limit of notifications held in memory for server ") UINT64X_FMT(_T("016")) _T(" is reached, oldest unsaved one is dropped"), server->serverId);
   }
   ScheduleNotificationSyncRetry(server);
}

/**
 * Process notifications - master agent
 */
static void MasterNotificationProcessor()
{
   nxlog_debug_tag(DEBUG_TAG, 1, _T("Notification processor started"));
   while(true)
   {
      NXCPMessage *msg = g_notificationProcessorQueue.getOrBlock();
      if (msg == INVALID_POINTER_VALUE)
         break;

      nxlog_debug_tag(DEBUG_TAG, 6, _T("NotificationProcessor: new message received"));

      uint64_t targetServerId = msg->getFieldAsUInt64(VID_SERVER_ID);
      if (msg->getCode() == CMD_TRAP)
         msg->setField(VID_TRAP_ID, s_eventIdBase | static_cast<uint64_t>(++s_eventIdCounter));

      SharedObjectArray<ServerRegistration> servers;
      s_serverRegistrationsLock.lock();
      nxlog_debug_tag(DEBUG_TAG, 8, _T("NotificationProcessor: Server count: %d"), s_serverRegistrations.size());
      for(int i = 0; i < s_serverRegistrations.size(); i++)
      {
         if ((targetServerId == 0) || (s_serverRegistrations.get(i)->serverId == targetServerId))
            servers.add(s_serverRegistrations.getShared(i));
      }
      s_serverRegistrationsLock.unlock();

      for(int i = 0; i < servers.size(); i++)
         SendNotification(servers.getShared(i), msg);

      delete msg;
   }
   nxlog_debug_tag(DEBUG_TAG, 1, _T("Notification processor stopped"));
}

/**
 * Result of sending block of stored notifications
 */
enum class SyncResult
{
   COMPLETED,
   MORE_RECORDS,
   STOPPED
};

/**
 * Delete stored records that were sent but not deleted because of database error. Should be called with
 * server locked.
 */
static bool DeleteSentRecords(DB_HANDLE hdb, const shared_ptr<ServerRegistration>& server)
{
   if (server->sentRecordId < 0)
      return true;

   TCHAR query[256];
   _sntprintf(query, 256, _T("DELETE FROM notification_data WHERE server_id=") UINT64_FMT _T(" AND id<=") INT64_FMT, server->serverId, server->sentRecordId);
   if (!DBQuery(hdb, query))
   {
      ScheduleNotificationSyncRetry(server);
      return false;
   }
   server->sentRecordId = -1;
   return true;
}

/**
 * Send notifications that cannot be stored in local database directly from memory. After that they are added to
 * the list of unacknowledged ones.
 */
static SyncResult SendHeldTraps(const shared_ptr<ServerRegistration>& server, const shared_ptr<CommSession>& session, ObjectArray<PendingTrap> *traps)
{
   nxlog_debug_tag(DEBUG_TAG, 4, _T("NotificationSync: local database error, sending %d notification(s) for server ") UINT64X_FMT(_T("016")) _T(" from memory"), traps->size(), server->serverId);

   bool success = true;
   for(int i = 0; (i < traps->size()) && success; i++)
   {
      NXCPMessage *msg = NXCPMessage::deserialize(traps->get(i)->data);
      if (msg != nullptr)
      {
         success = session->sendMessage(msg);
         delete msg;
      }
   }

   LockGuard lockGuard(server->lock);

   // After send failure or session change all notifications are kept to be sent again
   bool sessionReplaced = (FindNotificationSession(server->serverId) != session);
   bool delivered = success && !sessionReplaced;
   traps->setOwner(Ownership::False);
   for(int i = 0; i < traps->size(); i++)
   {
      PendingTrap *trap = traps->get(i);
      if (!delivered || (session->serverAcksTraps() && (trap->trapId != 0)))
         server->pendingTraps.add(trap);
      else
         delete trap;
   }
   server->pendingTrapsSessionId = delivered ? session->getId() : 0;
   ReleaseAcknowledgedTraps(server.get());

   if (!success && !sessionReplaced)
   {
      ScheduleNotificationSyncRetry(server);
      return SyncResult::STOPPED;
   }
   return SyncResult::MORE_RECORDS;
}

/**
 * Send next block of stored notifications to server. Server status is changed to ONLINE when there are
 * no more stored notifications. If local database fails repeatedly, notifications held in memory are sent
 * without storing them, and status is changed to ONLINE even if stored ones cannot be read.
 */
static SyncResult SendStoredNotifications(DB_HANDLE hdb, const shared_ptr<ServerRegistration>& server)
{
   TCHAR query[256];
   DB_RESULT result = nullptr;
   shared_ptr<CommSession> session;
   ObjectArray<PendingTrap> heldTraps(0, 64, Ownership::True);
   uint32_t firstId = 0, blockLastId = 0;
   int64_t previousSentRecordId = -1;

   {
      LockGuard lockGuard(server->lock);
      if (server->status == SyncStatus::ONLINE)
      {
         DeleteSentRecords(hdb, server);
         return SyncResult::STOPPED;
      }

      session = FindNotificationSession(server->serverId);

      bool saved = SaveTraps(hdb, server.get(), &server->unsavedTraps);
      if (((session == nullptr) || server->hasPendingTrapsFromOtherSession(session->getId())) && !SavePendingTraps(hdb, server.get()))
         saved = false;
      if (!saved)
      {
         server->databaseErrors++;
         if ((session == nullptr) || (server->databaseErrors < MAX_DATABASE_ERRORS))
         {
            ScheduleNotificationSyncRetry(server);
            return SyncResult::STOPPED;
         }
      }

      if (session == nullptr)
         return SyncResult::STOPPED;   // will be started again when server enables traps on new session

      if (server->hasPendingTrapsFromOtherSession(session->getId()))
      {
         heldTraps.swap(server->pendingTraps);   // older than stored ones, so should be sent first
      }
      else
      {
         _sntprintf(query, 256, _T("SELECT serialized_data,id FROM notification_data WHERE server_id=") UINT64_FMT _T(" AND id>") INT64_FMT _T(" ORDER BY id LIMIT ") SYNC_DATA_SIZE_TEXT,
            server->serverId, server->sentRecordId);
         result = DBSelect(hdb, query);
         if (result == nullptr)
         {
            server->databaseErrors++;
            if (server->databaseErrors < MAX_DATABASE_ERRORS)
            {
               ScheduleNotificationSyncRetry(server);
               return SyncResult::STOPPED;
            }
            nxlog_write_tag(NXLOG_WARNING, DEBUG_TAG, _T("Stored notifications for server ") UINT64X_FMT(_T("016")) _T(" cannot be read from local database, only new ones will be sent"), server->serverId);
         }
         else if (saved)
         {
            server->databaseErrors = 0;
         }

         int count = (result != nullptr) ? DBGetNumRows(result) : 0;
         if (count > 0)
         {
            firstId = DBGetFieldULong(result, 0, 1);
            blockLastId = DBGetFieldULong(result, count - 1, 1);
            previousSentRecordId = server->sentRecordId;
            server->sentRecordId = blockLastId;
         }
         else if (!server->unsavedTraps.isEmpty())
         {
            DBFreeResult(result);
            heldTraps.swap(server->unsavedTraps);
         }
         else
         {
            server->status = SyncStatus::ONLINE;
            if ((result != nullptr) && DeleteSentRecords(hdb, server) && server->pendingTraps.isEmpty())
               server->recordId = 1;
            DBFreeResult(result);
            return SyncResult::COMPLETED;
         }
      }
   }

   if (!heldTraps.isEmpty())
      return SendHeldTraps(server, session, &heldTraps);

   bool success = true;
   ObjectArray<PendingTrap> sentTraps(SYNC_DATA_SIZE, 16, Ownership::True);
   int count = DBGetNumRows(result);
   uint32_t lastId = blockLastId;
   for(int i = 0; (i < count) && success; i++)
   {
      // Stored record is usable only if it decodes into complete NXCP message
      char *base64Msg = DBGetFieldUTF8(result, i, 0, nullptr, 0);
      char *rawMsg = nullptr;
      size_t outlen = 0;
      NXCPMessage *msg = nullptr;
      if ((base64Msg != nullptr) && base64_decode_alloc(base64Msg, strlen(base64Msg), &rawMsg, &outlen) && (rawMsg != nullptr) &&
          (outlen >= NXCP_HEADER_SIZE) && (ntohl(reinterpret_cast<NXCP_MESSAGE*>(rawMsg)->size) <= outlen))
      {
         msg = NXCPMessage::deserialize(reinterpret_cast<NXCP_MESSAGE*>(rawMsg));
      }
      MemFree(base64Msg);
      MemFree(rawMsg);
      if (msg != nullptr)
      {
         success = session->sendMessage(msg);
         uint64_t trapId = msg->getFieldAsUInt64(VID_TRAP_ID);
         if (success && session->serverAcksTraps() && (trapId != 0))
            sentTraps.add(new PendingTrap(trapId, DBGetFieldULong(result, i, 1), msg->serialize(true)));
         delete msg;
      }
      else
      {
         // Record cannot be sent, it will be deleted together with sent ones
         nxlog_debug_tag(DEBUG_TAG, 1, _T("NotificationSync: stored record %u cannot be decoded and is dropped"), DBGetFieldULong(result, i, 1));
      }
   }
   DBFreeResult(result);

   LockGuard lockGuard(server->lock);

   // After send failure or session change only records up to last trap acknowledged by server are
   // deleted, next block will start from remaining ones
   bool sessionReplaced = (FindNotificationSession(server->serverId) != session);
   bool deleteRecords = true;   // record ID cannot be used as indicator because older agent versions could store record with ID 0
   if (!success || sessionReplaced)
   {
      int acknowledgedCount = server->countAcknowledged(sentTraps);
      if (acknowledgedCount > 0)
         lastId = sentTraps.get(acknowledgedCount - 1)->recordId;
      else
         deleteRecords = false;
   }

   if (deleteRecords)
   {
      // Records with lower IDs could be added by SavePendingTraps() during send
      nxlog_debug_tag(DEBUG_TAG, 7, _T("NotificationSync: Delete records with ID from %u to %u for server ") UINT64X_FMT(_T("016")), firstId, lastId, server->serverId);
      _sntprintf(query, 256, _T("DELETE FROM notification_data WHERE server_id=") UINT64_FMT _T(" AND id BETWEEN %u AND %u"), server->serverId, firstId, lastId);
      if (!DBQuery(hdb, query))
      {
         nxlog_debug_tag(DEBUG_TAG, 4, _T("NotificationSync: cannot delete sent records for server ") UINT64X_FMT(_T("016")), server->serverId);
         previousSentRecordId = lastId;   // these records should not be sent again
      }
   }

   // Different value means that unacknowledged traps were moved back to database during send
   if (server->sentRecordId == blockLastId)
      server->sentRecordId = previousSentRecordId;

   if (sessionReplaced)
      return SyncResult::MORE_RECORDS;

   if (!success)
   {
      ScheduleNotificationSyncRetry(server);
      return SyncResult::STOPPED;
   }

   while(!sentTraps.isEmpty() && (server->pendingTraps.size() < MAX_PENDING_TRAPS))
   {
      server->addPendingTrap(session->getId(), sentTraps.get(0));
      sentTraps.unlink(0);
   }
   if (!sentTraps.isEmpty())
      nxlog_debug_tag(DEBUG_TAG, 4, _T("NotificationSync: %d trap(s) sent to server ") UINT64X_FMT(_T("016")) _T(" will not be sent again if lost, limit of unacknowledged traps is reached"), sentTraps.size(), server->serverId);
   ReleaseAcknowledgedTraps(server.get());   // acknowledgement could be received before traps were added
   return SyncResult::MORE_RECORDS;
}

/**
 * Synchronize stored notifications with server
 */
static void NotificationSync(const shared_ptr<ServerRegistration>& server)
{
   DB_HANDLE hdb = GetLocalDatabaseHandle();
   if (hdb == nullptr)
      return;

   nxlog_debug_tag(DEBUG_TAG, 1, _T("Notification synchronization started"));

   SyncResult result = SyncResult::MORE_RECORDS;
   while(!IsShutdownInProgress() && (result == SyncResult::MORE_RECORDS))
      result = SendStoredNotifications(hdb, server);

   if (result == SyncResult::COMPLETED)
   {
      nxlog_debug_tag(DEBUG_TAG, 4, _T("Vacuum local database"));
      DBQuery(hdb, _T("VACUUM"));
   }

   nxlog_debug_tag(DEBUG_TAG, 1, _T("Notification synchronization finished"));
}

/**
 * Update server registration record in database
 */
static void UpdateServerRegistration(uint64_t serverId, time_t lastConnect)
{
   DB_HANDLE hdb = GetLocalDatabaseHandle();
   if (hdb == nullptr)
      return;

   DB_STATEMENT hStmt;
   if (IsDatabaseRecordExist(hdb, _T("notification_servers"), _T("server_id"), serverId))
      hStmt = DBPrepare(hdb, _T("UPDATE notification_servers SET last_connection_time=? WHERE server_id=?"));
   else
      hStmt = DBPrepare(hdb, _T("INSERT INTO notification_servers (last_connection_time,server_id) VALUES (?,?)"));
   if (hStmt != nullptr)
   {
      DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, static_cast<uint32_t>(lastConnect));
      DBBind(hStmt, 2, DB_SQLTYPE_BIGINT, serverId);
      DBExecute(hStmt);
      DBFreeStatement(hStmt);
   }
}

/**
 * Remove old server information
 */
static void NotificationHousekeeper()
{
   DB_HANDLE hdb = GetLocalDatabaseHandle();
   if (hdb == nullptr)
      return;

   nxlog_debug_tag(DEBUG_TAG, 1, _T("Notification housekeeper started"));
   DB_RESULT result = DBSelect(hdb, _T("SELECT server_id,last_connection_time FROM notification_servers"));
   time_t now = time(nullptr);
   if (result != nullptr)
   {
      int count = DBGetNumRows(result);
      for(int i = 0; i < count; i++)
      {
         uint64_t serverId = DBGetFieldUInt64(result, i, 0);
         time_t lastConnectionTime = DBGetFieldULong(result, i, 1);
         time_t retentionTimeInSec = g_dcOfflineExpirationTime * ONE_DAY;
         if ((now - lastConnectionTime) >  retentionTimeInSec)
         {
            // remove server from the list
            s_serverRegistrationsLock.lock();
            for(int j = 0; j < s_serverRegistrations.size(); j++)
               if (s_serverRegistrations.get(j)->serverId == serverId)
               {
                  s_serverRegistrations.remove(j);
                  break;
               }
            s_serverRegistrationsLock.unlock();

            // delete from database
            nxlog_debug_tag(DEBUG_TAG, 5, _T("Delete old notifications for server ") UINT64X_FMT(_T("016")), serverId);
            if (DBBegin(hdb))
            {
               TCHAR query[256];
               _sntprintf(query, 256, _T("DELETE FROM notification_servers WHERE server_id=") UINT64_FMT, serverId);
               bool success = DBQuery(hdb, query);
               if (success)
               {
                  _sntprintf(query, 256, _T("DELETE FROM notification_data WHERE server_id=") UINT64_FMT, serverId);
                  success = DBQuery(hdb, query);
               }
               if (success)
                  DBCommit(hdb);
               else
                  DBRollback(hdb);
            }
         }
      }
      DBFreeResult(result);
   }

   // Update last connection time for all connected sessions
   g_sessionLock.lock();
   for(int i = 0; i < g_sessions.size(); i++)
   {
      CommSession *session = g_sessions.get(i);
      if (session->canAcceptTraps())
      {
         UpdateServerRegistration(session->getServerId(), now);
      }
   }
   g_sessionLock.unlock();
   ThreadPoolScheduleRelative(g_commThreadPool, ONE_DAY * 1000, NotificationHousekeeper);
   nxlog_debug_tag(DEBUG_TAG, 1, _T("Notification housekeeper execution completed"));
}

/**
 * Register session for notification processing
 */
void RegisterSessionForNotifications(const shared_ptr<CommSession>& session)
{
   time_t now = time(nullptr);
   UpdateServerRegistration(session->getServerId(), now);

   DB_HANDLE hdb = GetLocalDatabaseHandle();

   s_serverRegistrationsLock.lock();
   shared_ptr<ServerRegistration> server = FindServerRegistration(session->getServerId());
   if (server == nullptr)
   {
      nxlog_debug_tag(DEBUG_TAG, 4, _T("RegisterSessionForNotifications: registering new server ") UINT64X_FMT(_T("016")), session->getServerId());
      server = make_shared<ServerRegistration>(session->getServerId(), NEW_SERVER_RECORD_ID, (hdb != nullptr) ? SyncStatus::SYNCHRONIZING : SyncStatus::ONLINE);
      s_serverRegistrations.add(server);
   }
   s_serverRegistrationsLock.unlock();

   if (hdb == nullptr)
   {
      // Without local database there is nothing to synchronize, so server stays online
      nxlog_debug_tag(DEBUG_TAG, 4, _T("RegisterSessionForNotifications: synchronization for server ") UINT64X_FMT(_T("016")) _T(" is not needed because local database is not available"), session->getServerId());
      return;
   }

   // New traps are stored until synchronization is completed, so unacknowledged ones should be stored first
   LockGuard lockGuard(server->lock);
   SavePendingTraps(hdb, server.get());
   StartNotificationSync(server);
}

/**
 * Process cumulative trap acknowledgement from server
 */
void ProcessTrapAcknowledgement(uint64_t serverId, uint64_t highWaterMarkId)
{
   s_serverRegistrationsLock.lock();
   shared_ptr<ServerRegistration> server = FindServerRegistration(serverId);
   s_serverRegistrationsLock.unlock();
   if (server == nullptr)
      return;

   LockGuard lockGuard(server->lock);
   server->acknowledgedTrapId = highWaterMarkId;
   ReleaseAcknowledgedTraps(server.get());
}

/**
 * Persist traps that were delivered to a server but not yet acknowledged. Called when the
 * session is closing. Unacknowledged traps are sent again over another connected session of the
 * same server, or after reconnect (server drops those already received from the same agent run).
 */
void FlushPendingNotifications(uint64_t serverId, uint32_t sessionId)
{
   DB_HANDLE hdb = GetLocalDatabaseHandle();
   if (hdb == nullptr)
      return;

   s_serverRegistrationsLock.lock();
   shared_ptr<ServerRegistration> server = FindServerRegistration(serverId);
   s_serverRegistrationsLock.unlock();
   if (server == nullptr)
      return;

   LockGuard lockGuard(server->lock);
   if (server->pendingTraps.isEmpty() || (server->pendingTrapsSessionId != sessionId))
      return;

   SavePendingTraps(hdb, server.get());
   StartNotificationSync(server);
}

/**
 * Start notification processor
 */
void StartNotificationProcessor()
{
   if (g_dwFlags & AF_SUBAGENT_LOADER)
   {
      s_notificationProcessorThread = ThreadCreateEx(ExtSubagentLoaderNotificationProcessor);
   }
   else
   {
      DB_HANDLE hdb = GetLocalDatabaseHandle();
      if(hdb != nullptr)
      {
         DB_RESULT result = DBSelect(hdb, _T("SELECT server_id,coalesce((SELECT max(id) FROM notification_data d WHERE d.server_id=s.server_id),0) AS notification_id FROM notification_servers s"));
         if (result != nullptr)
         {
            int count = DBGetNumRows(result);
            for(int i = 0; i < count; i++)
            {
               s_serverRegistrations.add(make_shared<ServerRegistration>(DBGetFieldUInt64(result, i, 0), DBGetFieldULong(result, i, 1) + 1, SyncStatus::SYNCHRONIZING));
            }
            DBFreeResult(result);
         }
      }
      nxlog_debug_tag(DEBUG_TAG, 4, _T("StartNotificationProcessor: Loaded %d servers"), s_serverRegistrations.size());

      s_notificationProcessorThread = ThreadCreateEx(MasterNotificationProcessor);
      ThreadPoolExecute(g_commThreadPool, NotificationHousekeeper);
   }
}

/**
 * Stop notification processor
 */
void StopNotificationProcessor()
{
   nxlog_debug_tag(DEBUG_TAG, 5, _T("Waiting for notification processor termination"));
   g_notificationProcessorQueue.setShutdownMode();
   ThreadJoin(s_notificationProcessorThread);
}

/**
 * Put message to notification queue. Ownership will be taken by the queue.
 */
void QueueNotificationMessage(NXCPMessage *msg)
{
   msg->setField(VID_ZONE_UIN, g_zoneUIN);
   g_notificationProcessorQueue.put(msg);
}

/**
 * Handler for notification information parameters
 */
LONG H_NotificationStats(const TCHAR *cmd, const TCHAR *arg, TCHAR *value, AbstractCommSession *session)
{
   ret_uint(value, static_cast<uint32_t>(g_notificationProcessorQueue.size()));
   return SYSINFO_RC_SUCCESS;
}
