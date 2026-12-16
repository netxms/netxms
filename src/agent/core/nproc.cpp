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
#define SYNC_RETRY_DELAY      10000

/**
 * Maximum number of unacknowledged traps held in memory per server before oldest
 * entries are spilled to local database (backpressure safety valve)
 */
#define MAX_PENDING_TRAPS     100000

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
 * Server synchronization status
 */
struct ServerRegistration
{
   uint64_t serverId;
   uint32_t recordId;
   SyncStatus status;
   bool syncRetryScheduled;
   uint32_t pendingTrapsSessionId;          // ID of session used for sending pending traps
   ObjectArray<PendingTrap> pendingTraps;   // unacknowledged traps in the order they were sent

   ServerRegistration() : pendingTraps(64, 64, Ownership::True)
   {
      serverId = 0;
      recordId = 1;
      status = SyncStatus::ONLINE;
      syncRetryScheduled = false;
      pendingTrapsSessionId = 0;
   }

   void addPendingTrap(uint32_t sessionId, PendingTrap *trap)
   {
      pendingTrapsSessionId = sessionId;
      pendingTraps.add(trap);
   }

   bool hasPendingTrapsFromOtherSession(uint32_t sessionId) const
   {
      return !pendingTraps.isEmpty() && (pendingTrapsSessionId != sessionId);
   }
};

/**
 * Server status
 */
static ObjectArray<ServerRegistration> s_serverSyncStatus(16, 16, Ownership::True);
static Mutex s_serverSyncStatusLock;

/**
 * Find server registration by server ID. Should be called with s_serverSyncStatusLock held.
 */
static ServerRegistration *FindServerRegistration(uint64_t serverId)
{
   for(int i = 0; i < s_serverSyncStatus.size(); i++)
   {
      ServerRegistration *server = s_serverSyncStatus.get(i);
      if (server->serverId == serverId)
         return server;
   }
   return nullptr;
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
   DB_STATEMENT hStmt = DBPrepare(hdb, _T("INSERT INTO notification_data (server_id,id,serialized_data) VALUES (?,?,?)"));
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
 * Move unacknowledged traps to local database. Traps read from database are saved with their original
 * record IDs, so they stay ahead of records not sent yet (server does not accept trap with ID lower
 * than already received). Should be called with s_serverSyncStatusLock held.
 */
static void SavePendingTraps(DB_HANDLE hdb, ServerRegistration *server)
{
   int count = server->pendingTraps.size();
   if (count == 0)
      return;

   for(int i = 0; i < count; i++)
   {
      PendingTrap *trap = server->pendingTraps.get(i);
      SaveNotificationToDatabase(hdb, server->serverId, (trap->recordId != 0) ? trap->recordId : server->recordId++, trap->data);
   }
   server->pendingTraps.clear();
   nxlog_debug_tag(DEBUG_TAG, 4, _T("SavePendingTraps: %d unacknowledged trap(s) persisted for server ") UINT64X_FMT(_T("016")), count, server->serverId);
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

static void StartNotificationSync(uint64_t serverId);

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
      uint64_t trapId = msg->getFieldAsUInt64(VID_TRAP_ID);

      s_serverSyncStatusLock.lock();
      nxlog_debug_tag(DEBUG_TAG, 8, _T("NotificationProcessor: Server count: %d"), s_serverSyncStatus.size());
      for(int i = 0; i < s_serverSyncStatus.size(); i++)
      {
         bool sent = false;
         bool held = false;   // true if delivered live and retained in pending buffer awaiting acknowledgement
         ServerRegistration *server = s_serverSyncStatus.get(i);
         if ((targetServerId != 0) && (server->serverId != targetServerId))
            continue;
         if (server->status == SyncStatus::ONLINE)
         {
            shared_ptr<CommSession> session = FindNotificationSession(server->serverId);

            // Traps not acknowledged on other session should be sent again before this one
            if ((session != nullptr) && !server->hasPendingTrapsFromOtherSession(session->getId()))
            {
               sent = session->sendMessage(msg);
               if (sent && session->serverAcksTraps())
               {
                  // Retain a copy until server acknowledges; flushed to database on disconnect if still unacknowledged
                  server->addPendingTrap(session->getId(), new PendingTrap(trapId, 0, msg->serialize(true)));
                  held = true;
               }
            }
         }

         // Backpressure safety valve: spill oldest unacknowledged trap to database if buffer grows too large
         if (held && (server->pendingTraps.size() > MAX_PENDING_TRAPS))
         {
            DB_HANDLE hdb = GetLocalDatabaseHandle();
            if (hdb != nullptr)
            {
               PendingTrap *trap = server->pendingTraps.get(0);
               SaveNotificationToDatabase(hdb, server->serverId, (trap->recordId != 0) ? trap->recordId : server->recordId++, trap->data);
            }
            server->pendingTraps.remove(0);
            nxlog_debug_tag(DEBUG_TAG, 5, _T("NotificationProcessor: pending trap buffer overflow for server ") UINT64X_FMT(_T("016")) _T(", oldest trap spilled to database"), server->serverId);
         }

         if (!sent)
         {
            DB_HANDLE hdb = GetLocalDatabaseHandle();
            if (hdb != nullptr)
            {
               if (server->status == SyncStatus::ONLINE)
               {
                  SavePendingTraps(hdb, server);
                  server->status = SyncStatus::SYNCHRONIZING;
                  StartNotificationSync(server->serverId);
               }
               NXCP_MESSAGE *rawMessage = msg->serialize(true);
               if (SaveNotificationToDatabase(hdb, server->serverId, server->recordId++, rawMessage))
                  nxlog_debug_tag(DEBUG_TAG, 6, _T("NotificationSender: Notification message saved to database"));
               MemFree(rawMessage);
            }
         }
         else
         {
            nxlog_debug_tag(DEBUG_TAG, 8, _T("NotificationSender: Notification message successfully forwarded to server"));
         }
      }
      s_serverSyncStatusLock.unlock();

      delete msg;
   }
   nxlog_debug_tag(DEBUG_TAG, 1, _T("Notification processor stopped"));
}

