/*
** NetXMS SSH subagent unit tests
** Copyright (C) 2026 Raden Solutions
*/

#include "ssh_subagent.h"
#include <libssh/server.h>
#include <testtools.h>
#include <netxms-version.h>

NETXMS_EXECUTABLE_HEADER(test-unit-ssh)

/**
 * Subagent configuration
 */
uint32_t g_sshConnectTimeout = 5000;
uint32_t g_sshSessionIdleTimeout = 300;
char g_sshConfigFile[MAX_PATH] = "/dev/null";
bool g_sshChannelReadBugWorkaround = false;

/**
 * Block size for test data. Pattern repeats with period that is not a multiple of any buffer size used in transfer.
 */
#define PATTERN_PERIOD  251

/**
 * Communication session without network connection. Collects data and close notifications sent by channel proxies.
 */
class TestSession : public AbstractCommSession
{
private:
   Mutex m_lock;
   ByteStream m_data;
   int m_closeCount;
   bool m_closeError;

public:
   TestSession() : AbstractCommSession(), m_lock(MutexType::FAST)
   {
      m_closeCount = 0;
      m_closeError = false;
   }

   size_t getDataSize()
   {
      LockGuard lockGuard(m_lock);
      return m_data.size();
   }

   bool isDataValid()
   {
      LockGuard lockGuard(m_lock);
      const BYTE *data = m_data.buffer();
      for(size_t i = 0; i < m_data.size(); i++)
         if (data[i] != static_cast<BYTE>(i % PATTERN_PERIOD))
            return false;
      return true;
   }

   int getCloseCount() { return GetAttributeWithLock(m_closeCount, m_lock); }
   bool isClosedWithError() { return GetAttributeWithLock(m_closeError, m_lock); }

   virtual uint32_t getId() override { return 1; }
   virtual uint64_t getServerId() override { return 1; }
   virtual const InetAddress& getServerAddress() override { return InetAddress::LOOPBACK; }
   virtual bool isMasterServer() override { return true; }
   virtual bool isControlServer() override { return true; }
   virtual bool canAcceptData() override { return false; }
   virtual bool canAcceptTraps() override { return false; }
   virtual bool canAcceptFileUpdates() override { return false; }
   virtual bool isBulkReconciliationSupported() override { return false; }
   virtual bool isIPv6Aware() override { return true; }
   virtual const TCHAR *getDebugTag() const override { return _T("test"); }
   virtual bool sendMessage(const NXCPMessage *msg) override { return false; }
   virtual void postMessage(const NXCPMessage *msg) override
   {
      if (msg->getCode() == CMD_CLOSE_SSH_CHANNEL)
      {
         LockGuard lockGuard(m_lock);
         m_closeCount++;
         m_closeError = msg->getFieldAsBoolean(VID_ERROR_INDICATOR);
      }
   }
   virtual bool sendRawMessage(const NXCP_MESSAGE *msg) override { return false; }
   virtual void postRawMessage(const NXCP_MESSAGE *msg) override
   {
      if (ntohs(msg->code) == CMD_SSH_CHANNEL_DATA)
      {
         LockGuard lockGuard(m_lock);
         m_data.write(reinterpret_cast<const BYTE*>(msg) + NXCP_HEADER_SIZE, ntohl(msg->numFields));
      }
   }
   virtual bool sendFile(uint32_t requestId, const TCHAR *file, off64_t offset, NXCPStreamCompressionMethod compressionMethod, VolatileCounter *cancelationFlag) override { return false; }
   virtual uint32_t doRequest(NXCPMessage *msg, uint32_t timeout) override { return ERR_NOT_IMPLEMENTED; }
   virtual NXCPMessage *doRequestEx(NXCPMessage *msg, uint32_t timeout) override { return nullptr; }
   virtual NXCPMessage *waitForMessage(UINT16 code, UINT32 id, UINT32 timeout) override { return nullptr; }
   virtual uint32_t generateRequestId() override { return 0; }
   virtual int getProtocolVersion() override { return NXCP_VERSION; }
   virtual void openFile(NXCPMessage *response, TCHAR *nameOfFile, uint32_t requestId, time_t fileModTime = 0, FileTransferResumeMode resumeMode = FileTransferResumeMode::OVERWRITE) override { }
   virtual void debugPrintf(int level, const TCHAR *format, ...) override { }
   virtual void writeLog(int16_t severity, const TCHAR *format, ...) override { }
   virtual void prepareProxySessionSetupMsg(NXCPMessage *msg) override { }
   virtual void registerForResponseSentCondition(uint32_t requestId) override { }
   virtual void waitForResponseSentCondition(uint32_t requestId) override { }
};

