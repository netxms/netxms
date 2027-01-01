/*
** NetXMS agent notification processor unit tests
** Copyright (C) 2026 Raden Solutions
*/

#include <nms_common.h>
#include <nms_util.h>
#include <nms_agent.h>
#include <testtools.h>
#include <netxms-version.h>
#include "nxagentd.h"

NETXMS_EXECUTABLE_HEADER(test-unit-notifications)

void RegisterSessionForNotifications(const shared_ptr<CommSession>& session);
void FlushPendingNotifications(uint64_t serverId, uint32_t sessionId);
void StartNotificationProcessor();
void StopNotificationProcessor();
void QueueNotificationMessage(NXCPMessage *msg);

/**
 * Server with permanently connected session, used to check that all queued messages are processed
 */
#define MARKER_SERVER_ID   _ULL(0xFFFF)

/**
 * Agent globals and functions used by notification processor
 */
uint32_t g_dwFlags = 0;
uint32_t g_dcOfflineExpirationTime = 10;
int32_t g_zoneUIN = 0;
SharedObjectArray<CommSession> g_sessions(16, 16);
Mutex g_sessionLock;
ThreadPool *g_commThreadPool = nullptr;

static DB_HANDLE s_db = nullptr;

DB_HANDLE GetLocalDatabaseHandle()
{
   return s_db;
}

bool SendMessageToMasterAgent(NXCPMessage *msg)
{
   return false;
}

/**
 * Number of messages delivered to each test session, indexed by session ID
 */
static VolatileCounter s_deliveredMessages[64];
static uint32_t s_sessionId = 0;

/**
 * Current test server. Like real one, it accepts event only if its ID is higher than ID of the last accepted event
 * from the same agent run.
 */
static uint64_t s_serverId = 0x1234;
static Mutex s_serverLock;
static uint64_t s_lastTrapId = 0;
static StringBuffer s_acceptedEvents;
static int s_duplicateEvents = 0;
static bool s_failSend = false;

/**
 * Communication session without network connection. Only counts messages sent to the server.
 */
CommSession::CommSession(const shared_ptr<AbstractCommChannel>& channel, const InetAddress& serverAddr, bool masterServer, bool controlServer, bool upgradeServer) :
         m_channel(channel), m_serverAddr(serverAddr), m_downloadFileMap(Ownership::True), m_tcpProxies(0, 16, Ownership::True),
         m_responseConditionMap(Ownership::True)
{
   m_id = ++s_sessionId;   // agent does not use session ID 0
   m_serverId = s_serverId;
   m_acceptTraps = true;
   m_serverAcksTraps = true;
   m_disconnected = false;
   m_debugTag[0] = 0;
}

CommSession::~CommSession()
{
}

bool CommSession::sendMessage(const NXCPMessage *msg)
{
   if (m_serverId == s_serverId)
   {
      LockGuard lockGuard(s_serverLock);
      if (s_failSend)
         return false;
      uint64_t trapId = msg->getFieldAsUInt64(VID_TRAP_ID);
      if (trapId != 0)
      {
         if ((trapId > s_lastTrapId) || ((trapId >> 32) != (s_lastTrapId >> 32)))
         {
            s_lastTrapId = trapId;
            s_acceptedEvents.append(msg->getFieldAsUInt32(VID_EVENT_CODE));
            s_acceptedEvents.append(_T(' '));
         }
         else
         {
            s_duplicateEvents++;
         }
      }
   }
   InterlockedIncrement(&s_deliveredMessages[m_id]);
   return true;
}

