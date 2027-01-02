/*
** NetXMS agent tunnel unit tests
** Copyright (C) 2027 Raden Solutions
*/

#include <nms_common.h>
#include <nms_util.h>
#include <nms_agent.h>
#include <testtools.h>
#include <netxms-version.h>
#include "nxagentd.h"
#include <openssl/pem.h>
#include <openssl/ssl.h>
#include <openssl/x509.h>

#ifdef _WIN32
#include <openssl/engine.h>
#endif

NETXMS_EXECUTABLE_HEADER(test-unit-tunnel)

void ParseTunnelList(const StringSet& tunnels);
void TunnelManager();

/*
 * Agent core symbols used by tunnel.cpp. Sessions are never created in this test, so session methods do nothing.
 */

uuid g_agentId;
uint32_t g_dwFlags = 0;
TCHAR g_certificateDirectory[MAX_PATH] = _T("");
TCHAR g_systemName[MAX_OBJECT_NAME] = _T("test");
uint32_t g_maxCommSessions = 16;
uint32_t g_dwIdleTimeout = 120;
int32_t g_zoneUIN = 0;
uint32_t g_tunnelKeepaliveInterval = 0;   // Reconnect without delay
StringSet g_trustedRootCertificates;
ThreadPool *g_commThreadPool = nullptr;

bool IsUserAgentInstalled() { return false; }
bool IsValidServerAddress(const InetAddress& addr, bool *pbMasterServer, bool *pbControlServer, bool *pbUpgradeServer, bool forceResolve) { return false; }
bool RegisterSession(const shared_ptr<CommSession>& session) { return false; }
uint32_t GetMetricValue(const TCHAR *param, TCHAR *value, AbstractCommSession *session) { return ERR_UNKNOWN_METRIC; }
uint32_t GetListValue(const TCHAR *param, StringList *value, AbstractCommSession *session) { return ERR_UNKNOWN_METRIC; }

TcpProxy::~TcpProxy() { }

CommSession::CommSession(const shared_ptr<AbstractCommChannel>& channel, const InetAddress& serverAddr, bool masterServer, bool controlServer, bool upgradeServer)
   : m_responseConditionMap(Ownership::True) { }
CommSession::~CommSession() { }
void CommSession::run() { }
bool CommSession::sendMessage(const NXCPMessage *msg) { return false; }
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

VirtualSession::VirtualSession(uint64_t serverId) : m_id(0), m_serverId(serverId) { m_debugTag[0] = 0; }
VirtualSession::~VirtualSession() { }
void VirtualSession::debugPrintf(int level, const TCHAR *format, ...) { }
void VirtualSession::writeLog(int16_t severity, const TCHAR *format, ...) { }

#ifdef _WIN32
ENGINE *CreateCNGEngine() { return nullptr; }
bool MatchWindowsStoreCertificate(PCCERT_CONTEXT context, const TCHAR *id) { return false; }
void SSLSetCertificateId(SSL_CTX *sslctx, const TCHAR *id) { }
#endif

/**
 * Server action for incoming connection
 */
enum class ServerAction
{
   ACCEPT,           // accept connection and complete tunnel setup
   REJECT,           // reject agent certificate immediately
   REJECT_DELAYED    // reject agent certificate after agent stops waiting for alert and sends setup request
};

/**
 * Delay before rejecting certificate (should be longer than time agent waits for alert after TLS handshake, which is 1 second)
 */
#define REJECT_DELAY 2500

static ServerAction s_action;
static SSL_CTX *s_serverContext;
static SOCKET s_listener;

/**
 * Agent certificate verification on server side. With TLS 1.3 handshake is already completed on agent side at this point.
 */
static int VerifyAgentCertificate(int ok, X509_STORE_CTX *context)
{
   if (s_action == ServerAction::ACCEPT)
      return 1;
   if (s_action == ServerAction::REJECT_DELAYED)
      ThreadSleepMs(REJECT_DELAY);
   X509_STORE_CTX_set_error(context, X509_V_ERR_CERT_HAS_EXPIRED);
   return 0;
}

/**
 * Create private key and self-signed certificate
 */