/**
 * Test SSH server state. Mode of each connection is selected by login name:
 *    echo   send all received data back. Does not read input while waiting for the client to accept output.
 *    stuck  does not read anything until s_releaseStuckShells is set, then reads until channel is closed
 *    exit   closes channel after receiving first block of data
 */
static ssh_bind s_bind;
static uint16_t s_port;
static VolatileCounter s_activeShells = 0;
static VolatileCounter s_stuckShellBytes = 0;
static VolatileCounter s_ptyColumns = 0;
static VolatileCounter s_ptyRows = 0;
static bool s_releaseStuckShells = false;

/**
 * State of single server side connection
 */
struct ServerConnection
{
   char login[64];
   ssh_channel channel;
   bool shell;
};

/**
 * Callback for SSH protocol requests received by test server. Returns 0 if request was processed.
 */
static int OnServerMessage(ssh_session session, ssh_message message, void *context)
{
   ServerConnection *connection = static_cast<ServerConnection*>(context);
   int subtype = ssh_message_subtype(message);
   switch(ssh_message_type(message))
   {
      case SSH_REQUEST_AUTH:
         if (subtype == SSH_AUTH_METHOD_PASSWORD)
         {
            strlcpy(connection->login, ssh_message_auth_user(message), sizeof(connection->login));
            ssh_message_auth_reply_success(message, 0);
            return 0;
         }
         ssh_message_auth_set_methods(message, SSH_AUTH_METHOD_PASSWORD);
         return 1;
      case SSH_REQUEST_CHANNEL_OPEN:
         connection->channel = ssh_message_channel_request_open_reply_accept(message);
         return 0;
      case SSH_REQUEST_CHANNEL:
         if (subtype == SSH_CHANNEL_REQUEST_WINDOW_CHANGE)
         {
            s_ptyColumns = ssh_message_channel_request_pty_width(message);
            s_ptyRows = ssh_message_channel_request_pty_height(message);
            return 0;
         }
         if ((subtype == SSH_CHANNEL_REQUEST_PTY) || (subtype == SSH_CHANNEL_REQUEST_SHELL))
         {
            ssh_message_channel_request_reply_success(message);
            if (subtype == SSH_CHANNEL_REQUEST_SHELL)
               connection->shell = true;
            return 0;
         }
         return 1;
      default:
         return 1;
   }
}

/**
 * Shell emulation
 */
static void RunShell(ServerConnection *connection)
{
   char buffer[8192];
   if (!strcmp(connection->login, "stuck"))
   {
      while(!s_releaseStuckShells)
         ThreadSleepMs(20);
      int bytes;
      while((bytes = ssh_channel_read(connection->channel, buffer, sizeof(buffer), 0)) > 0)
         InterlockedAdd(&s_stuckShellBytes, bytes);
   }
   else if (!strcmp(connection->login, "exit"))
   {
      ssh_channel_read(connection->channel, buffer, sizeof(buffer), 0);
   }
   else
   {
      int bytes;
      while((bytes = ssh_channel_read(connection->channel, buffer, sizeof(buffer), 0)) > 0)
         if (ssh_channel_write(connection->channel, buffer, bytes) != bytes)
            break;
   }
}

/**
 * Server side connection thread
 */