void CommSession::postMessage(const NXCPMessage *msg) { }
bool CommSession::sendRawMessage(const NXCP_MESSAGE *msg) { return false; }
void CommSession::postRawMessage(const NXCP_MESSAGE *msg) { }
bool CommSession::sendFile(uint32_t requestId, const TCHAR *file, off64_t offset, NXCPStreamCompressionMethod compressionMethod, VolatileCounter *cancellationFlag) { return false; }
uint32_t CommSession::doRequest(NXCPMessage *msg, uint32_t timeout) { return ERR_NOT_IMPLEMENTED; }
NXCPMessage *CommSession::doRequestEx(NXCPMessage *msg, uint32_t timeout) { return nullptr; }
NXCPMessage *CommSession::waitForMessage(UINT16 code, UINT32 id, UINT32 timeout) { return nullptr; }
uint32_t CommSession::generateRequestId() { return 0; }
void CommSession::openFile(NXCPMessage *response, TCHAR *nameOfFile, uint32_t requestId, time_t fileModTime, FileTransferResumeMode resumeMode) { }
void CommSession::debugPrintf(int level, const TCHAR *format, ...) { }
void CommSession::writeLog(int16_t severity, const TCHAR *format, ...) { }
void CommSession::prepareProxySessionSetupMsg(NXCPMessage *msg) { }
void CommSession::registerForResponseSentCondition(uint32_t requestId) { }
void CommSession::waitForResponseSentCondition(uint32_t requestId) { }

TcpProxy::~TcpProxy()
{
}

/**
 * Open new session and register it for notifications, like agent does on CMD_ENABLE_AGENT_TRAPS
 */
static shared_ptr<CommSession> ConnectServer()
{
   auto session = MakeSharedCommSession<CommSession>(shared_ptr<AbstractCommChannel>(), InetAddress::LOOPBACK, true, true, true);
   g_sessionLock.lock();
   g_sessions.add(session);
   g_sessionLock.unlock();
   RegisterSessionForNotifications(session);
   return session;
}

/**
 * Close session, like agent does when server disconnects
 */
static void DisconnectServer(const shared_ptr<CommSession>& session)
{
   FlushPendingNotifications(session->getServerId(), session->getId());
   g_sessionLock.lock();
   g_sessions.remove(g_sessions.indexOf(session.get()));
   g_sessionLock.unlock();
}

/**
 * Queue message and check that it is delivered over given session
 */
static void AssertDelivered(const shared_ptr<CommSession>& session, uint16_t code)
{
   VolatileCounter *counter = &s_deliveredMessages[session->getId()];
   int32_t expected = static_cast<int32_t>(*counter) + 1;
   auto msg = new NXCPMessage(code, 0);
   msg->setField(VID_SERVER_ID, session->getServerId());
   QueueNotificationMessage(msg);
   for(int i = 0; (i < 200) && (static_cast<int32_t>(*counter) < expected); i++)
      ThreadSleepMs(10);
   AssertEquals(static_cast<int32_t>(*counter), expected);
}

/**
 * Agent without local database should send notifications after each server reconnect
 */
static void TestReconnectWithoutLocalDatabase()
{
   StartTest(_T("Server reconnect without local database"));

   for(int i = 0; i < 3; i++)
   {
      shared_ptr<CommSession> session = ConnectServer();
      AssertDelivered(session, CMD_TRAP);
      AssertDelivered(session, CMD_SYSLOG_RECORDS);
      DisconnectServer(session);
   }

   EndTest();
}

/**
 * Session with marker server
 */
static shared_ptr<CommSession> s_markerSession;

/**
 * Execute query on local database
 */
static void Query(const TCHAR *query)
{
   TCHAR errorText[DBDRV_MAX_ERROR_TEXT];
   AssertTrueEx(DBQueryEx(s_db, query, errorText), errorText);
}

/**
 * Number of failed SELECT statements on local database
 */
static VolatileCounter s_failedSelects = 0;

/**
 * Database event handler
 */
static void DatabaseEventHandler(uint32_t event, const WCHAR *query, const WCHAR *errorText, bool connectionLost, void *context)
{
   if ((event == DBEVENT_QUERY_FAILED) && (query != nullptr) && !wcsncmp(query, L"SELECT", 6))
      InterlockedIncrement(&s_failedSelects);
}