/**
 * Retry synchronization of stored notifications after failure
 */
static void RetryNotificationSync(const shared_ptr<CommSession>& failedSession)
{
   LockGuard lockGuard(s_serverSyncStatusLock);
   ServerRegistration *server = FindServerRegistration(failedSession->getServerId());
   if (server == nullptr)
      return;

   server->syncRetryScheduled = false;
   if (server->status == SyncStatus::SYNCHRONIZING)
      StartNotificationSync(server->serverId);
}

/**
 * Result of sending block of stored notifications
 */
enum class SyncResult
{
   COMPLETED,
   MORE_RECORDS,
   FAILED
};

/**
 * Send next block of stored notifications to server. Server status is changed to ONLINE when there are
 * no more stored notifications.
 */
static SyncResult SendStoredNotifications(DB_HANDLE hdb, CommSession *session)
{
   // Lock is held until sent records are deleted, so SavePendingTraps() can safely reuse their IDs
   LockGuard lockGuard(s_serverSyncStatusLock);

   ServerRegistration *server = FindServerRegistration(session->getServerId());
   if (server == nullptr)
      return SyncResult::FAILED;

   if (server->hasPendingTrapsFromOtherSession(session->getId()))
      SavePendingTraps(hdb, server);

   TCHAR query[256];
   _sntprintf(query, 256, _T("SELECT serialized_data,id FROM notification_data WHERE server_id=") UINT64_FMT _T(" ORDER BY id LIMIT ") SYNC_DATA_SIZE_TEXT, server->serverId);
   DB_RESULT result = DBSelect(hdb, query);
   bool success = (result != nullptr);
   int count = 0;
   if (success)
   {
      uint32_t lastId = 0;
      bool processed = false; // true if at least one record was sent or dropped as invalid
      count = DBGetNumRows(result);
      for(int i = 0; i < count; i++)
      {
         char *base64Msg = DBGetFieldUTF8(result, i, 0, nullptr, 0);
         char *rawMsg = nullptr;
         size_t outlen = 0;
         base64_decode_alloc(base64Msg, strlen(base64Msg), &rawMsg, &outlen);
         MemFree(base64Msg);

         uint32_t recordId = DBGetFieldULong(result, i, 1);
         NXCPMessage *msg = NXCPMessage::deserialize(reinterpret_cast<NXCP_MESSAGE*>(rawMsg));
         MemFree(rawMsg);
         if (msg != nullptr)
         {
            success = session->sendMessage(msg);
            // Messages without trap ID (syslog records, SNMP traps) are not acknowledged by server
            uint64_t trapId = msg->getFieldAsUInt64(VID_TRAP_ID);
            if (success && session->serverAcksTraps() && (trapId != 0) && (server->pendingTraps.size() < MAX_PENDING_TRAPS))
               server->addPendingTrap(session->getId(), new PendingTrap(trapId, recordId, msg->serialize(true)));
            delete msg;

            if (!success)
               break;
         }
         else
         {
            // Record cannot be sent, delete it together with sent ones
            nxlog_debug_tag(DEBUG_TAG, 1, _T("NotificationSync: failed to deserialize message"));
         }

         lastId = recordId;
         processed = true;
      }
      DBFreeResult(result);

      if (processed)
      {
         nxlog_debug_tag(DEBUG_TAG, 7, _T("NotificationSync: Delete records with ID below %u for server ") UINT64X_FMT(_T("016")), lastId, server->serverId);
         _sntprintf(query, 256, _T("DELETE FROM notification_data WHERE server_id=") UINT64_FMT _T(" AND id <=%u"), server->serverId, lastId);
         DBQuery(hdb, query);
      }
   }

   if (!success)
   {
      nxlog_debug_tag(DEBUG_TAG, 4, _T("NotificationSync: synchronization with server ") UINT64X_FMT(_T("016")) _T(" failed"), server->serverId);
      if (!server->syncRetryScheduled)
      {
         server->syncRetryScheduled = true;
         ThreadPoolScheduleRelative(g_commThreadPool, SYNC_RETRY_DELAY, RetryNotificationSync, session->self());
      }
      return SyncResult::FAILED;
   }

   if (count == SYNC_DATA_SIZE)
      return SyncResult::MORE_RECORDS;

   server->status = SyncStatus::ONLINE;
   if (server->pendingTraps.isEmpty())
      server->recordId = 1;
   return SyncResult::COMPLETED;
}