static void ServerConnectionThread(ssh_session session)
{
   ServerConnection connection;
   memset(&connection, 0, sizeof(connection));
   ssh_set_message_callback(session, OnServerMessage, &connection);
   if (ssh_handle_key_exchange(session) == SSH_OK)
   {
      ssh_event event = ssh_event_new();
      ssh_event_add_session(event, session);
      while(!connection.shell && (ssh_event_dopoll(event, 1000) != SSH_ERROR))
         ;
      ssh_event_remove_session(event, session);
      ssh_event_free(event);

      if (connection.shell)
      {
         InterlockedIncrement(&s_activeShells);
         RunShell(&connection);
         InterlockedDecrement(&s_activeShells);
         ssh_channel_close(connection.channel);
      }
      if (connection.channel != nullptr)
         ssh_channel_free(connection.channel);
   }
   ssh_disconnect(session);
   ssh_free(session);
}

/**
 * Server listener thread
 */
static void ServerListenerThread()
{
   while(true)
   {
      ssh_session session = ssh_new();
      if (ssh_bind_accept(s_bind, session) != SSH_OK)
      {
         ssh_free(session);
         break;
      }
      ThreadCreate(ServerConnectionThread, session);
   }
}

/**
 * Start test server on dynamically selected port
 */
static void StartServer()
{
   ssh_key key;
   AssertEquals(ssh_pki_generate(SSH_KEYTYPE_ED25519, 0, &key), SSH_OK);

   s_bind = ssh_bind_new();
   unsigned int port = 0;
   ssh_bind_options_set(s_bind, SSH_BIND_OPTIONS_BINDADDR, "127.0.0.1");
   ssh_bind_options_set(s_bind, SSH_BIND_OPTIONS_BINDPORT, &port);
   ssh_bind_options_set(s_bind, SSH_BIND_OPTIONS_IMPORT_KEY, key);
   AssertEquals(ssh_bind_listen(s_bind), SSH_OK);

   struct sockaddr_in addr;
   socklen_t len = sizeof(addr);
   AssertEquals(getsockname(ssh_bind_get_fd(s_bind), reinterpret_cast<struct sockaddr*>(&addr), &len), 0);
   s_port = ntohs(addr.sin_port);

   ThreadCreate(ServerListenerThread);
}

/**
 * Wait for condition to become true
 */
template<typename C> static bool WaitFor(C condition, int timeout = 30000)
{
   int64_t startTime = GetMonotonicClockTime();
   while(!condition())
   {
      if (GetMonotonicClockTime() - startTime > timeout)
         return false;
      ThreadSleepMs(10);
   }
   return true;
}

/**
 * Open channel
 */
static void OpenChannel(const shared_ptr<TestSession>& session, uint32_t channelId, const TCHAR *login)
{
   NXCPMessage request(CMD_SETUP_SSH_CHANNEL, 1), response(CMD_REQUEST_COMPLETED, 1);
   request.setField(VID_IP_ADDRESS, InetAddress::LOOPBACK);
   request.setField(VID_PORT, s_port);
   request.setField(VID_USER_NAME, login);
   request.setField(VID_PASSWORD, _T("password"));
   request.setField(VID_CHANNEL_ID, channelId);
   AssertTrue(HandleSSHChannelCommand(CMD_SETUP_SSH_CHANNEL, &request, &response, session.get()));
   AssertEquals(response.getFieldAsUInt32(VID_RCC), ERR_SUCCESS);
}

/**
 * Close channel
 */
static void CloseChannel(const shared_ptr<TestSession>& session, uint32_t channelId)
{
   NXCPMessage request(CMD_CLOSE_SSH_CHANNEL, 1), response(CMD_REQUEST_COMPLETED, 1);
   request.setField(VID_CHANNEL_ID, channelId);
   AssertTrue(HandleSSHChannelCommand(CMD_CLOSE_SSH_CHANNEL, &request, &response, session.get()));
}

/**
 * Change PTY size, returns result code
 */
static uint32_t ResizeChannel(const shared_ptr<TestSession>& session, uint32_t channelId, int columns, int rows)
{
   NXCPMessage request(CMD_RESIZE_SSH_CHANNEL, 1), response(CMD_REQUEST_COMPLETED, 1);
   request.setField(VID_CHANNEL_ID, channelId);
   request.setField(VID_WIDTH, columns);
   request.setField(VID_HEIGHT, rows);
   AssertTrue(HandleSSHChannelCommand(CMD_RESIZE_SSH_CHANNEL, &request, &response, session.get()));
   return response.getFieldAsUInt32(VID_RCC);
}