/**
 * Open empty local database in memory
 */
static void OpenDatabase()
{
   DB_DRIVER driver = DBLoadDriver(_T("sqlite.ddr"), _T(""), DatabaseEventHandler, nullptr);
   AssertNotNull(driver);
   TCHAR errorText[DBDRV_MAX_ERROR_TEXT];
   s_db = DBConnect(driver, nullptr, _T(":memory:"), nullptr, nullptr, nullptr, errorText);
   AssertNotNullEx(s_db, errorText);
   Query(_T("CREATE TABLE notification_servers (server_id number(20) not null,last_connection_time integer not null,PRIMARY KEY(server_id))"));
   Query(_T("CREATE TABLE notification_data (server_id number(20) not null,id integer not null,serialized_data TEXT not null,PRIMARY KEY(server_id,id))"));
}

/**
 * Make all INSERT or DELETE statements on table with stored notifications fail
 */
static void BreakStatement(const TCHAR *statement)
{
   TCHAR query[256];
   _sntprintf(query, 256, _T("CREATE TRIGGER fail_%s BEFORE %s ON notification_data BEGIN SELECT RAISE(ABORT,'injected failure'); END"), statement, statement);
   Query(query);
}

/**
 * Restore normal processing of INSERT or DELETE statements
 */
static void RestoreStatement(const TCHAR *statement)
{
   TCHAR query[256];
   _sntprintf(query, 256, _T("DROP TRIGGER fail_%s"), statement);
   Query(query);
}

/**
 * Make table with stored notifications inaccessible
 */
static void BreakTable()
{
   Query(_T("ALTER TABLE notification_data RENAME TO notification_data_broken"));
}

/**
 * Make table with stored notifications accessible again
 */
static void RestoreTable()
{
   Query(_T("ALTER TABLE notification_data_broken RENAME TO notification_data"));
}

/**
 * Switch to new server
 */
static void NewServer()
{
   LockGuard lockGuard(s_serverLock);
   s_serverId++;
   s_lastTrapId = 0;
   s_acceptedEvents.clear();
   s_duplicateEvents = 0;
}

/**
 * Post events with codes in given range to current server and wait until they are processed
 */
static void PostEvents(uint32_t first, uint32_t last)
{
   for(uint32_t code = first; code <= last; code++)
   {
      auto msg = new NXCPMessage(CMD_TRAP, 0);
      msg->setField(VID_SERVER_ID, s_serverId);
      msg->setField(VID_EVENT_CODE, code);
      QueueNotificationMessage(msg);
   }
   AssertDelivered(s_markerSession, CMD_SYSLOG_RECORDS);
}

/**
 * Check that server accepted events with codes from 1 to given one, in that order
 */
static void AssertAccepted(uint32_t last)
{
   StringBuffer expected;
   for(uint32_t code = 1; code <= last; code++)
   {
      expected.append(code);
      expected.append(_T(' '));
   }

   StringBuffer accepted;
   for(int i = 0; i < 500; i++)
   {
      s_serverLock.lock();
      accepted = s_acceptedEvents;
      s_serverLock.unlock();
      if (accepted.length() >= expected.length())
         break;
      ThreadSleepMs(10);
   }
   AssertEquals(accepted.cstr(), expected.cstr());
}

/**
 * Check number of stored notifications for current server
 */
static void AssertStored(int expected)
{
   TCHAR query[256];
   _sntprintf(query, 256, _T("SELECT count(*) FROM notification_data WHERE server_id=") UINT64_FMT, s_serverId);
   int count = -1;
   for(int i = 0; i < 500; i++)
   {
      DB_RESULT result = DBSelect(s_db, query);
      AssertNotNull(result);
      count = DBGetFieldLong(result, 0, 0);
      DBFreeResult(result);
      if (count == expected)
         break;
      ThreadSleepMs(10);
   }
   AssertEquals(count, expected);
}