static void CreateCertificate(X509 **cert, EVP_PKEY **key)
{
   RSA_KEY rsaKey = RSAGenerateKey(2048);
   AssertTrue(rsaKey != nullptr);
   *key = EVP_PKEY_from_RSA_KEY(rsaKey);
   AssertTrue(*key != nullptr);

   *cert = X509_new();
   X509_set_version(*cert, 2);
   ASN1_INTEGER_set(X509_get_serialNumber(*cert), 1);
   X509_gmtime_adj(X509_getm_notBefore(*cert), -86400);
   X509_gmtime_adj(X509_getm_notAfter(*cert), 86400);
   X509_NAME *name = X509_NAME_new();
   X509_NAME_add_entry_by_txt(name, "CN", MBSTRING_UTF8, reinterpret_cast<const BYTE*>("test"), -1, -1, 0);
   X509_set_subject_name(*cert, name);
   X509_set_issuer_name(*cert, name);
   X509_NAME_free(name);
   X509_set_pubkey(*cert, *key);
   AssertTrue(X509_sign(*cert, *key, EVP_sha256()) != 0);
}

/**
 * Get non-loopback IPv4 address of this machine (agent does not accept loopback address as server address).
 * Connecting UDP socket only selects local address according to routing table, nothing is sent.
 */
static InetAddress GetLocalAddress()
{
   SOCKET s = CreateSocket(AF_INET, SOCK_DGRAM, 0);
   AssertTrue(s != INVALID_SOCKET);

   struct sockaddr_in sa;
   memset(&sa, 0, sizeof(sa));
   sa.sin_family = AF_INET;
   sa.sin_addr.s_addr = htonl(0xC0000201);   // 192.0.2.1 (TEST-NET-1)
   sa.sin_port = htons(9);
   socklen_t len = sizeof(sa);
   InetAddress addr;
   if ((connect(s, reinterpret_cast<struct sockaddr*>(&sa), sizeof(sa)) == 0) && (getsockname(s, reinterpret_cast<struct sockaddr*>(&sa), &len) == 0))
      addr = InetAddress(ntohl(sa.sin_addr.s_addr));
   closesocket(s);
   return addr;
}

/**
 * Process tunnel setup request on server side
 */
static void CompleteTunnelSetup(SOCKET s, SSL *ssl)
{
   Mutex mutex;
   TlsMessageReceiver receiver(s, ssl, &mutex, 8192, 1048576);
   MessageReceiverResult result;
   NXCPMessage *request = receiver.readMessage(10000, &result);
   AssertNotNull(request);
   AssertEquals(static_cast<int32_t>(request->getCode()), static_cast<int32_t>(CMD_SETUP_AGENT_TUNNEL));

   NXCPMessage response(CMD_REQUEST_COMPLETED, request->getId(), 4);
   response.setField(VID_RCC, ERR_SUCCESS);
   delete request;

   NXCP_MESSAGE *data = response.serialize(false);
   int size = static_cast<int>(ntohl(data->size));
   AssertEquals(static_cast<int32_t>(SSL_write(ssl, data, size)), static_cast<int32_t>(size));
   MemFree(data);
}

/**
 * Process single connection from agent and check if agent presented its certificate
 */
static void ProcessConnection(ServerAction action, bool certificateExpected, bool last = false)
{
   SocketPoller sp;
   sp.add(s_listener);
   AssertTrue(sp.poll(30000) > 0);
   SOCKET s = accept(s_listener, nullptr, nullptr);
   AssertTrue(s != INVALID_SOCKET);

   // Tunnel manager is already running and will not change interval again. Short pause between connection checks lets agent
   // detect that accepted connection was closed; otherwise it will send keepalive and wait for response until timeout.
   g_tunnelKeepaliveInterval = 100;

   // Tunnel manager is processing this connection now and will stop after that
   if (last)
      InitiateProcessShutdown();

   s_action = action;
   SSL *ssl = SSL_new(s_serverContext);
   SSL_set_fd(ssl, static_cast<int>(s));
   int rc = SSL_accept(ssl);
   if (action == ServerAction::ACCEPT)
   {
      AssertEquals(rc, 1);
      X509 *cert = SSL_get_peer_certificate(ssl);
      AssertEquals(cert != nullptr, certificateExpected);
      X509_free(cert);
      CompleteTunnelSetup(s, ssl);
      SSL_shutdown(ssl);
   }
   else
   {
      // Server context does not require certificate, so connection without certificate will be accepted
      AssertTrue(certificateExpected);
      AssertTrue(rc != 1);
   }
   ERR_clear_error();
   SSL_free(ssl);
   shutdown(s, SHUT_RDWR);
   closesocket(s);
}