/**
 * Send block of test data to channel, starting from given position in the pattern
 */
static void SendData(const shared_ptr<TestSession>& session, uint32_t channelId, size_t size, size_t offset = 0)
{
   size_t msgSize = (NXCP_HEADER_SIZE + size + 7) & ~static_cast<size_t>(7);
   NXCP_MESSAGE *rawMsg = static_cast<NXCP_MESSAGE*>(MemAllocZeroed(msgSize));
   rawMsg->code = htons(CMD_SSH_CHANNEL_DATA);
   rawMsg->id = htonl(channelId);
   rawMsg->flags = htons(MF_BINARY);
   rawMsg->numFields = htonl(static_cast<uint32_t>(size));
   rawMsg->size = htonl(static_cast<uint32_t>(msgSize));
   BYTE *data = reinterpret_cast<BYTE*>(rawMsg) + NXCP_HEADER_SIZE;
   for(size_t i = 0; i < size; i++)
      data[i] = static_cast<BYTE>((offset + i) % PATTERN_PERIOD);

   NXCPMessage *msg = NXCPMessage::deserialize(rawMsg);
   AssertNotNull(msg);
   AssertTrue(HandleSSHChannelCommand(CMD_SSH_CHANNEL_DATA, msg, nullptr, session.get()));
   delete msg;
   MemFree(rawMsg);
}

/**
 * Large paste into echoing command: both flow control windows are exhausted many times
 */
static void TestLargeWrite()
{
   StartTest(_T("SSH channel proxy - large write to echoing shell"));

   shared_ptr<TestSession> session = MakeSharedCommSession<TestSession>();
   OpenChannel(session, 1, _T("echo"));
   const size_t size = 2 * 1024 * 1024;
   SendData(session, 1, size);
   SendData(session, 1, 100, size);
   AssertTrue(WaitFor([&session, size] () { return session->getDataSize() >= size + 100; }));
   AssertEquals(session->getDataSize(), size + 100);
   AssertTrue(session->isDataValid());
   AssertEquals(session->getCloseCount(), 0);
   CloseChannel(session, 1);
   AssertTrue(WaitFor([] () { return s_activeShells == 0; }));

   EndTest();
}

/**
 * Channel that does not accept data should not affect other channels, and data should not be lost
 */
static void TestStuckChannel()
{
   StartTest(_T("SSH channel proxy - stuck channel"));

   s_releaseStuckShells = false;
   s_stuckShellBytes = 0;

   shared_ptr<TestSession> session = MakeSharedCommSession<TestSession>();
   OpenChannel(session, 1, _T("stuck"));
   OpenChannel(session, 2, _T("echo"));

   const int size = 4 * 1024 * 1024;
   int64_t startTime = GetMonotonicClockTime();
   SendData(session, 1, size);
   ThreadSleepMs(200);
   SendData(session, 1, 10);
   AssertEquals(ResizeChannel(session, 1, 90, 30), ERR_SUCCESS);
   SendData(session, 2, 10);
   AssertTrue(WaitFor([&session] () { return session->getDataSize() == 10; }, 2000));
   AssertTrue(GetMonotonicClockTime() - startTime < 3000);
   AssertTrue(session->isDataValid());

   s_releaseStuckShells = true;
   AssertTrue(WaitFor([size] () { return s_stuckShellBytes >= size + 10; }));
   AssertEquals(static_cast<int32_t>(s_stuckShellBytes), size + 10);
   AssertTrue(WaitFor([] () { return (s_ptyColumns == 90) && (s_ptyRows == 30); }));

   CloseChannel(session, 1);
   CloseChannel(session, 2);
   AssertTrue(WaitFor([] () { return s_activeShells == 0; }));

   EndTest();
}

/**
 * Data received before close request should be sent
 */