/**
 * Register current server and disconnect it, so new events will be stored
 */
static void RegisterDisconnectedServer()
{
   NewServer();
   DisconnectServer(ConnectServer());
}

/**
 * Stored events cannot be read when server connects
 */
static void TestSelectFailure()
{
   StartTest(_T("Stored events cannot be read temporarily"));

   RegisterDisconnectedServer();
   PostEvents(1, 2);
   AssertStored(2);

   // Table is restored after first failed attempt to read it
   BreakTable();
   int32_t failedSelects = s_failedSelects;
   shared_ptr<CommSession> session = ConnectServer();
   for(int i = 0; (i < 500) && (s_failedSelects == failedSelects); i++)
      ThreadSleepMs(10);
   AssertTrue(s_failedSelects != failedSelects);
   RestoreTable();
   AssertAccepted(2);
   AssertStored(0);

   PostEvents(3, 3);
   AssertAccepted(3);
   DisconnectServer(session);

   EndTest();
}

/**
 * Sent events cannot be deleted
 */
static void TestDeleteFailure()
{
   StartTest(_T("Sent events cannot be deleted"));

   RegisterDisconnectedServer();
   PostEvents(1, 250);   // more than one block
   AssertStored(250);

   BreakStatement(_T("DELETE"));
   shared_ptr<CommSession> session = ConnectServer();
   AssertAccepted(250);
   PostEvents(251, 252);
   AssertAccepted(252);
   AssertEquals(s_duplicateEvents, 0);

   RestoreStatement(_T("DELETE"));
   AssertStored(0);
   PostEvents(253, 253);
   AssertAccepted(253);
   AssertEquals(s_duplicateEvents, 0);
   DisconnectServer(session);

   EndTest();
}

/**
 * New events cannot be stored while server is disconnected
 */
static void TestInsertFailure()
{
   StartTest(_T("New events cannot be stored temporarily"));

   RegisterDisconnectedServer();
   PostEvents(1, 2);
   BreakStatement(_T("INSERT"));
   PostEvents(3, 4);
   AssertStored(2);
   RestoreStatement(_T("INSERT"));
   PostEvents(5, 6);
   AssertStored(6);   // saved without waiting for server

   shared_ptr<CommSession> session = ConnectServer();
   AssertAccepted(6);
   AssertStored(0);
   DisconnectServer(session);

   EndTest();
}

/**
 * Unacknowledged events cannot be stored when session is closed
 */
static void TestUnacknowledgedInsertFailure()
{
   StartTest(_T("Unacknowledged events cannot be stored"));

   NewServer();
   shared_ptr<CommSession> session = ConnectServer();
   PostEvents(1, 2);
   AssertAccepted(2);

   // Events are lost with the connection
   s_serverLock.lock();
   s_lastTrapId = 0;
   s_acceptedEvents.clear();
   s_serverLock.unlock();

   BreakStatement(_T("INSERT"));
   DisconnectServer(session);
   PostEvents(3, 3);
   AssertStored(0);

   // Everything is sent from memory
   session = ConnectServer();
   AssertAccepted(3);
   PostEvents(4, 4);
   AssertAccepted(4);
   RestoreStatement(_T("INSERT"));
   DisconnectServer(session);
   AssertStored(4);

   EndTest();
}

/**
 * Local database is read only (disk is full, for example), part of events is already stored
 */
static void TestWriteFailure()
{
   StartTest(_T("Local database cannot be updated"));

   RegisterDisconnectedServer();
   PostEvents(1, 150);
   BreakStatement(_T("INSERT"));
   BreakStatement(_T("DELETE"));
   PostEvents(151, 160);
   AssertStored(150);

   shared_ptr<CommSession> session = ConnectServer();
   PostEvents(161, 161);
   AssertAccepted(161);
   PostEvents(162, 162);
   AssertAccepted(162);

   RestoreStatement(_T("INSERT"));
   RestoreStatement(_T("DELETE"));
   AssertStored(0);
   DisconnectServer(session);

   EndTest();
}

