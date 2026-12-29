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

#define TEST_SERVER_ID  _ULL(0x1234)

/**
 * Agent globals and functions used by notification processor
 */
uint32_t g_dwFlags = AF_DISABLE_LOCAL_DATABASE;
uint32_t g_dcOfflineExpirationTime = 10;
int32_t g_zoneUIN = 0;
SharedObjectArray<CommSession> g_sessions(16, 16);
Mutex g_sessionLock;
ThreadPool *g_commThreadPool = nullptr;

DB_HANDLE GetLocalDatabaseHandle()
{
   return nullptr;
}

bool SendMessageToMasterAgent(NXCPMessage *msg)
{
   return false;
}

/**
 * Number of messages delivered to each test session, indexed by session ID
 */
static VolatileCounter s_deliveredMessages[16];
static uint32_t s_sessionId = 0;

/**
 * Communication session without network connection. Only counts messages sent to the server.
 */
CommSession::CommSession(const shared_ptr<AbstractCommChannel>& channel, const InetAddress& serverAddr, bool masterServer, bool controlServer, bool upgradeServer) :
         m_channel(channel), m_serverAddr(serverAddr), m_downloadFileMap(Ownership::True), m_tcpProxies(0, 16, Ownership::True),
         m_responseConditionMap(Ownership::True)
{
   m_id = s_sessionId++;
   m_serverId = TEST_SERVER_ID;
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
   QueueNotificationMessage(new NXCPMessage(code, 0));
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

   StopNotificationProcessor();
   ThreadPoolDestroy(g_commThreadPool);
   return 0;
}