/**
 * Synchronize stored notifications with server
 */
static void NotificationSync(const shared_ptr<CommSession>& session)
{
   DB_HANDLE hdb = GetLocalDatabaseHandle();
   if (hdb == nullptr)
      return;

   nxlog_debug_tag(DEBUG_TAG, 1, _T("Notification synchronization started"));

   SyncResult result = SyncResult::MORE_RECORDS;
   while(!IsShutdownInProgress() && (result == SyncResult::MORE_RECORDS))
   {
      result = SendStoredNotifications(hdb, session.get());
      ThreadSleepMs(10);   // Let other threads acquire s_serverSyncStatusLock
   }

   if (!IsShutdownInProgress() && (result == SyncResult::COMPLETED))
   {
      nxlog_debug_tag(DEBUG_TAG, 4, _T("Vacuum local database"));
      DBQuery(hdb, _T("VACUUM"));
   }

   nxlog_debug_tag(DEBUG_TAG, 1, _T("Notification synchronization finished"));
}

/**
 * Start synchronization of stored notifications if server has connected session accepting traps
 */
static void StartNotificationSync(uint64_t serverId)
{
   shared_ptr<CommSession> session = FindNotificationSession(serverId);
   if (session == nullptr)
      return;

   nxlog_debug_tag(DEBUG_TAG, 4, _T("StartNotificationSync: starting background sync for server ") UINT64X_FMT(_T("016")), serverId);
   TCHAR key[64];
   _sntprintf(key, 64, _T("NSync-") UINT64X_FMT(_T("016")), serverId);
   ThreadPoolExecuteSerialized(g_commThreadPool, key, NotificationSync, session);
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
            s_serverSyncStatusLock.lock();
            for(int j = 0; j < s_serverSyncStatus.size(); j++)
               if (s_serverSyncStatus.get(j)->serverId == serverId)
               {
                  s_serverSyncStatus.remove(j);
                  break;
               }
            s_serverSyncStatusLock.unlock();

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

   LockGuard lockGuard(s_serverSyncStatusLock);
   ServerRegistration *server = FindServerRegistration(session->getServerId());
   if (server == nullptr)
   {
      nxlog_debug_tag(DEBUG_TAG, 4, _T("RegisterSessionForNotifications: registering new server ") UINT64X_FMT(_T("016")), session->getServerId());
      server = new ServerRegistration();
      server->serverId = session->getServerId();
      s_serverSyncStatus.add(server);
      return;
   }

   // New traps are stored until synchronization is completed, so unacknowledged ones should be stored first
   DB_HANDLE hdb = GetLocalDatabaseHandle();
   if (hdb != nullptr)
      SavePendingTraps(hdb, server);
   server->status = SyncStatus::SYNCHRONIZING;

   nxlog_debug_tag(DEBUG_TAG, 4, _T("RegisterSessionForNotifications: starting background sync for server ") UINT64X_FMT(_T("016")), session->getServerId());
   TCHAR key[64];
   _sntprintf(key, 64, _T("NSync-") UINT64X_FMT(_T("016")), session->getServerId());
   ThreadPoolExecuteSerialized(g_commThreadPool, key, NotificationSync, session);
}