static void TestWriteBeforeClose()
{
   StartTest(_T("SSH channel proxy - write followed by close"));

   s_releaseStuckShells = true;
   s_stuckShellBytes = 0;
   shared_ptr<TestSession> session = MakeSharedCommSession<TestSession>();
   for(int i = 0; i < 10; i++)
   {
      OpenChannel(session, 1, _T("stuck"));
      SendData(session, 1, 100);
      CloseChannel(session, 1);
   }
   AssertTrue(WaitFor([] () { return s_stuckShellBytes >= 1000; }));
   AssertTrue(WaitFor([] () { return s_activeShells == 0; }));

   EndTest();
}

/**
 * Channel should be closed with error when write queue limit is reached
 */
static void TestWriteQueueLimit()
{
   StartTest(_T("SSH channel proxy - write queue limit"));

   s_releaseStuckShells = false;
   shared_ptr<TestSession> session = MakeSharedCommSession<TestSession>();
   OpenChannel(session, 1, _T("stuck"));
   for(int i = 0; (i < 40) && (session->getCloseCount() == 0); i++)
      SendData(session, 1, 1024 * 1024);
   AssertTrue(WaitFor([&session] () { return session->getCloseCount() == 1; }));
   AssertTrue(session->isClosedWithError());
   AssertTrue(WaitFor([&session] () { return ResizeChannel(session, 1, 80, 25) == ERR_INVALID_OBJECT; }));
   s_releaseStuckShells = true;
   AssertTrue(WaitFor([] () { return s_activeShells == 0; }));

   EndTest();
}

/**
 * Channel closed by remote side
 */
static void TestRemoteClose()
{
   StartTest(_T("SSH channel proxy - close by remote side"));

   shared_ptr<TestSession> session = MakeSharedCommSession<TestSession>();
   OpenChannel(session, 1, _T("exit"));
   SendData(session, 1, 10);
   AssertTrue(WaitFor([&session] () { return session->getCloseCount() == 1; }));
   AssertFalse(session->isClosedWithError());
   AssertTrue(WaitFor([&session] () { return ResizeChannel(session, 1, 80, 25) == ERR_INVALID_OBJECT; }));
   AssertTrue(WaitFor([&session] () { return session.use_count() == 1; }));

   EndTest();
}

/**
 * Closed communication session should release its proxies, and only them
 */
static void TestSessionClose()
{
   StartTest(_T("SSH channel proxy - communication session close"));

   s_releaseStuckShells = false;
   shared_ptr<TestSession> session1 = MakeSharedCommSession<TestSession>();
   shared_ptr<TestSession> session2 = MakeSharedCommSession<TestSession>();
   OpenChannel(session1, 1, _T("echo"));
   OpenChannel(session1, 2, _T("echo"));
   OpenChannel(session1, 3, _T("stuck"));
   OpenChannel(session2, 1, _T("echo"));
   SendData(session1, 3, 4 * 1024 * 1024);
   AssertTrue(WaitFor([] () { return s_activeShells == 4; }));

   int64_t startTime = GetMonotonicClockTime();
   DeleteSSHChannelProxies(session1.get());
   AssertTrue(GetMonotonicClockTime() - startTime < 3000);
   AssertEquals(static_cast<int32_t>(session1.use_count()), 1);
   AssertEquals(ResizeChannel(session1, 1, 80, 25), ERR_INVALID_OBJECT);
   s_releaseStuckShells = true;
   AssertTrue(WaitFor([] () { return s_activeShells == 1; }));

   SendData(session2, 1, 10);
   AssertTrue(WaitFor([&session2] () { return session2->getDataSize() == 10; }));

   ShutdownSSHChannelProxyManager();
   AssertEquals(static_cast<int32_t>(session2.use_count()), 1);
   AssertTrue(WaitFor([] () { return s_activeShells == 0; }));

   EndTest();
}

/**
 * main()
 */
int main(int argc, char *argv[])
{
   InitNetXMSProcess(true);
   ssh_init();
   StartServer();
   InitializeSessionPool();
   InitializeSSHChannelProxyManager();

   TestLargeWrite();
   TestStuckChannel();
   TestWriteBeforeClose();
   TestWriteQueueLimit();
   TestRemoteClose();
   TestSessionClose();

   ShutdownSessionPool();
   InitiateProcessShutdown();
   return 0;
}