/**
 * Test fallback to connection without certificate after multiple certificate rejections
 */
static void TestRejectedCertificateFallback()
{
   StartTest(_T("Outbound tunnel - delayed certificate rejection is counted as failure"));
   for(int i = 0; i < 5; i++)
      ProcessConnection(ServerAction::REJECT, true);
   ProcessConnection(ServerAction::REJECT_DELAYED, true);
   for(int i = 0; i < 4; i++)
      ProcessConnection(ServerAction::REJECT, true);
   ProcessConnection(ServerAction::ACCEPT, false);
   EndTest();

   StartTest(_T("Outbound tunnel - failure counter reset after successful setup"));
   for(int i = 0; i < 9; i++)
      ProcessConnection(ServerAction::REJECT, true);
   ProcessConnection(ServerAction::ACCEPT, true);
   ProcessConnection(ServerAction::REJECT, true);
   ProcessConnection(ServerAction::ACCEPT, true, true);
   EndTest();
}

/**
 * main()
 */
int main(int argc, char *argv[])
{
   InitNetXMSProcess(true);

#ifdef _WIN32
   WSADATA wsaData;
   WSAStartup(MAKEWORD(2, 2), &wsaData);
#endif

   InetAddress localAddress = GetLocalAddress();
   if (!localAddress.isValidUnicast())
   {
      _tprintf(_T("Outbound tunnel tests skipped (no usable local IPv4 address)\n"));
      return 0;
   }

   X509 *cert;
   EVP_PKEY *key;
   CreateCertificate(&cert, &key);

   // Same certificate and key are used by both sides
   TCHAR tempDir[MAX_PATH], certFile[MAX_PATH];
#ifdef _WIN32
   GetTempPath(MAX_PATH, tempDir);
#else
   _tcscpy(tempDir, _T("/tmp"));
#endif
   _sntprintf(certFile, MAX_PATH, _T("%s") FS_PATH_SEPARATOR _T("test-unit-tunnel-%u.pem"), tempDir, static_cast<uint32_t>(GetCurrentProcessId()));
   FILE *f = _tfopen(certFile, _T("w"));
   AssertTrue(f != nullptr);
   AssertTrue(PEM_write_X509(f, cert) != 0);
   AssertTrue(PEM_write_PrivateKey(f, key, nullptr, nullptr, 0, nullptr, nullptr) != 0);
   fclose(f);

   s_serverContext = SSL_CTX_new(TLS_method());
   SSL_CTX_set_min_proto_version(s_serverContext, TLS1_3_VERSION);
   SSL_CTX_use_certificate(s_serverContext, cert);
   SSL_CTX_use_PrivateKey(s_serverContext, key);
   SSL_CTX_set_verify(s_serverContext, SSL_VERIFY_PEER, VerifyAgentCertificate);
   X509_free(cert);
   EVP_PKEY_free(key);

   s_listener = CreateSocket(AF_INET, SOCK_STREAM, 0);
   AssertTrue(s_listener != INVALID_SOCKET);
   struct sockaddr_in sa;
   memset(&sa, 0, sizeof(sa));
   sa.sin_family = AF_INET;
   sa.sin_addr.s_addr = htonl(localAddress.getAddressV4());
   AssertTrue(bind(s_listener, reinterpret_cast<struct sockaddr*>(&sa), sizeof(sa)) == 0);
   AssertTrue(listen(s_listener, 5) == 0);
   socklen_t len = sizeof(sa);
   AssertTrue(getsockname(s_listener, reinterpret_cast<struct sockaddr*>(&sa), &len) == 0);

   TCHAR config[MAX_PATH + 32];
   _sntprintf(config, MAX_PATH + 32, _T("%s:%u,%s"), localAddress.toString().cstr(), static_cast<uint32_t>(ntohs(sa.sin_port)), certFile);
   StringSet tunnels;
   tunnels.add(config);
   ParseTunnelList(tunnels);

   THREAD tunnelManager = ThreadCreateEx(TunnelManager);
   TestRejectedCertificateFallback();
   ThreadJoin(tunnelManager);

   closesocket(s_listener);
   SSL_CTX_free(s_serverContext);
   _tremove(certFile);
   return 0;
}