/**
 * Process cumulative trap acknowledgement from server. Releases last pending trap covered by
 * high water mark reported by the server and all traps sent before it. Upper 32 bits of trap ID
 * identify agent process run, so high water mark is compared only with traps from the same run.
 * Messages without trap ID (syslog records, SNMP traps) at the head of the list are released by any
 * acknowledgement.
 */
void ProcessTrapAcknowledgement(uint64_t serverId, uint64_t highWaterMarkId)
{
   if (highWaterMarkId == 0)
      return;

   LockGuard lockGuard(s_serverSyncStatusLock);
   ServerRegistration *server = FindServerRegistration(serverId);
   if (server == nullptr)
      return;

   int count = 0;
   for(int i = 0; i < server->pendingTraps.size(); i++)
   {
      uint64_t trapId = server->pendingTraps.get(i)->trapId;
      if (trapId == 0)
      {
         if (count == i)
            count++;
      }
      else if ((trapId >> 32) == (highWaterMarkId >> 32))
      {
         if (trapId > highWaterMarkId)
            break;
         count = i + 1;
      }
   }

   for(int i = 0; i < count; i++)
      server->pendingTraps.remove(0);   // owned entry is destroyed, releasing serialized message
   if (count > 0)
      nxlog_debug_tag(DEBUG_TAG, 7, _T("ProcessTrapAcknowledgement: released %d acknowledged trap(s) for server ") UINT64X_FMT(_T("016")) _T(" (high water mark ") UINT64_FMT _T(")"), count, serverId, highWaterMarkId);
}

/**
 * Persist traps that were delivered to a server but not yet acknowledged. Called when the
 * session is closing. Unacknowledged traps are sent again over another connected session of the
 * same server, or after reconnect (server-side deduplication drops any that were actually processed).
 */
void FlushPendingNotifications(uint64_t serverId, uint32_t sessionId)
{
   DB_HANDLE hdb = GetLocalDatabaseHandle();
   if (hdb == nullptr)
      return;

   LockGuard lockGuard(s_serverSyncStatusLock);
   ServerRegistration *server = FindServerRegistration(serverId);
   if ((server == nullptr) || server->pendingTraps.isEmpty() || (server->pendingTrapsSessionId != sessionId))
      return;

   SavePendingTraps(hdb, server);
   if (server->status == SyncStatus::ONLINE)
   {
      server->status = SyncStatus::SYNCHRONIZING;
      StartNotificationSync(serverId);
   }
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
               auto s = new ServerRegistration();
               s->serverId = DBGetFieldUInt64(result, i, 0);
               s->recordId = DBGetFieldLong(result, i, 1) + 1;
               s->status = SyncStatus::SYNCHRONIZING;
               s_serverSyncStatus.add(s);
            }
            DBFreeResult(result);
         }
      }
      nxlog_debug_tag(DEBUG_TAG, 4, _T("StartNotificationProcessor: Loaded %d servers"), s_serverSyncStatus.size());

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