/**
 * Local database is not usable at all while server is connected
 */
static void TestUnusableDatabase()
{
   StartTest(_T("Local database is not usable"));

   RegisterDisconnectedServer();
   BreakTable();
   shared_ptr<CommSession> session = ConnectServer();
   PostEvents(1, 3);
   AssertAccepted(3);
   PostEvents(4, 4);
   AssertAccepted(4);

   // Same after reconnect
   DisconnectServer(session);
   PostEvents(5, 5);
   session = ConnectServer();
   AssertAccepted(5);
   PostEvents(6, 6);
   AssertAccepted(6);
   RestoreTable();
   DisconnectServer(session);

   EndTest();
}

/**
 * Message cannot be sent and cannot be stored
 */
static void TestSendAndInsertFailure()
{
   StartTest(_T("Events cannot be sent and stored"));

   NewServer();
   shared_ptr<CommSession> session = ConnectServer();
   PostEvents(1, 1);
   AssertAccepted(1);

   BreakStatement(_T("INSERT"));
   s_serverLock.lock();
   s_failSend = true;
   s_serverLock.unlock();
   PostEvents(2, 3);
   ThreadSleepMs(1000);   // several synchronization attempts
   s_serverLock.lock();
   s_failSend = false;
   s_serverLock.unlock();
   AssertAccepted(3);
   PostEvents(4, 4);
   AssertAccepted(4);
   RestoreStatement(_T("INSERT"));
   DisconnectServer(session);

   EndTest();
}

/**
 * Local database contains events for server missing in list of servers
 */
static void TestUnknownServer()
{
   StartTest(_T("Stored events for unknown server"));

   NewServer();
   for(uint32_t i = 1; i <= 2; i++)
   {
      NXCPMessage msg(CMD_TRAP, 0);
      msg.setField(VID_TRAP_ID, (_ULL(1) << 32) | i);   // previous agent run
      msg.setField(VID_EVENT_CODE, i);
      NXCP_MESSAGE *data = msg.serialize(true);
      char *encodedData = nullptr;
      base64_encode_alloc(reinterpret_cast<const char*>(data), ntohl(data->size), &encodedData);
      MemFree(data);
      StringBuffer query(_T("INSERT INTO notification_data (server_id,id,serialized_data) VALUES ("));
      query.append(s_serverId);
      query.append(_T(','));
      query.append(i);
      query.append(_T(",'"));
      query.appendMBString(encodedData);
      query.append(_T("')"));
      MemFree(encodedData);
      Query(query);
   }

   shared_ptr<CommSession> session = ConnectServer();
   PostEvents(3, 3);
   AssertAccepted(3);
   AssertStored(0);
   DisconnectServer(session);

   EndTest();
}

/**
 * main()
 */
int main(int argc, char *argv[])
{
   InitNetXMSProcess(true);
   if ((argc > 1) && !strcmp(argv[1], "-debug"))
      nxlog_set_debug_level(9);

   g_commThreadPool = ThreadPoolCreate(_T("COMM"), 1, 4);
   StartNotificationProcessor();

   TestReconnectWithoutLocalDatabase();

   OpenDatabase();
   uint64_t serverId = s_serverId;
   s_serverId = MARKER_SERVER_ID;
   s_markerSession = ConnectServer();
   s_serverId = serverId;

   TestSelectFailure();
   TestDeleteFailure();
   TestInsertFailure();
   TestUnacknowledgedInsertFailure();
   TestWriteFailure();
   TestUnusableDatabase();
   TestSendAndInsertFailure();
   TestUnknownServer();

   StopNotificationProcessor();
   ThreadPoolDestroy(g_commThreadPool);
   return 0;
}
