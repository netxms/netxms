/*
** NetXMS multiplatform core agent
** Copyright (C) 2003-2026 Victor Kirhenshtein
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
** File: tunnel.cpp
**
**/

#include "nxagentd.h"
#include <openssl/ssl.h>
#include <tls_conn.h>
#include <nxstat.h>
#include <netxms-version.h>

#define DEBUG_TAG _T("tunnel")

#define REQUEST_TIMEOUT	10000

/**
 * Check if server address is valid
 */
bool IsValidServerAddress(const InetAddress &addr, bool *pbMasterServer, bool *pbControlServer, bool *pbUpgradeServer, bool forceResolve);

/**
 * Register session
 */
bool RegisterSession(const shared_ptr<CommSession>& session);

#ifdef _WIN32

#include <openssl/engine.h>

ENGINE *CreateCNGEngine();
bool MatchWindowsStoreCertificate(PCCERT_CONTEXT context, const TCHAR *id);
void SSLSetCertificateId(SSL_CTX *sslctx, const TCHAR *id);

#endif  /* _WIN32 */

class Tunnel;

/**
 * Unique channel ID
 */
static VolatileCounter s_nextChannelId = 0;

/**
 * Tunnel communication channel
 */
class TunnelCommChannel : public AbstractCommChannel
{
private:
   shared_ptr<Tunnel> m_tunnel;  // Keeps tunnel alive while channel is in use
   weak_ptr<CommSession> m_session;
   uint32_t m_id;
   bool m_active;
   VolatileCounter m_closed;
   RingBuffer m_buffer;
#ifdef _WIN32
   CRITICAL_SECTION m_bufferLock;
   CONDITION_VARIABLE m_dataCondition;
#else
   pthread_mutex_t m_bufferLock;
   pthread_cond_t m_dataCondition;
#endif

public:
   TunnelCommChannel(const shared_ptr<Tunnel>& tunnel);
   virtual ~TunnelCommChannel();

   virtual ssize_t send(const void *data, size_t size, Mutex *mutex = nullptr) override;
   virtual ssize_t recv(void *buffer, size_t size, uint32_t timeout = INFINITE) override;
   virtual int poll(uint32_t timeout, bool write = false) override;
   virtual void backgroundPoll(uint32_t timeout, void (*callback)(BackgroundSocketPollResult, AbstractCommChannel*, void*), void *context) override;
   virtual int shutdown() override;
   virtual void close() override;

   uint32_t getId() const { return m_id; }

   void setSession(const shared_ptr<CommSession>& session) { m_session = session; }
   bool isSessionAuthenticated() const
   {
      shared_ptr<CommSession> session = m_session.lock();
      return (session != nullptr) && session->isAuthenticated();
   }

   void putData(const BYTE *data, size_t size);
};

/**
 * Tunnel base class - initiator-agnostic session core shared by outbound and inbound tunnels
 */
class Tunnel
{
protected:
   weak_ptr<Tunnel> m_self;
   InetAddress m_address;
   SOCKET m_socket;
   SSL_CTX *m_context;
   SSL *m_ssl;
   Mutex m_sslLock;
   Mutex m_writeLock;
   Mutex m_stateLock;
   bool m_connected;
   bool m_reset;
   bool m_forceResolve;
   VolatileCounter m_requestId;
   THREAD m_recvThread;
   MsgWaitQueue *m_queue;
   SharedHashMap<uint32_t, TunnelCommChannel> m_channels;
   Mutex m_channelLock;
   int64_t m_lastMessageTime;
   bool m_peerAuthenticated;  // Set once any session in this tunnel was authenticated

   Tunnel(const InetAddress& address);

   int sslWrite(const void *data, size_t size);
   bool sendMessage(const NXCPMessage& msg);
   NXCPMessage *waitForMessage(uint16_t code, uint32_t id) { return (m_queue != nullptr) ? m_queue->waitForMessage(code, id, REQUEST_TIMEOUT) : nullptr; }

   void prepareSetupMessage(NXCPMessage *msg, bool extProvCertificate);
   void processChannelCloseRequest(const NXCPMessage& request);
   void createSession(const NXCPMessage& request);
   void closeAllChannels();

   void recvThread();

   virtual bool processCustomMessage(NXCPMessage *msg) = 0;  // returns true if message was consumed
   virtual bool isIdleTimeoutReached() { return false; }
   virtual bool isAuthenticationTimeoutReached() { return false; }

public:
   virtual ~Tunnel();

   shared_ptr<Tunnel> self() { return m_self.lock(); }

   virtual void disconnect();
   virtual const TCHAR *getDisplayName() const = 0;

   shared_ptr<TunnelCommChannel> createChannel();
   void closeChannel(TunnelCommChannel *channel);
   bool isPeerAuthenticated();
   ssize_t sendChannelData(uint32_t id, const void *data, size_t len);

   void debugPrintf(int level, const TCHAR *format, ...);
};

/**
 * Outbound (agent to server) tunnel
 */
class OutboundTunnel : public Tunnel
{
private:
   TCHAR *m_hostname;
   uint16_t m_port;
   TCHAR *m_certificate;
   char *m_pkeyPassword;
   int m_tlsHandshakeFailures;
   bool m_ignoreClientCertificate;
   BYTE *m_fingerprint; // Server certificate fingerprint

   OutboundTunnel(const TCHAR *hostname, uint16_t port, const TCHAR *certificate, const TCHAR *pkeyPassword, const BYTE *fingerprint);

   bool connectToServer();
   void processHandshakeError(int sslErr, bool certificateLoaded);
   void registerHandshakeFailure(bool certificateLoaded);

   void processBindRequest(NXCPMessage *request);

   X509_REQ *createCertificateRequest(const char *country, const char *org, const char *cn, EVP_PKEY **pkey);
   bool saveCertificate(X509 *cert, EVP_PKEY *key);
   bool loadCertificate();
   bool loadCertificateFromFile();
   bool loadCertificateFromStore();
   bool loadCertificateFromStoreWithPK();
   bool loadCertificateFromStoreWithEngine();

   static THREAD_RESULT THREAD_CALL recvThreadStarter(void *arg);

   bool verifyServerCertificateFingerprint(X509 *cert);

protected:
   virtual bool processCustomMessage(NXCPMessage *msg) override;

public:
   virtual ~OutboundTunnel();

   void checkConnection();

   virtual const TCHAR *getDisplayName() const override { return m_hostname; }
   const TCHAR *getHostname() const { return m_hostname; }

   static shared_ptr<OutboundTunnel> create(const TCHAR *hostname, uint16_t port, const TCHAR *certificate, const TCHAR *pkeyPassword, const BYTE *fingerprint = nullptr);
   static shared_ptr<OutboundTunnel> createFromConfig(const TCHAR *config);
   static shared_ptr<OutboundTunnel> createFromConfig(const ConfigEntry& ce);
};

/**
 * Inbound (server to agent) tunnel established over TLS connection accepted by agent's listener
 */
class InboundTunnel : public Tunnel
{
private:
   TCHAR m_displayName[64];
   int64_t m_startTime;

   InboundTunnel(SOCKET socket, SSL *ssl, const InetAddress& peer);

   void recvThreadWrapper();

protected:
   virtual bool processCustomMessage(NXCPMessage *msg) override;
   virtual bool isIdleTimeoutReached() override;
   virtual bool isAuthenticationTimeoutReached() override;

public:
   virtual ~InboundTunnel() = default;

   virtual void disconnect() override;
   virtual const TCHAR *getDisplayName() const override { return m_displayName; }

   bool setup();

   static shared_ptr<InboundTunnel> create(SOCKET socket, SSL *ssl, const InetAddress& peer);
};

/**
 * Inbound tunnel registry
 */
static SharedObjectArray<InboundTunnel> s_inboundTunnels(0, 16);
static Mutex s_inboundTunnelLock;

/**
 * Unregister inbound tunnel
 */
static void UnregisterInboundTunnel(InboundTunnel *tunnel)
{
   LockGuard lockGuard(s_inboundTunnelLock);
   for(int i = 0; i < s_inboundTunnels.size(); i++)
      if (s_inboundTunnels.get(i) == tunnel)
      {
         s_inboundTunnels.remove(i);
         break;
      }
}

/**
 * Tunnel base class constructor
 */
Tunnel::Tunnel(const InetAddress& address) : m_channelLock(MutexType::FAST)
{
   m_address = address;
   m_socket = INVALID_SOCKET;
   m_context = nullptr;
   m_ssl = nullptr;
   m_connected = false;
   m_reset = false;
   m_forceResolve = false;
   m_requestId = 0;
   m_recvThread = INVALID_THREAD_HANDLE;
   m_queue = nullptr;
   m_lastMessageTime = 0;
   m_peerAuthenticated = false;
}

/**
 * Tunnel base class destructor
 */
Tunnel::~Tunnel()
{
   disconnect();
   if (m_socket != INVALID_SOCKET)
      closesocket(m_socket);
   if (m_ssl != nullptr)
      SSL_free(m_ssl);
   if (m_context != nullptr)
      SSL_CTX_free(m_context);
}

/**
 * Outbound tunnel constructor
 */
OutboundTunnel::OutboundTunnel(const TCHAR *hostname, uint16_t port, const TCHAR *certificate, const TCHAR *pkeyPassword, const BYTE *fingerprint)
   : Tunnel(InetAddress())
{
   m_hostname = MemCopyString(hostname);
   m_port = port;
   m_certificate = MemCopyString(certificate);
#ifdef UNICODE
   m_pkeyPassword = UTF8StringFromWideString(pkeyPassword);
#else
   m_pkeyPassword = MemCopyStringA(pkeyPassword);
#endif
   m_tlsHandshakeFailures = 0;
   m_ignoreClientCertificate = false;
   m_fingerprint = fingerprint == nullptr ? nullptr : MemCopyBlock(fingerprint, SHA256_DIGEST_SIZE);
}

/**
 * Outbound tunnel destructor
 */
OutboundTunnel::~OutboundTunnel()
{
   disconnect();
   MemFree(m_hostname);
   MemFree(m_certificate);
   MemFree(m_pkeyPassword);
   MemFree(m_fingerprint);
}

/**
 * Debug output
 */
void Tunnel::debugPrintf(int level, const TCHAR *format, ...)
{
   va_list args;
   va_start(args, format);
   TCHAR buffer[8192];
   _vsntprintf(buffer, 8192, format, args);
   va_end(args);
   nxlog_debug_tag(DEBUG_TAG, level, _T("%s: %s"), getDisplayName(), buffer);
}

/**
 * Force disconnect
 */
void Tunnel::disconnect()
{
   m_stateLock.lock();
   if (m_socket != INVALID_SOCKET)
      shutdown(m_socket, SHUT_RDWR);
   m_connected = false;
   ThreadJoin(m_recvThread);
   m_recvThread = INVALID_THREAD_HANDLE;
   delete_and_null(m_queue);
   m_stateLock.unlock();

   closeAllChannels();
}

/**
 * Close all channels
 */
void Tunnel::closeAllChannels()
{
   SharedObjectArray<TunnelCommChannel> channels(g_maxCommSessions, 16);
   m_channelLock.lock();
   auto it = m_channels.begin();
   while(it.hasNext())
      channels.add(it.next());
   m_channelLock.unlock();

   for(int i = 0; i < channels.size(); i++)
      channels.get(i)->close();
}

/**
 * Receiver thread starter
 */
THREAD_RESULT THREAD_CALL OutboundTunnel::recvThreadStarter(void *arg)
{
   char name[256];
#ifdef UNICODE
   snprintf(name, 256, "TunnelRecvThread/%S", static_cast<OutboundTunnel*>(arg)->m_hostname);
#else
   snprintf(name, 256, "TunnelRecvThread/%s", static_cast<OutboundTunnel*>(arg)->m_hostname);
#endif
   static_cast<OutboundTunnel*>(arg)->recvThread();
   return THREAD_OK;
}

/**
 * Receiver thread
 */
void Tunnel::recvThread()
{
   TlsMessageReceiver receiver(m_socket, m_ssl, &m_sslLock, 8192, MAX_AGENT_MSG_SIZE);
   while(m_connected)
   {
      if (isAuthenticationTimeoutReached())
      {
         debugPrintf(4, _T("Receiver thread stopped (peer did not authenticate any session within %d seconds)"), PEER_AUTHENTICATION_TIMEOUT / 1000);
         m_reset = true;
         break;
      }

      MessageReceiverResult result;
      NXCPMessage *msg = receiver.readMessage(1000, &result);
      if (msg != nullptr)
      {
         m_lastMessageTime = GetMonotonicClockTime();

         if (nxlog_get_debug_level_tag(DEBUG_TAG) >= 6)
         {
            TCHAR buffer[64];
            debugPrintf(6, _T("Received message %s (%u)"), NXCPMessageCodeName(msg->getCode(), buffer), msg->getId());
         }

         if (msg->getCode() == CMD_RESET_TUNNEL)
         {
            m_reset = true;
            debugPrintf(4, _T("Receiver thread stopped (tunnel reset)"));
            delete msg;
            break;
         }

         switch(msg->getCode())
         {
            case CMD_CREATE_CHANNEL:
               createSession(*msg);
               break;
            case CMD_CHANNEL_DATA:
               if (msg->isBinary())
               {
                  m_channelLock.lock();
                  shared_ptr<TunnelCommChannel> channel = m_channels.getShared(msg->getId());
                  m_channelLock.unlock();
                  if (channel != nullptr)
                  {
                     channel->putData(msg->getBinaryData(), msg->getBinaryDataSize());
                  }
               }
               break;
            case CMD_CLOSE_CHANNEL:
               processChannelCloseRequest(*msg);
               break;
            default:
               if (!processCustomMessage(msg))
                  m_queue->put(msg);
               msg = nullptr; // prevent message deletion (ownership transferred)
               break;
         }
         delete msg;
      }
      else if (result != MSGRECV_TIMEOUT)
      {
         debugPrintf(4, _T("Receiver thread stopped (%s)"), AbstractMessageReceiver::resultToText(result));
         m_reset = true;
         break;
      }
      else if (isIdleTimeoutReached())
      {
         debugPrintf(4, _T("Receiver thread stopped (connection idle timeout)"));
         m_reset = true;
         break;
      }
   }
   nxlog_report_event(61, NXLOG_WARNING, 1, _T("Tunnel with %s closed"), getDisplayName());
}

/**
 * Process tunnel messages specific to outbound tunnels
 */
bool OutboundTunnel::processCustomMessage(NXCPMessage *msg)
{
   if (msg->getCode() != CMD_BIND_AGENT_TUNNEL)
      return false;
   ThreadPoolExecute(g_commThreadPool, this, &OutboundTunnel::processBindRequest, msg);
   return true;
}

/**
 * Write to SSL
 */
int Tunnel::sslWrite(const void *data, size_t size)
{
   if (!m_connected || m_reset)
      return -1;

   bool canRetry;
   int bytes;
   m_writeLock.lock();
   do
   {
      canRetry = false;
      m_sslLock.lock();
      bytes = SSL_write(m_ssl, data, static_cast<int>(size));
      if (bytes <= 0)
      {
         int err = SSL_get_error(m_ssl, bytes);
         if ((err == SSL_ERROR_WANT_READ) || (err == SSL_ERROR_WANT_WRITE))
         {
            m_sslLock.unlock();
            SocketPoller sp(err == SSL_ERROR_WANT_WRITE);
            sp.add(m_socket);
            if (sp.poll(REQUEST_TIMEOUT) > 0)
               canRetry = true;
            m_sslLock.lock();
         }
         else
         {
            debugPrintf(7, _T("SSL_write error (bytes=%d ssl_err=%d socket_err=%d)"), bytes, err, WSAGetLastError());
            if (err == SSL_ERROR_SSL)
               LogOpenSSLErrorStack(7);
         }
      }
      m_sslLock.unlock();
   }
   while(canRetry);
   m_writeLock.unlock();
   return bytes;
}

/**
 * Send message
 */
bool Tunnel::sendMessage(const NXCPMessage& msg)
{
   if (!m_connected || m_reset)
      return false;

   if (nxlog_get_debug_level_tag(DEBUG_TAG) >= 6)
   {
      TCHAR buffer[64];
      debugPrintf(6, _T("Sending message %s (%u)"), NXCPMessageCodeName(msg.getCode(), buffer), msg.getId());
   }
   NXCP_MESSAGE *data = msg.serialize(false);
   bool success = (sslWrite(data, ntohl(data->size)) == ntohl(data->size));
   MemFree(data);
   return success;
}

/**
 * Fill tunnel setup message with agent information
 */
void Tunnel::prepareSetupMessage(NXCPMessage *msg, bool extProvCertificate)
{
   msg->setField(VID_AGENT_VERSION, NETXMS_VERSION_STRING);
   msg->setField(VID_AGENT_BUILD_TAG, NETXMS_BUILD_TAG);
   msg->setField(VID_AGENT_ID, g_agentId);
   msg->setField(VID_SYS_NAME, g_systemName);
   msg->setField(VID_ZONE_UIN, g_zoneUIN);
   msg->setField(VID_USERAGENT_INSTALLED, IsUserAgentInstalled());
   msg->setField(VID_AGENT_PROXY, (g_dwFlags & AF_ENABLE_PROXY) ? true : false);
   msg->setField(VID_SNMP_PROXY, (g_dwFlags & AF_ENABLE_SNMP_PROXY) ? true : false);
   msg->setField(VID_SNMP_TRAP_PROXY, (g_dwFlags & AF_ENABLE_SNMP_TRAP_PROXY) ? true : false);
   msg->setField(VID_SYSLOG_PROXY, (g_dwFlags & AF_ENABLE_SYSLOG_PROXY) ? true : false);
   msg->setField(VID_EXTPROV_CERTIFICATE, extProvCertificate);

   BYTE hwid[HARDWARE_ID_LENGTH];
   if (GetSystemHardwareId(hwid))
      msg->setField(VID_HARDWARE_ID, hwid, sizeof(hwid));

   char serial[256];
   if (GetHardwareSerialNumber(serial, sizeof(serial)))
      msg->setFieldFromMBString(VID_SERIAL_NUMBER, serial);

   TCHAR hostname[256];
   if (GetLocalHostName(hostname, 256, true))
      msg->setField(VID_HOSTNAME, hostname);
   if (GetLocalHostName(hostname, 256, false))
      msg->setField(VID_OS_HOSTNAME, hostname);

   VirtualSession session(0);
   TCHAR buffer[MAX_RESULT_LENGTH];
   if (GetMetricValue(_T("System.PlatformName"), buffer, &session) == ERR_SUCCESS)
      msg->setField(VID_PLATFORM_NAME, buffer);
   if (GetMetricValue(_T("System.OSPlatformName"), buffer, &session) == ERR_SUCCESS)
      msg->setField(VID_OS_PLATFORM_NAME, buffer);
   if (GetMetricValue(_T("System.UName"), buffer, &session) == ERR_SUCCESS)
      msg->setField(VID_SYS_DESCRIPTION, buffer);

   StringList ifList;
   if (GetListValue(_T("Net.InterfaceList"), &ifList, &session) == ERR_SUCCESS)
   {
      HashSet<MacAddress> macAddressList;
      for(int i = 0; i < ifList.size(); i++)
      {
         TCHAR buffer[MAX_RESULT_LENGTH];
         ExtractWord(ifList.get(i), buffer, 3);
         MacAddress macAddr = MacAddress::parse(buffer);
         if (macAddr.isValid())
            macAddressList.put(macAddr);
      }
      msg->setField(VID_MAC_ADDR_COUNT, macAddressList.size());
      uint32_t fieldId = VID_MAC_ADDR_LIST_BASE;
      for(const MacAddress *m : macAddressList)
         msg->setField(fieldId++, *m);
   }
}

/**
 * Load certificate for this tunnel from file
 */
bool OutboundTunnel::loadCertificate()
{
   return ((m_certificate != nullptr) && (*m_certificate == _T('@'))) ? loadCertificateFromStore() : loadCertificateFromFile();
}

/**
 * Load certificate for this tunnel from file
 */
bool OutboundTunnel::loadCertificateFromFile()
{
   debugPrintf(6, _T("Loading certificate from file"));

   const TCHAR *name;
   TCHAR prefix[48], nameBuffer[MAX_PATH];
   if (m_certificate == nullptr)
   {
      BYTE addressHash[SHA1_DIGEST_SIZE];
#ifdef UNICODE
      char *un = MBStringFromWideString(m_hostname);
      CalculateSHA1Hash((BYTE *)un, strlen(un), addressHash);
      MemFree(un);
#else
      CalculateSHA1Hash((BYTE *)m_hostname, strlen(m_hostname), addressHash);
#endif

      BinToStr(addressHash, SHA1_DIGEST_SIZE, prefix);
      _sntprintf(nameBuffer, MAX_PATH, _T("%s%s.crt"), g_certificateDirectory, prefix);
      name = nameBuffer;
   }
   else
   {
      name = m_certificate;
      debugPrintf(4, _T("Using externally provisioned certificate \"%s\""), name);
   }

   FILE *f = _tfopen(name, _T("r"));
   if (f == nullptr)
   {
      debugPrintf(4, _T("Cannot open file \"%s\" (%s)"), name, _tcserror(errno));
      if ((errno == ENOENT) && (m_certificate == nullptr))
      {
         // Try fallback file
         BYTE addressHash[SHA1_DIGEST_SIZE];
         m_address.buildHashKey(addressHash);
         BinToStr(addressHash, 18, prefix);
         _sntprintf(nameBuffer, MAX_PATH, _T("%s%s.crt"), g_certificateDirectory, prefix);

         f = _tfopen(nameBuffer, _T("r"));
         if (f == nullptr)
         {
            debugPrintf(4, _T("Cannot open file \"%s\" (%s)"), nameBuffer, _tcserror(errno));
            return false;
         }
      }
      else
      {
         return false;
      }
   }

   X509 *cert = PEM_read_X509(f, nullptr, nullptr, nullptr);
   if (cert == nullptr)
   {
      debugPrintf(4, _T("Cannot load certificate from file \"%s\""), name);
      fclose(f);
      return false;
   }

   // For externally provisioned certificate expect key to follow certificate in same PEM file
   if (m_certificate == nullptr)
   {
      fclose(f);
      _sntprintf(nameBuffer, MAX_PATH, _T("%s%s.key"), g_certificateDirectory, prefix);
      f = _tfopen(nameBuffer, _T("r"));
      if (f == nullptr)
      {
         debugPrintf(4, _T("Cannot open file \"%s\" (%s)"), nameBuffer, _tcserror(errno));
         X509_free(cert);
         return false;
      }
   }

   EVP_PKEY *key = PEM_read_PrivateKey(f, nullptr, nullptr, (void *)((m_pkeyPassword != nullptr) ? m_pkeyPassword : "nxagentd"));
   fclose(f);

   if (key == nullptr)
   {
      debugPrintf(4, _T("Cannot load private key from file \"%s\""), name);
      X509_free(cert);
      return false;
   }

   bool success = false;
   if (SSL_CTX_use_certificate(m_context, cert) == 1)
   {
      if (SSL_CTX_use_PrivateKey(m_context, key) == 1)
      {
         debugPrintf(4, _T("Certificate and private key loaded"));
         success = true;
      }
      else
      {
         debugPrintf(4, _T("Cannot set private key"));
      }
   }
   else
   {
      debugPrintf(4, _T("Cannot set certificate"));
   }

   X509_free(cert);
   EVP_PKEY_free(key);
   return success;
}

/**
 * Mutex for engine load
 */
#ifdef _WIN32
static Mutex s_mutexEngineLoad;
#endif

/**
 * Load certificate for this tunnel from Windows store
 */
bool OutboundTunnel::loadCertificateFromStore()
{
#ifdef _WIN32
   debugPrintf(6, _T("Loading certificate from system certificate store"));
   if (loadCertificateFromStoreWithPK())
      return true;
   return loadCertificateFromStoreWithEngine();
#else
   debugPrintf(2, _T("Loading certificate from system store supported only on Windows platform"));
   return false;
#endif
}

/**
 * Load certificate for this tunnel from Windows store with private key
 */
bool OutboundTunnel::loadCertificateFromStoreWithPK()
{
#if defined(_WIN32) && (_WIN32_WINNT >= 0x0600)   // CNG key export (ncrypt.dll) is Vista+
   HCERTSTORE hStore = CertOpenStore(CERT_STORE_PROV_SYSTEM_A, 0, 0,
         CERT_STORE_OPEN_EXISTING_FLAG | CERT_STORE_READONLY_FLAG | CERT_SYSTEM_STORE_LOCAL_MACHINE, "MY");
   if (hStore == nullptr)
   {
      TCHAR buffer[1024];
      debugPrintf(4, _T("loadCertificateFromStoreWithPK: cannot open certificate store \"MY\" for local system(%s)"),
            GetSystemErrorText(GetLastError(), buffer, 1024));
      return false;
   }

   PCCERT_CONTEXT context = nullptr;
   while ((context = CertEnumCertificatesInStore(hStore, context)) != nullptr)
   {
      if (MatchWindowsStoreCertificate(context, &m_certificate[1]))
      {
         TCHAR certName[1024];
         CertGetNameString(context, CERT_NAME_SIMPLE_DISPLAY_TYPE, 0, nullptr, certName, 1024);
         debugPrintf(5, _T("loadCertificateFromStoreWithPK: certificate %s matched"), certName);

         HCRYPTPROV_OR_NCRYPT_KEY_HANDLE keyHandle = 0;
         DWORD spec;
         BOOL owned;
         BOOL success = CryptAcquireCertificatePrivateKey(context, CRYPT_ACQUIRE_ONLY_NCRYPT_KEY_FLAG, nullptr, &keyHandle, &spec, &owned);
         if (!success || (spec != CERT_NCRYPT_KEY_SPEC) || !owned)
         {
            TCHAR buffer[1024];
            debugPrintf(5, _T("loadCertificateFromStoreWithPK: cannot acquire private key (%s)"),
                  GetSystemErrorText(GetLastError(), buffer, 1024));
            if (success && owned && (spec != CERT_NCRYPT_KEY_SPEC))
               CryptReleaseContext(keyHandle, 0);
            continue;
         }

         DWORD blobSize = 0;
         SECURITY_STATUS status = NCryptExportKey(keyHandle, 0, BCRYPT_RSAFULLPRIVATE_BLOB, NULL, NULL, 0, &blobSize, NCRYPT_SILENT_FLAG);
         if (status != ERROR_SUCCESS)
         {
            TCHAR buffer[1024];
            debugPrintf(5, _T("loadCertificateFromStoreWithPK: key export failed (%s)"), GetSystemErrorText(status, buffer, 1024));
            NCryptFreeObject(keyHandle);
            continue;
         }

         BYTE *blob = MemAllocArray<BYTE>(blobSize);
         status = NCryptExportKey(keyHandle, 0, BCRYPT_RSAFULLPRIVATE_BLOB, NULL, blob, blobSize, &blobSize, NCRYPT_SILENT_FLAG);
         if (status != ERROR_SUCCESS)
         {
            TCHAR buffer[1024];
            debugPrintf(5, _T("loadCertificateFromStoreWithPK: key export failed (%s)"), GetSystemErrorText(status, buffer, 1024));
            NCryptFreeObject(keyHandle);
            MemFree(blob);
            continue;
         }
         NCryptFreeObject(keyHandle);
         BCRYPT_RSAKEY_BLOB *header = reinterpret_cast<BCRYPT_RSAKEY_BLOB*>(blob);
         debugPrintf(7, _T("loadCertificateFromStoreWithPK: key exported (%d bits)"), header->BitLength);

         BIGNUM *n = BN_bin2bn(blob + sizeof(BCRYPT_RSAKEY_BLOB) + header->cbPublicExp, header->cbModulus, nullptr);
         BIGNUM *e = BN_bin2bn(blob + sizeof(BCRYPT_RSAKEY_BLOB), header->cbPublicExp, nullptr);
         BIGNUM *d = BN_bin2bn(blob + sizeof(BCRYPT_RSAKEY_BLOB) +
                  header->cbPublicExp + header->cbModulus + header->cbPrime1 * 3 + header->cbPrime2 * 2,
               header->cbModulus, nullptr);
         MemFree(blob);
         if ((n == nullptr) || (e == nullptr) || (d == nullptr))
         {
            debugPrintf(5, _T("loadCertificateFromStoreWithPK: key component conversion failed"));
            BN_free(n);
            BN_free(e);
            BN_free(d);
            continue;
         }

         RSA *rsa = RSA_new();
         if (!RSA_set0_key(rsa, n, e, d))
         {
            debugPrintf(5, _T("loadCertificateFromStoreWithPK: key component conversion failed"));
            BN_free(n);
            BN_free(e);
            BN_free(d);
            RSA_free(rsa);
            continue;
         }

         EVP_PKEY *pkey = EVP_PKEY_new();
         EVP_PKEY_assign_RSA(pkey, rsa);

         const unsigned char *in = context->pbCertEncoded;
         X509 *cert = d2i_X509(nullptr, &in, context->cbCertEncoded);
         if (cert == nullptr)
         {
            debugPrintf(5, _T("loadCertificateFromStoreWithPK: cannot decode certificate"));
            EVP_PKEY_free(pkey);
            continue;
         }

         success = false;
         if (SSL_CTX_use_certificate(m_context, cert) == 1)
         {
            if (SSL_CTX_use_PrivateKey(m_context, pkey) == 1)
            {
               debugPrintf(4, _T("Certificate and private key loaded"));
               success = true;
            }
            else
            {
               debugPrintf(4, _T("Cannot set private key"));
            }
         }
         else
         {
            debugPrintf(4, _T("Cannot set certificate"));
         }

         X509_free(cert);
         EVP_PKEY_free(pkey);

         if (success)
         {
            CertFreeCertificateContext(context);
            break;
         }
      }
   }

   CertCloseStore(hStore, 0);

   if (context == nullptr)
   {
      debugPrintf(5, _T("loadCertificateFromStoreWithPK: no matching certificates in store"));
      return false;
   }

   return true;
#else
   return false;
#endif
}

/**
 * Load certificate for this tunnel from Windows store using crypto engine
 */
bool OutboundTunnel::loadCertificateFromStoreWithEngine()
{
#if defined(_WIN32) && (_WIN32_WINNT >= 0x0600)   // CNG OpenSSL engine (ncrypt.dll) is Vista+
   debugPrintf(6, _T("Fallback to OpenSSL engine for signing (will switch to TLS 1.1)"));

   s_mutexEngineLoad.lock();

   ENGINE *e = CreateCNGEngine();
   if (e == nullptr)
   {
      debugPrintf(2, _T("Cannot create OpenSSL engine"));
      s_mutexEngineLoad.unlock();
      return false;
   }

   if (ENGINE_init(e))
   {
      debugPrintf(6, _T("OpenSSL engine initialized"));
   }
   else
   {
      debugPrintf(2, _T("Cannot initialize OpenSSL engine"));
      ENGINE_free(e);
      s_mutexEngineLoad.lock();
      return false;
   }

   s_mutexEngineLoad.unlock();

   if (!SSL_CTX_set_client_cert_engine(m_context, e))
   {
      debugPrintf(2, _T("Cannot select engine in SSL context"));
      ENGINE_finish(e);
      ENGINE_free(e);
      return false;
   }

   SSLSetCertificateId(m_context, &m_certificate[1]);

   // Disable TLS 1.2+ because of this OpenSSL issue:
   // https://github.com/openssl/openssl/issues/12859
   SSL_CTX_set_options(m_context, SSL_CTX_get_options(m_context) | SSL_OP_NO_TLSv1_2 | SSL_OP_NO_TLSv1_3);

   ENGINE_free(e);
   return true;
#else
   return false;
#endif
}

/**
 * SSL message callback
 */
static void SSLInfoCallback(const SSL *ssl, int where, int ret)
{
   if (where & SSL_CB_ALERT)
   {
      nxlog_debug_tag(_T("ssl"), 4, _T("SSL %s alert: %hs (%hs)"), (where & SSL_CB_READ) ? _T("read") : _T("write"),
               SSL_alert_type_string_long(ret), SSL_alert_desc_string_long(ret));
   }
   else if (where & SSL_CB_HANDSHAKE_START)
   {
      nxlog_debug_tag(_T("ssl"), 6, _T("SSL handshake start (%hs)"), SSL_state_string_long(ssl));
   }
   else if (where & SSL_CB_HANDSHAKE_DONE)
   {
      nxlog_debug_tag(_T("ssl"), 6, _T("SSL handshake done (%hs)"), SSL_state_string_long(ssl));
   }
   else
   {
      int method = where & ~SSL_ST_MASK;
      const TCHAR *prefix;
      if (method & SSL_ST_CONNECT)
         prefix = _T("SSL_connect");
      else if (method & SSL_ST_ACCEPT)
         prefix = _T("SSL_accept");
      else
         prefix = _T("undefined");

      if (where & SSL_CB_LOOP)
      {
         nxlog_debug_tag(_T("ssl"), 6, _T("%s: %hs"), prefix, SSL_state_string_long(ssl));
      }
      else if (where & SSL_CB_EXIT)
      {
         if (ret == 0)
            nxlog_debug_tag(_T("ssl"), 3, _T("%s: failed in %hs"), prefix, SSL_state_string_long(ssl));
         else if (ret < 0)
            nxlog_debug_tag(_T("ssl"), 3, _T("%s: error in %hs"), prefix, SSL_state_string_long(ssl));
      }
   }
}

/**
 * Certificate verification callback
 */
static int CertVerifyCallback(int success, X509_STORE_CTX *ctx)
{
   if (!success)
   {
      X509 *cert = X509_STORE_CTX_get_current_cert(ctx);
      int error = X509_STORE_CTX_get_error(ctx);
      int depth = X509_STORE_CTX_get_error_depth(ctx);
      char subjectName[1024];
      X509_NAME_oneline(X509_get_subject_name(cert), subjectName, 1024);
      nxlog_debug_tag(DEBUG_TAG, 4, _T("Certificate \"%hs\" verification error %d (%hs) at depth %d"),
             subjectName, error, X509_verify_cert_error_string(error), depth);
   }
   return success;
}

/**
 * Verify server certificate
 */
static bool VerifyServerCertificate(X509 *cert)
{
   X509_STORE *trustedCertificateStore = CreateTrustedCertificatesStore(g_trustedRootCertificates, true);
   if (trustedCertificateStore == nullptr)
   {
      nxlog_write_tag(NXLOG_WARNING, DEBUG_TAG, _T("VerifyServerCertificate: cannot create certificate store"));
      return false;
   }

   bool valid = false;
   X509_STORE_CTX *ctx = X509_STORE_CTX_new();
   if (ctx != nullptr)
   {
      X509_STORE_CTX_init(ctx, trustedCertificateStore, cert, nullptr);
      X509_STORE_CTX_set_verify_cb(ctx, CertVerifyCallback);
      if (X509_verify_cert(ctx))
      {
         STACK_OF(X509) *chain = X509_STORE_CTX_get0_chain(ctx);
         if (sk_X509_num(chain) > 1)
         {
            String dp = GetCertificateCRLDistributionPoint(cert);
            if (!dp.isEmpty())
            {
               nxlog_debug_tag(DEBUG_TAG, 4, _T("VerifyServerCertificate: certificate CRL DP: %s"), dp.cstr());
               AddRemoteCRL(dp.getUTF8StdString().c_str(), true);
            }

            X509 *issuer = sk_X509_value(chain, 1);
            if (!CheckCertificateRevocation(cert, issuer))
            {
               valid = true;
            }
            else
            {
               nxlog_debug_tag(DEBUG_TAG, 4, _T("VerifyServerCertificate: certificate is revoked"));
            }
         }
         else
         {
            // Certificate itself is a trusted root (self-signed certificate in trusted store), no issuer to check revocation against
            nxlog_debug_tag(DEBUG_TAG, 4, _T("VerifyServerCertificate: certificate is trusted directly, CRL check skipped"));
            valid = true;
         }
      }
      else
      {
         nxlog_debug_tag(DEBUG_TAG, 4, _T("VerifyServerCertificate: verification failed (%hs)"), X509_verify_cert_error_string(X509_STORE_CTX_get_error(ctx)));
      }
      X509_STORE_CTX_free(ctx);
   }
   else
   {
      TCHAR buffer[256];
      nxlog_debug_tag(DEBUG_TAG, 3, _T("VerifyServerCertificate: X509_STORE_CTX_new() failed: %s"), _ERR_error_tstring(ERR_get_error(), buffer));
   }
   X509_STORE_free(trustedCertificateStore);
   return valid;
}

/**
 * Verify fingerprint of server certificate. Only peer's own certificate is checked, because it is the only one
 * bound to the private key used in TLS handshake - other certificates sent by the peer prove nothing about its identity.
 */
bool OutboundTunnel::verifyServerCertificateFingerprint(X509 *cert)
{
   BYTE md[SHA256_DIGEST_SIZE];
   return X509_digest(cert, EVP_sha256(), md, nullptr) && !memcmp(md, m_fingerprint, SHA256_DIGEST_SIZE);
}

/**
 * Process handshake error
 */
void OutboundTunnel::processHandshakeError(int sslErr, bool certificateLoaded)
{
   debugPrintf(4, _T("TLS handshake failed (ssl_err=%d socket_err=%d)"), sslErr, WSAGetLastError());

   char buffer[128];
   unsigned long error;
   while((error = ERR_get_error()) != 0)
   {
      ERR_error_string_n(error, buffer, sizeof(buffer));
      debugPrintf(5, _T("Caused by: %hs"), buffer);
   }

   registerHandshakeFailure(certificateLoaded);
}

/**
 * Register TLS handshake failure (including connection closed by server before tunnel setup is completed).
 * After too many failures with agent certificate next connection attempt will be made without it.
 */
void OutboundTunnel::registerHandshakeFailure(bool certificateLoaded)
{
   if (certificateLoaded)
   {
      m_tlsHandshakeFailures++;
      if (m_tlsHandshakeFailures >= 10)
      {
         m_ignoreClientCertificate = true;
         m_tlsHandshakeFailures = 0;
         debugPrintf(4, _T("Next connection attempt will ignore agent certificate"));
      }
   }
}

/**
 * Connect to server
 */
bool OutboundTunnel::connectToServer()
{
   m_stateLock.lock();

   // Cleanup from previous connection attempt
   if (m_socket != INVALID_SOCKET)
      closesocket(m_socket);
   if (m_ssl != nullptr)
      SSL_free(m_ssl);
   if (m_context != nullptr)
      SSL_CTX_free(m_context);

   m_socket = INVALID_SOCKET;
   m_context = nullptr;
   m_ssl = nullptr;

   m_address = InetAddress::resolveHostName(m_hostname);
   if (!m_address.isValidUnicast())
   {
      debugPrintf(4, _T("Server address cannot be resolved or is not valid"));
      m_stateLock.unlock();
      return false;
   }

   // Create socket and connect
   m_socket = ConnectToHost(m_address, m_port, REQUEST_TIMEOUT);
   if (m_socket == INVALID_SOCKET)
   {
      TCHAR buffer[1024];
      debugPrintf(4, _T("Cannot establish connection (%s)"), GetLastSocketErrorText(buffer, 1024));
      m_stateLock.unlock();
      return false;
   }

   // Setup secure connection
   const SSL_METHOD *method = TLS_method();
   if (method == nullptr)
   {
      debugPrintf(4, _T("Cannot obtain TLS method"));
      m_stateLock.unlock();
      return false;
   }

   m_context = SSL_CTX_new(method);
   if (m_context == nullptr)
   {
      debugPrintf(4, _T("Cannot create TLS context"));
      m_stateLock.unlock();
      return false;
   }
   if (g_dwFlags & AF_ENABLE_SSL_TRACE)
   {
      SSL_CTX_set_info_callback(m_context, SSLInfoCallback);
   }
#ifdef SSL_OP_NO_COMPRESSION
   SSL_CTX_set_options(m_context, SSL_OP_NO_SSLv2 | SSL_OP_NO_SSLv3 | SSL_OP_NO_COMPRESSION);
#else
   SSL_CTX_set_options(m_context, SSL_OP_NO_SSLv2 | SSL_OP_NO_SSLv3);
#endif
   bool certificateLoaded = m_ignoreClientCertificate ? false : loadCertificate();
   m_ignoreClientCertificate = false;  // reset ignore flag for next try

   m_ssl = SSL_new(m_context);
   if (m_ssl == nullptr)
   {
      debugPrintf(4, _T("Cannot create SSL object"));
      m_stateLock.unlock();
      return false;
   }

   SSL_set_connect_state(m_ssl);
   SSL_set_fd(m_ssl, (int)m_socket);

   TLSHandshakeResult handshakeResult = PerformTLSHandshake(m_ssl, m_socket, REQUEST_TIMEOUT, DEBUG_TAG, 4, getDisplayName());
   if (handshakeResult != TLSHandshakeResult::SUCCESS)
   {
      if (handshakeResult == TLSHandshakeResult::FAILURE)
         registerHandshakeFailure(certificateLoaded);
      m_stateLock.unlock();
      return false;
   }

   // Check if TLS connection still valid. If agent's certificate verification fails on server side,
   // TLS handshake still completes successfully on agent side
   bool canRead = (SSL_pending(m_ssl) != 0);
   if (!canRead)
   {
      SocketPoller sp;
      sp.add(m_socket);
      canRead = (sp.poll(1000) > 0);
   }
   if (canRead)
   {
      // Server will wait for first message from agent, so we can attempt read here without loosing incoming NXCP messages
      char buffer[16];
      int rc = SSL_read(m_ssl, buffer, sizeof(buffer));
      if (rc <= 0)
      {
         int sslErr = SSL_get_error(m_ssl, rc);
         if ((sslErr != SSL_ERROR_WANT_READ) && (sslErr != SSL_ERROR_WANT_WRITE))
         {
            processHandshakeError(sslErr, certificateLoaded);
            m_stateLock.unlock();
            return false;
         }
      }
   }

   // Failure counter is not reset here because alert from server may still be on its way
   debugPrintf(6, _T("TLS handshake completed"));

   // Check server certificate
   X509 *cert = SSL_get_peer_certificate(m_ssl);
   if (cert == nullptr)
   {
      debugPrintf(4, _T("Server certificate not provided"));
      if (m_socket != INVALID_SOCKET)
      {
         shutdown(m_socket, SHUT_RDWR);
         m_socket = INVALID_SOCKET;
      }
      m_stateLock.unlock();
      return false;
   }

   String subject = GetCertificateSubjectString(cert);
   String issuer = GetCertificateIssuerString(cert);
   debugPrintf(4, _T("Server certificate subject is %s"), subject.cstr());
   debugPrintf(4, _T("Server certificate issuer is %s"), issuer.cstr());

   bool isValid = true;
   if ((g_dwFlags & AF_CHECK_SERVER_CERTIFICATE) || (m_fingerprint != nullptr))
   {
      debugPrintf(3, _T("Verifying server certificate"));
      isValid = VerifyServerCertificate(cert);
      debugPrintf(3, _T("Certificate \"%s\" for issuer %s - verification %s"), subject.cstr(), issuer.cstr(), isValid ? _T("successful") : _T("failed"));
   }
   else
   {
      debugPrintf(3, _T("Server certificate verification is disabled"));
   }

   if (isValid)
   {
      if (m_fingerprint != nullptr)
      {
         debugPrintf(3, _T("Verifying server certificate fingerprint"));
         isValid = verifyServerCertificateFingerprint(cert);
         debugPrintf(3, _T("Certificate \"%s\" for issuer %s - fingerprint verification %s"), subject.cstr(), issuer.cstr(), isValid ? _T("successful") : _T("failed"));
      }
      else
      {
         debugPrintf(3, _T("Server certificate pinning is disabled"));
      }
   }

   X509_free(cert);
   if (!isValid)
   {
      if (m_socket != INVALID_SOCKET)
      {
         shutdown(m_socket, SHUT_RDWR);
         m_socket = INVALID_SOCKET;
      }
      m_stateLock.unlock();
      return false;
   }

   // Setup receiver
   delete m_queue;
   m_queue = new MsgWaitQueue();
   m_connected = true;
   m_recvThread = ThreadCreateEx(OutboundTunnel::recvThreadStarter, 0, this);

   m_stateLock.unlock();

   m_requestId = 0;

   // Do handshake
   NXCPMessage msg(CMD_SETUP_AGENT_TUNNEL, InterlockedIncrement(&m_requestId), 4);  // Use version 4 during setup
   prepareSetupMessage(&msg, m_certificate != nullptr);
   sendMessage(msg);

   NXCPMessage *response = waitForMessage(CMD_REQUEST_COMPLETED, msg.getId());
   if (response == nullptr)
   {
      // Receiver thread sets reset flag when connection is closed. Check it before calling disconnect(), which also causes receiver thread to stop.
      bool connectionClosed = m_reset;
      debugPrintf(4, _T("Cannot configure tunnel (%s)"), connectionClosed ? _T("connection closed") : _T("request timeout"));
      disconnect();
      if (connectionClosed)
         registerHandshakeFailure(certificateLoaded);  // Most likely agent certificate was rejected by server
      return false;
   }

   uint32_t rcc = response->getFieldAsUInt32(VID_RCC);
   delete response;
   if (rcc != ERR_SUCCESS)
   {
      debugPrintf(4, _T("Cannot configure tunnel (error %d)"), rcc);
      disconnect();
      return false;
   }

   m_tlsHandshakeFailures = 0;

   // Force master/control server DNS names resolve after new tunnel is established
   // This will fix the following situation:
   //    - server DNS name was not available at agent startup
   //    - DNS name was resolved later and used for establishing tunnel
   //    - first session from server got wrong access because DNS name in server info structure still unresolved
   m_forceResolve = true;

   nxlog_report_event(60, NXLOG_INFO, 1, _T("Tunnel with %s established"), m_hostname);
   return true;
}

/**
 * Check tunnel connection and connect as needed
 */
void OutboundTunnel::checkConnection()
{
   if (m_reset)
   {
      m_reset = false;
      disconnect();
      debugPrintf(3, _T("Resetting tunnel"));
      if (connectToServer())
         debugPrintf(3, _T("Tunnel is active"));
   }
   else if (!m_connected)
   {
      if (connectToServer())
         debugPrintf(3, _T("Tunnel is active"));
   }
   else
   {
      NXCPMessage msg(CMD_KEEPALIVE, InterlockedIncrement(&m_requestId), 4);
      if (sendMessage(msg))
      {
         NXCPMessage *response = waitForMessage(CMD_KEEPALIVE, msg.getId());
         if (response == nullptr)
         {
            debugPrintf(3, _T("Connection test failed"));
            disconnect();
         }
         else
         {
            delete response;
         }
      }
      else
      {
         debugPrintf(3, _T("Connection test failed"));
         disconnect();
      }
   }
}

/**
 * Create certificate request
 */
X509_REQ *OutboundTunnel::createCertificateRequest(const char *country, const char *org, const char *cn, EVP_PKEY **pkey)
{
   RSA_KEY key = RSAGenerateKey(NETXMS_RSA_KEYLEN);
   if (key == nullptr)
   {
      debugPrintf(4, _T("call to RSAGenerateKey() failed"));
      return nullptr;
   }

   X509_REQ *req = X509_REQ_new();
   if (req != nullptr)
   {
      X509_REQ_set_version(req, 0);
      X509_NAME *subject = X509_NAME_new();
      if (subject != nullptr)
      {
         if (country != nullptr)
            X509_NAME_add_entry_by_txt(subject, "C", MBSTRING_UTF8, (const BYTE *)country, -1, -1, 0);
         X509_NAME_add_entry_by_txt(subject, "O", MBSTRING_UTF8, (const BYTE *)((org != NULL) ? org : "netxms.org"), -1, -1, 0);
         X509_NAME_add_entry_by_txt(subject, "CN", MBSTRING_UTF8, (const BYTE *)cn, -1, -1, 0);
         X509_REQ_set_subject_name(req, subject);
         X509_NAME_free(subject);

         EVP_PKEY *ekey = EVP_PKEY_from_RSA_KEY(key);
         if (ekey != nullptr)
         {
            key = nullptr; // will be freed by EVP_PKEY_free
            X509_REQ_set_pubkey(req, ekey);
            if (X509_REQ_sign(req, ekey, EVP_sha256()) > 0)
            {
               *pkey = ekey;
            }
            else
            {
               debugPrintf(4, _T("call to X509_REQ_sign() failed"));
               X509_REQ_free(req);
               req = nullptr;
               EVP_PKEY_free(ekey);
            }
         }
         else
         {
            debugPrintf(4, _T("call to EVP_PKEY_from_RSA_KEY() failed"));
            X509_REQ_free(req);
            req = nullptr;
         }
      }
      else
      {
         debugPrintf(4, _T("call to X509_NAME_new() failed"));
         X509_REQ_free(req);
         req = nullptr;
      }
   }
   else
   {
      debugPrintf(4, _T("call to X509_REQ_new() failed"));
   }

   RSAFree(key);
   return req;
}

/**
 * Creates certificate and key copy if files exist. Files are copied as NAME.DATE
 */
static void BackupFileIfExist(const TCHAR *name)
{
   if (_taccess(name, 0) != 0)
     return;

   TCHAR formatedTime[256];
   time_t t = time(nullptr);
#if HAVE_LOCALTIME_R
   struct tm tmbuffer;
   struct tm *ltm = localtime_r(&t, &tmbuffer);
#else
   struct tm *ltm = localtime(&t);
#endif
   _tcsftime(formatedTime, 256, _T("%Y.%m.%d.%H.%M.%S"), ltm);

   TCHAR newName[MAX_PATH];
   _sntprintf(newName, MAX_PATH, _T("%s.%s"), name, formatedTime);

   _trename(name, newName);
}

/**
 * Save certificate
 */
bool OutboundTunnel::saveCertificate(X509 *cert, EVP_PKEY *key)
{
   BYTE addressHash[SHA1_DIGEST_SIZE];
#ifdef UNICODE
   char *un = MBStringFromWideString(m_hostname);
   CalculateSHA1Hash((BYTE *)un, strlen(un), addressHash);
   MemFree(un);
#else
   CalculateSHA1Hash((BYTE *)m_hostname, strlen(m_hostname), addressHash);
#endif

   TCHAR prefix[48];
   BinToStr(addressHash, SHA1_DIGEST_SIZE, prefix);

   TCHAR name[MAX_PATH];
   _sntprintf(name, MAX_PATH, _T("%s%s.crt"), g_certificateDirectory, prefix);
   BackupFileIfExist(name);
   FILE *f = _tfopen(name, _T("w"));
   if (f == nullptr)
   {
      debugPrintf(4, _T("Cannot open file \"%s\" (%s)"), name, _tcserror(errno));
      return false;
   }
   int rc = PEM_write_X509(f, cert);
   fclose(f);
   if (rc != 1)
   {
      debugPrintf(4, _T("PEM_write_X509(\"%s\") failed"), name);
      return false;
   }

   _sntprintf(name, MAX_PATH, _T("%s%s.key"), g_certificateDirectory, prefix);
   BackupFileIfExist(name);
   f = _tfopen(name, _T("w"));
   if (f == nullptr)
   {
      debugPrintf(4, _T("Cannot open file \"%s\" (%s)"), name, _tcserror(errno));
      return false;
   }
   rc = PEM_write_PrivateKey(f, key, EVP_des_ede3_cbc(), nullptr, 0, 0, (void *)"nxagentd");
   fclose(f);
   if (rc != 1)
   {
      debugPrintf(4, _T("PEM_write_PrivateKey(\"%s\") failed"), name);
      return false;
   }

   debugPrintf(4, _T("Certificate and private key saved"));
   return true;
}

/**
 * Process tunnel bind request
 */
void OutboundTunnel::processBindRequest(NXCPMessage *request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request->getId(), 4);

   uuid guid = request->getFieldAsGUID(VID_GUID);
   char *cn = guid.toString().getUTF8String();

   char *country = request->getFieldAsUtf8String(VID_COUNTRY);
   char *org = request->getFieldAsUtf8String(VID_ORGANIZATION);

   EVP_PKEY *key = nullptr;
   X509_REQ *req = createCertificateRequest(country, org, cn, &key);

   MemFree(country);
   MemFree(org);
   MemFree(cn);

   if (req != nullptr)
   {
      BYTE *buffer = nullptr;
      int len = i2d_X509_REQ(req, &buffer);
      if (len > 0)
      {
         NXCPMessage certRequest(CMD_REQUEST_CERTIFICATE, request->getId(), 4);
         certRequest.setField(VID_CERTIFICATE, buffer, len);
         sendMessage(certRequest);
         OPENSSL_free(buffer);

         NXCPMessage *certResponse = waitForMessage(CMD_NEW_CERTIFICATE, request->getId());
         if (certResponse != nullptr)
         {
            uint32_t rcc = certResponse->getFieldAsUInt32(VID_RCC);
            if (rcc == ERR_SUCCESS)
            {
               size_t certLen;
               const BYTE *certData = certResponse->getBinaryFieldPtr(VID_CERTIFICATE, &certLen);
               if (certData != nullptr)
               {
                  X509 *cert = d2i_X509(nullptr, &certData, (long)certLen);
                  if (cert != nullptr)
                  {
                     if (saveCertificate(cert, key))
                     {
                        response.setField(VID_RCC, ERR_SUCCESS);
                     }
                     else
                     {
                        response.setField(VID_RCC, ERR_IO_FAILURE);
                     }
                     X509_free(cert);
                  }
                  else
                  {
                     debugPrintf(4, _T("certificate data is invalid"));
                     response.setField(VID_RCC, ERR_ENCRYPTION_ERROR);
                  }
               }
               else
               {
                  debugPrintf(4, _T("certificate data missing in server response"));
                  response.setField(VID_RCC, ERR_INTERNAL_ERROR);
               }
            }
            else
            {
               debugPrintf(4, _T("certificate request failed (%d)"), rcc);
               response.setField(VID_RCC, rcc);
            }
            delete certResponse;
         }
         else
         {
            debugPrintf(4, _T("timeout waiting for certificate request completion"));
            response.setField(VID_RCC, ERR_REQUEST_TIMEOUT);
         }
      }
      else
      {
         debugPrintf(4, _T("call to i2d_X509_REQ() failed"));
         response.setField(VID_RCC, ERR_ENCRYPTION_ERROR);
      }
      X509_REQ_free(req);
      EVP_PKEY_free(key);
   }
   else
   {
      response.setField(VID_RCC, ERR_ENCRYPTION_ERROR);
   }

   sendMessage(response);
   delete request;
}

/**
 * Create new session
 */
void Tunnel::createSession(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId(), 4);

   // Assume that peer always have minimal access, so don't check return value
   bool masterServer = false, controlServer = false, upgradeServer = false;
   IsValidServerAddress(m_address, &masterServer, &controlServer, &upgradeServer, m_forceResolve);
   m_forceResolve = false;

   shared_ptr<TunnelCommChannel> channel = createChannel();
   if (channel != nullptr)
   {
      shared_ptr<CommSession> session = MakeSharedCommSession<CommSession>(channel, m_address, masterServer, controlServer, upgradeServer);
      m_channelLock.lock();
      channel->setSession(session);
      m_channelLock.unlock();
      if (RegisterSession(session))
      {
         response.setField(VID_RCC, ERR_SUCCESS);
         response.setField(VID_CHANNEL_ID, channel->getId());
         debugPrintf(9, _T("New session registered"));
         session->run();
      }
      else
      {
         response.setField(VID_RCC, ERR_OUT_OF_RESOURCES);
      }
   }
   else
   {
      response.setField(VID_RCC, ERR_OUT_OF_RESOURCES);
   }

   sendMessage(response);
}

/**
 * Create channel
 */
shared_ptr<TunnelCommChannel> Tunnel::createChannel()
{
   shared_ptr<TunnelCommChannel> channel;
   m_channelLock.lock();
   if (m_channels.size() < (int)g_maxCommSessions)
   {
      channel = make_shared<TunnelCommChannel>(self());
      m_channels.set(channel->getId(), channel);
      debugPrintf(5, _T("New channel created (ID=%d)"), channel->getId());
   }
   m_channelLock.unlock();
   return channel;
}

/**
 * Check if peer has authenticated at least one session in this tunnel (current or already closed)
 */
bool Tunnel::isPeerAuthenticated()
{
   if (m_peerAuthenticated)
      return true;   // Flag is never reset once set

   LockGuard lockGuard(m_channelLock);
   auto it = m_channels.begin();
   while(it.hasNext())
   {
      if (it.next()->isSessionAuthenticated())
      {
         m_peerAuthenticated = true;
         break;
      }
   }
   return m_peerAuthenticated;
}

/**
 * Process server's channel close request
 */
void Tunnel::processChannelCloseRequest(const NXCPMessage& request)
{
   uint32_t id = request.getFieldAsUInt32(VID_CHANNEL_ID);
   debugPrintf(5, _T("Close request for channel %d"), id);
   m_channelLock.lock();
   shared_ptr<TunnelCommChannel> channel = m_channels.getShared(id);
   m_channelLock.unlock();
   if (channel != nullptr)
   {
      channel->close();
   }
}

/**
 * Close channel
 */
void Tunnel::closeChannel(TunnelCommChannel *channel)
{
   uint32_t id = 0;
   m_channelLock.lock();
   if (m_channels.contains(channel->getId()))
   {
      id = channel->getId();
      debugPrintf(5, _T("Channel %d closed"), id);
      if (channel->isSessionAuthenticated())
         m_peerAuthenticated = true;
      m_channels.remove(id);
   }
   m_channelLock.unlock();

   if (id != 0)
   {
      NXCPMessage msg(CMD_CLOSE_CHANNEL, 0, 4);
      msg.setField(VID_CHANNEL_ID, id);
      sendMessage(msg);
   }
}

/**
 * Send channel data
 */
ssize_t Tunnel::sendChannelData(uint32_t id, const void *data, size_t len)
{
   NXCP_MESSAGE *msg = CreateRawNXCPMessage(CMD_CHANNEL_DATA, id, 0, data, len, NULL, false);
   int rc = sslWrite(msg, ntohl(msg->size));
   if (rc == ntohl(msg->size))
      rc = (int)len;  // adjust number of bytes to exclude tunnel overhead
   MemFree(msg);
   return rc;
}

/**
 * Create outbound tunnel object
 */
shared_ptr<OutboundTunnel> OutboundTunnel::create(const TCHAR *hostname, uint16_t port, const TCHAR *certificate, const TCHAR *pkeyPassword, const BYTE *fingerprint)
{
   auto tunnel = shared_ptr<OutboundTunnel>(new OutboundTunnel(hostname, port, certificate, pkeyPassword, fingerprint));
   tunnel->m_self = tunnel;
   return tunnel;
}

/**
 * Create tunnel object from configuration record
 * Record format is address[:port][,certificate[%password]]
 */
shared_ptr<OutboundTunnel> OutboundTunnel::createFromConfig(const TCHAR *config)
{
   StringBuffer sb(config);

   // Get certificate option
   TCHAR *certificate = nullptr, *password = nullptr;
   TCHAR *p = _tcschr(sb.getBuffer(), _T(','));
   if (p != nullptr)
   {
      *p = 0;
      certificate = p + 1;
      p = _tcschr(certificate, _T('%'));
      if (p != nullptr)
      {
         *p = 0;
         password = p + 1;
         Trim(password);
      }
      Trim(certificate);
   }

   // Get port option
   int port = AGENT_TUNNEL_PORT;
   p = _tcschr(sb.getBuffer(), _T(':'));
   if (p != nullptr)
   {
      *p = 0;
      p++;

      TCHAR *eptr;
      port = _tcstol(p, &eptr, 10);
      if ((port < 1) || (port > 65535))
         return nullptr;
   }
   return create(sb.cstr(), port, certificate, password);
}

/**
 * Create tunnel object from ConfigEntry
 */
shared_ptr<OutboundTunnel> OutboundTunnel::createFromConfig(const ConfigEntry& ce)
{
   const TCHAR *hostname = ce.getSubEntryValue(_T("Hostname"), 0, nullptr);
   if (hostname == nullptr)
      hostname = ce.getName();

   uint16_t port = ce.getSubEntryValueAsUInt(_T("Port"), 0, AGENT_TUNNEL_PORT);

   TCHAR certificate[MAX_PATH];
   const TCHAR *certificateId = ce.getSubEntryValue(_T("CertificateId"), 0, nullptr);
   if (certificateId != nullptr)
   {
      certificate[0] = '@';
      _tcslcpy(&certificate[1], certificateId, MAX_PATH - 1);
   }
   else
   {
      const TCHAR *certificateFile = ce.getSubEntryValue(_T("CertificateFile"), 0, nullptr);
      if (certificateFile != nullptr)
      {
         _tcslcpy(certificate, certificateFile, MAX_PATH);
      }
      else
      {
         certificate[0] = 0;
      }
   }
   const TCHAR *password = nullptr;
   if (certificate[0] != 0)
      password = ce.getSubEntryValue(_T("Password"), 0, nullptr);

   StringBuffer fingerprintString = ce.getSubEntryValue(_T("ServerCertificateFingerprint"), 0, nullptr);
   if (fingerprintString.isEmpty())
      return create(hostname, port, (certificate[0] != 0) ? certificate : nullptr, password);

   fingerprintString.replace(_T(":"), _T(""));
   BYTE fingerprint[SHA256_DIGEST_SIZE];
   StrToBin(fingerprintString, fingerprint, SHA256_DIGEST_SIZE);
   return create(hostname, port, (certificate[0] != 0) ? certificate : nullptr, password, fingerprint);
}

/**
 * Inbound tunnel constructor
 */
InboundTunnel::InboundTunnel(SOCKET socket, SSL *ssl, const InetAddress& peer) : Tunnel(peer)
{
   m_socket = socket;
   m_ssl = ssl;
   peer.toString(m_displayName);
   m_startTime = 0;
}

/**
 * Create inbound tunnel object
 */
shared_ptr<InboundTunnel> InboundTunnel::create(SOCKET socket, SSL *ssl, const InetAddress& peer)
{
   LockGuard lockGuard(s_inboundTunnelLock);
   if (s_inboundTunnels.size() >= static_cast<int>(g_maxCommSessions))
   {
      // Make room by closing the oldest tunnel without authenticated sessions, so that peers
      // that open tunnels without authenticating cannot block tunnels from real servers
      int i;
      for(i = 0; i < s_inboundTunnels.size(); i++)
         if (!s_inboundTunnels.get(i)->isPeerAuthenticated())
            break;
      if (i == s_inboundTunnels.size())
         return shared_ptr<InboundTunnel>();

      InboundTunnel *oldest = s_inboundTunnels.get(i);
      oldest->debugPrintf(4, _T("Tunnel closed to make room for new tunnel (peer did not authenticate)"));
      oldest->disconnect();
      s_inboundTunnels.remove(i);
   }

   auto tunnel = shared_ptr<InboundTunnel>(new InboundTunnel(socket, ssl, peer));
   tunnel->m_self = tunnel;
   s_inboundTunnels.add(tunnel);
   return tunnel;
}

/**
 * Disconnect inbound tunnel. Remaining cleanup is done by receiver thread on exit.
 */
void InboundTunnel::disconnect()
{
   m_stateLock.lock();
   if (m_socket != INVALID_SOCKET)
      shutdown(m_socket, SHUT_RDWR);
   m_connected = false;
   m_stateLock.unlock();
}

/**
 * Process tunnel messages specific to inbound tunnels
 */
bool InboundTunnel::processCustomMessage(NXCPMessage *msg)
{
   if (msg->getCode() != CMD_KEEPALIVE)
      return false;
   NXCPMessage response(CMD_KEEPALIVE, msg->getId(), 4);
   sendMessage(response);
   delete msg;
   return true;
}

/**
 * Check if inbound connection is idle for too long
 */
bool InboundTunnel::isIdleTimeoutReached()
{
   return GetMonotonicClockTime() - m_lastMessageTime > static_cast<int64_t>(g_dwIdleTimeout) * 1000;
}

/**
 * Check if peer failed to authenticate any session within allowed time (only when authentication is required)
 */
bool InboundTunnel::isAuthenticationTimeoutReached()
{
   return (g_dwFlags & AF_REQUIRE_AUTH) && (GetMonotonicClockTime() - m_startTime > PEER_AUTHENTICATION_TIMEOUT) && !isPeerAuthenticated();
}

/**
 * Receiver thread wrapper for inbound tunnel
 */
void InboundTunnel::recvThreadWrapper()
{
   recvThread();
   m_connected = false;
   closeAllChannels();
   UnregisterInboundTunnel(this);
}

/**
 * Setup inbound tunnel after TLS session establishment
 */
bool InboundTunnel::setup()
{
   m_queue = new MsgWaitQueue();
   m_connected = true;
   m_startTime = GetMonotonicClockTime();
   m_lastMessageTime = m_startTime;
   ThreadCreate(static_pointer_cast<InboundTunnel>(self()), &InboundTunnel::recvThreadWrapper);

   NXCPMessage msg(CMD_SETUP_AGENT_TUNNEL, InterlockedIncrement(&m_requestId), 4);  // Use version 4 during setup
   prepareSetupMessage(&msg, false);
   if (!sendMessage(msg))
   {
      debugPrintf(4, _T("Cannot send tunnel setup request"));
      disconnect();
      return false;
   }

   // Wait in short intervals to release the thread soon if the tunnel is closed in the meantime
   NXCPMessage *response = nullptr;
   int64_t deadline = m_startTime + REQUEST_TIMEOUT;
   while((response == nullptr) && m_connected && (GetMonotonicClockTime() < deadline))
      response = m_queue->waitForMessage(CMD_REQUEST_COMPLETED, msg.getId(), 500);
   if (response == nullptr)
   {
      debugPrintf(4, _T("Cannot configure tunnel (%s)"), m_connected ? _T("request timeout") : _T("tunnel closed"));
      disconnect();
      return false;
   }

   uint32_t rcc = response->getFieldAsUInt32(VID_RCC);
   delete response;
   if (rcc != ERR_SUCCESS)
   {
      debugPrintf(4, _T("Cannot configure tunnel (error %d)"), rcc);
      disconnect();
      return false;
   }

   nxlog_report_event(60, NXLOG_INFO, 1, _T("Tunnel with %s established"), m_displayName);
   return true;
}

/**
 * Generate self-signed certificate for agent's TLS listener
 */
static bool GenerateListenerCertificate(X509 **pcert, EVP_PKEY **pkey)
{
   RSA_KEY rsaKey = RSAGenerateKey(NETXMS_RSA_KEYLEN);
   if (rsaKey == nullptr)
   {
      nxlog_debug_tag(DEBUG_TAG, 4, _T("GenerateListenerCertificate: call to RSAGenerateKey() failed"));
      return false;
   }

   EVP_PKEY *key = EVP_PKEY_from_RSA_KEY(rsaKey);
   if (key == nullptr)
   {
      nxlog_debug_tag(DEBUG_TAG, 4, _T("GenerateListenerCertificate: call to EVP_PKEY_from_RSA_KEY() failed"));
      RSAFree(rsaKey);
      return false;
   }

   X509 *cert = X509_new();
   if (cert == nullptr)
   {
      nxlog_debug_tag(DEBUG_TAG, 4, _T("GenerateListenerCertificate: call to X509_new() failed"));
      EVP_PKEY_free(key);
      return false;
   }

   bool success = false;
   X509_set_version(cert, 2);

   BYTE serialBytes[8];
   GenerateRandomBytes(serialBytes, sizeof(serialBytes));
   serialBytes[0] &= 0x7F;   // Serial number must be positive
   BIGNUM *serial = BN_bin2bn(serialBytes, sizeof(serialBytes), nullptr);
   if (serial != nullptr)
   {
      BN_to_ASN1_INTEGER(serial, X509_get_serialNumber(cert));
      BN_free(serial);

      X509_gmtime_adj(X509_getm_notBefore(cert), -86400);  // one day back to compensate possible clock skew
      X509_gmtime_adj(X509_getm_notAfter(cert), 3650 * 86400);

      char cn[64];
      g_agentId.toStringA(cn);
      X509_NAME *subject = X509_NAME_new();
      bool attributesSet = (subject != nullptr) &&
          (X509_NAME_add_entry_by_txt(subject, "O", MBSTRING_UTF8, (const BYTE *)"netxms.org", -1, -1, 0) != 0) &&
          (X509_NAME_add_entry_by_txt(subject, "CN", MBSTRING_UTF8, (const BYTE *)cn, -1, -1, 0) != 0) &&
          (X509_set_subject_name(cert, subject) != 0) &&
          (X509_set_issuer_name(cert, subject) != 0) &&
          (X509_set_pubkey(cert, key) != 0);
      X509_NAME_free(subject);
      if (attributesSet)
      {
         if (X509_sign(cert, key, EVP_sha256()) > 0)
         {
            *pcert = cert;
            *pkey = key;
            success = true;
         }
         else
         {
            nxlog_debug_tag(DEBUG_TAG, 4, _T("GenerateListenerCertificate: call to X509_sign() failed"));
         }
      }
      else
      {
         nxlog_debug_tag(DEBUG_TAG, 4, _T("GenerateListenerCertificate: cannot set certificate attributes"));
      }
   }

   if (!success)
   {
      X509_free(cert);
      EVP_PKEY_free(key);
   }
   return success;
}

/**
 * Save listener certificate and key. Failure to save is not fatal but will cause certificate
 * fingerprint change on agent restart.
 */
static void SaveListenerCertificate(X509 *cert, EVP_PKEY *key)
{
   TCHAR name[MAX_PATH];
   _sntprintf(name, MAX_PATH, _T("%slistener.crt"), g_certificateDirectory);
   FILE *f = _tfopen(name, _T("w"));
   if (f != nullptr)
   {
      int rc = PEM_write_X509(f, cert);
      fclose(f);
      if (rc == 1)
      {
         _sntprintf(name, MAX_PATH, _T("%slistener.key"), g_certificateDirectory);
         f = _tfopen(name, _T("w"));
         if (f != nullptr)
         {
            rc = PEM_write_PrivateKey(f, key, EVP_aes_256_cbc(), nullptr, 0, 0, (void *)"nxagentd");
            fclose(f);
            if (rc == 1)
            {
               nxlog_debug_tag(DEBUG_TAG, 4, _T("TLS listener certificate and private key saved"));
               return;
            }
         }
      }
   }
   nxlog_write_tag(NXLOG_WARNING, DEBUG_TAG, _T("Cannot save TLS listener certificate to file \"%s\" (certificate fingerprint will change on agent restart)"), name);
}

/**
 * Load listener certificate and key from files
 */
static bool LoadListenerCertificate(X509 **pcert, EVP_PKEY **pkey)
{
   TCHAR name[MAX_PATH];
   _sntprintf(name, MAX_PATH, _T("%slistener.crt"), g_certificateDirectory);
   FILE *f = _tfopen(name, _T("r"));
   if (f == nullptr)
      return false;
   X509 *cert = PEM_read_X509(f, nullptr, nullptr, nullptr);
   fclose(f);
   if (cert == nullptr)
   {
      nxlog_debug_tag(DEBUG_TAG, 4, _T("Cannot load TLS listener certificate from file \"%s\""), name);
      return false;
   }

   _sntprintf(name, MAX_PATH, _T("%slistener.key"), g_certificateDirectory);
   f = _tfopen(name, _T("r"));
   if (f == nullptr)
   {
      X509_free(cert);
      return false;
   }
   EVP_PKEY *key = PEM_read_PrivateKey(f, nullptr, nullptr, (void *)"nxagentd");
   fclose(f);
   if (key == nullptr)
   {
      nxlog_debug_tag(DEBUG_TAG, 4, _T("Cannot load TLS listener private key from file \"%s\""), name);
      X509_free(cert);
      return false;
   }

   *pcert = cert;
   *pkey = key;
   return true;
}

/**
 * Verification callback for accepting any certificate provided by connecting server
 * (verification against trusted roots is done after handshake completion)
 */
static int AcceptAllCertificatesCallback(int preverify, X509_STORE_CTX *ctx)
{
   return 1;
}

/**
 * TLS context for inbound tunnels (created on first use)
 */
static SSL_CTX *s_listenerContext = nullptr;
static Mutex s_listenerContextLock;

/**
 * Get TLS context for inbound tunnels
 */
static SSL_CTX *GetListenerSslContext()
{
   LockGuard lockGuard(s_listenerContextLock);
   if (s_listenerContext != nullptr)
      return s_listenerContext;

   X509 *cert = nullptr;
   EVP_PKEY *key = nullptr;
   if (!LoadListenerCertificate(&cert, &key))
   {
      nxlog_debug_tag(DEBUG_TAG, 4, _T("Generating new TLS listener certificate"));
      if (!GenerateListenerCertificate(&cert, &key))
         return nullptr;
      SaveListenerCertificate(cert, key);
   }

   const SSL_METHOD *method = TLS_method();
   SSL_CTX *context = (method != nullptr) ? SSL_CTX_new(method) : nullptr;
   if (context != nullptr)
   {
      if (g_dwFlags & AF_ENABLE_SSL_TRACE)
      {
         SSL_CTX_set_info_callback(context, SSLInfoCallback);
      }
#ifdef SSL_OP_NO_COMPRESSION
      SSL_CTX_set_options(context, SSL_OP_NO_SSLv2 | SSL_OP_NO_SSLv3 | SSL_OP_NO_COMPRESSION);
#else
      SSL_CTX_set_options(context, SSL_OP_NO_SSLv2 | SSL_OP_NO_SSLv3);
#endif
      if ((SSL_CTX_use_certificate(context, cert) == 1) && (SSL_CTX_use_PrivateKey(context, key) == 1))
      {
         if (g_dwFlags & AF_CHECK_SERVER_CERTIFICATE)
            SSL_CTX_set_verify(context, SSL_VERIFY_PEER | SSL_VERIFY_FAIL_IF_NO_PEER_CERT, AcceptAllCertificatesCallback);
         s_listenerContext = context;
      }
      else
      {
         nxlog_debug_tag(DEBUG_TAG, 4, _T("Cannot setup certificate on TLS listener context"));
         SSL_CTX_free(context);
      }
   }
   else
   {
      nxlog_debug_tag(DEBUG_TAG, 4, _T("Cannot create TLS listener context"));
   }

   X509_free(cert);
   EVP_PKEY_free(key);
   return s_listenerContext;
}

/**
 * Setup inbound tunnel on incoming TLS connection (called from listener's connection processor). Returns tunnel
 * object, which then owns the socket, or nullptr if tunnel was not created; in that case the socket is left open
 * and the caller must close it.
 */
shared_ptr<InboundTunnel> SetupInboundTunnel(SOCKET s, const InetAddress& peer)
{
   TCHAR peerName[64];
   peer.toString(peerName);

   SSL_CTX *context = GetListenerSslContext();
   if (context == nullptr)
   {
      nxlog_debug_tag(DEBUG_TAG, 4, _T("Cannot accept inbound tunnel from %s (TLS context not available)"), peerName);
      return shared_ptr<InboundTunnel>();
   }

   SSL *ssl = SSL_new(context);
   if (ssl == nullptr)
   {
      nxlog_debug_tag(DEBUG_TAG, 4, _T("Cannot accept inbound tunnel from %s (cannot create SSL object)"), peerName);
      return shared_ptr<InboundTunnel>();
   }

   SSL_set_accept_state(ssl);
   SSL_set_fd(ssl, (int)s);

   TCHAR logContext[128];
   _sntprintf(logContext, 128, _T("SetupInboundTunnel(%s)"), peerName);
   bool success = (PerformTLSHandshake(ssl, s, REQUEST_TIMEOUT, DEBUG_TAG, 4, logContext) == TLSHandshakeResult::SUCCESS);

   if (success && (g_dwFlags & AF_CHECK_SERVER_CERTIFICATE))
   {
      success = false;
      X509 *cert = SSL_get_peer_certificate(ssl);
      if (cert != nullptr)
      {
         String subject = GetCertificateSubjectString(cert);
         String issuer = GetCertificateIssuerString(cert);
         bool valid = VerifyServerCertificate(cert);
         nxlog_debug_tag(DEBUG_TAG, 3, _T("Certificate \"%s\" for issuer %s - verification %s"), subject.cstr(), issuer.cstr(), valid ? _T("successful") : _T("failed"));
         X509_free(cert);
         success = valid;
      }
      else
      {
         nxlog_debug_tag(DEBUG_TAG, 4, _T("Server at %s did not provide certificate"), peerName);
      }
   }

   if (!success)
   {
      SSL_free(ssl);
      return shared_ptr<InboundTunnel>();
   }

   nxlog_debug_tag(DEBUG_TAG, 6, _T("TLS handshake with %s completed"), peerName);

   shared_ptr<InboundTunnel> tunnel = InboundTunnel::create(s, ssl, peer);
   if (tunnel == nullptr)
   {
      nxlog_write_tag(NXLOG_WARNING, DEBUG_TAG, _T("Too many inbound tunnels open - unable to accept new tunnel from %s"), peerName);
      SSL_free(ssl);
      return tunnel;
   }

   if (tunnel->setup())
      nxlog_debug_tag(DEBUG_TAG, 3, _T("Inbound tunnel from %s is active"), peerName);
   return tunnel;
}

/**
 * Channel constructor
 */
TunnelCommChannel::TunnelCommChannel(const shared_ptr<Tunnel>& tunnel) : AbstractCommChannel(), m_tunnel(tunnel), m_buffer(32768, 32768)
{
   m_id = InterlockedIncrement(&s_nextChannelId);
   m_active = true;
   m_closed = 0;
#ifdef _WIN32
   InitializeCriticalSectionAndSpinCount(&m_bufferLock, 4000);
   InitializeConditionVariable(&m_dataCondition);
#else
   pthread_mutex_init(&m_bufferLock, nullptr);
   pthread_cond_init(&m_dataCondition, nullptr);
#endif
}

/**
 * Channel destructor
 */
TunnelCommChannel::~TunnelCommChannel()
{
#ifdef _WIN32
   DeleteCriticalSection(&m_bufferLock);
#else
   pthread_mutex_destroy(&m_bufferLock);
   pthread_cond_destroy(&m_dataCondition);
#endif
}

/**
 * Send data
 */
ssize_t TunnelCommChannel::send(const void *data, size_t size, Mutex *mutex)
{
   return m_active ? m_tunnel->sendChannelData(m_id, data, size) : -1;
}

/**
 * Receive data
 */
ssize_t TunnelCommChannel::recv(void *buffer, size_t size, uint32_t timeout)
{
#ifdef _WIN32
   EnterCriticalSection(&m_bufferLock);
   if (!m_active && m_buffer.isEmpty())
   {
      LeaveCriticalSection(&m_bufferLock);
      return 0;   // closed
   }
   while (m_buffer.isEmpty())
   {
      if (!SleepConditionVariableCS(&m_dataCondition, &m_bufferLock, timeout))
      {
         LeaveCriticalSection(&m_bufferLock);
         return -2;
      }

      if (!m_active)
      {
         LeaveCriticalSection(&m_bufferLock);
         return 0;   // closed while waiting
      }
   }
#else
   pthread_mutex_lock(&m_bufferLock);
   if (m_buffer.isEmpty())
   {
      if (!m_active)
      {
         pthread_mutex_unlock(&m_bufferLock);
         return 0;   // closed
      }
#if HAVE_PTHREAD_COND_RELTIMEDWAIT_NP
      struct timespec ts;
      ts.tv_sec = timeout / 1000;
      ts.tv_nsec = (timeout % 1000) * 1000000;
      int rc = pthread_cond_reltimedwait_np(&m_dataCondition, &m_bufferLock, &ts);
#else
      struct timeval now;
      struct timespec ts;
      gettimeofday(&now, NULL);
      ts.tv_sec = now.tv_sec + (timeout / 1000);
      now.tv_usec += (timeout % 1000) * 1000;
      ts.tv_sec += now.tv_usec / 1000000;
      ts.tv_nsec = (now.tv_usec % 1000000) * 1000;
      int rc = pthread_cond_timedwait(&m_dataCondition, &m_bufferLock, &ts);
#endif
      if (rc != 0)
      {
         pthread_mutex_unlock(&m_bufferLock);
         return -2;  // timeout
      }

      if (!m_active) // closed while waiting
      {
         pthread_mutex_unlock(&m_bufferLock);
         return 0;
      }
   }
#endif

   ssize_t bytes = m_buffer.read((BYTE *)buffer, size);
#ifdef _WIN32
   LeaveCriticalSection(&m_bufferLock);
#else
   pthread_mutex_unlock(&m_bufferLock);
#endif
   return bytes;
}

/**
 * Poll for data
 */
int TunnelCommChannel::poll(uint32_t timeout, bool write)
{
   if (write)
      return 1;

   if (!m_active)
      return -1;

#ifdef _WIN32
   int rc = 1;
   EnterCriticalSection(&m_bufferLock);
   while (m_buffer.isEmpty())
   {
      if (!SleepConditionVariableCS(&m_dataCondition, &m_bufferLock, timeout))
      {
         rc = 0;  // Timeout
         break;
      }

      if (!m_active)
      {
         rc = -1;
         break;
      }
   }
   LeaveCriticalSection(&m_bufferLock);
   return rc;
#else
   int rc = 0;
   pthread_mutex_lock(&m_bufferLock);
   if (m_buffer.isEmpty())
   {
#if HAVE_PTHREAD_COND_RELTIMEDWAIT_NP
      struct timespec ts;
      ts.tv_sec = timeout / 1000;
      ts.tv_nsec = (timeout % 1000) * 1000000;
      rc = pthread_cond_reltimedwait_np(&m_dataCondition, &m_bufferLock, &ts);
#else
      struct timeval now;
      struct timespec ts;
      gettimeofday(&now, NULL);
      ts.tv_sec = now.tv_sec + (timeout / 1000);
      now.tv_usec += (timeout % 1000) * 1000;
      ts.tv_sec += now.tv_usec / 1000000;
      ts.tv_nsec = (now.tv_usec % 1000000) * 1000;
      rc = pthread_cond_timedwait(&m_dataCondition, &m_bufferLock, &ts);
#endif
   }
   pthread_mutex_unlock(&m_bufferLock);
   return (rc == 0) ? 1 : 0;
#endif
}

/**
 * Background poll (dummy implementation)
 */
void TunnelCommChannel::backgroundPoll(uint32_t timeout, void (*callback)(BackgroundSocketPollResult, AbstractCommChannel*, void*), void *context)
{
}

/**
 * Shutdown channel
 */
int TunnelCommChannel::shutdown()
{
   m_active = false;
#ifdef _WIN32
   EnterCriticalSection(&m_bufferLock);
   WakeAllConditionVariable(&m_dataCondition);
   LeaveCriticalSection(&m_bufferLock);
#else
   pthread_mutex_lock(&m_bufferLock);
   pthread_cond_broadcast(&m_dataCondition);
   pthread_mutex_unlock(&m_bufferLock);
#endif
   return 0;
}

/**
 * Close channel
 */
void TunnelCommChannel::close()
{
   if (InterlockedIncrement(&m_closed) > 1)
      return;  // already closed or close in progress
   shutdown();
   m_tunnel->closeChannel(this);
}

/**
 * Put data into buffer
 */
void TunnelCommChannel::putData(const BYTE *data, size_t size)
{
#ifdef _WIN32
   EnterCriticalSection(&m_bufferLock);
#else
   pthread_mutex_lock(&m_bufferLock);
#endif
   m_buffer.write(data, size);
#ifdef _WIN32
   WakeAllConditionVariable(&m_dataCondition);
   LeaveCriticalSection(&m_bufferLock);
#else
   pthread_cond_broadcast(&m_dataCondition);
   pthread_mutex_unlock(&m_bufferLock);
#endif
}

/**
 * Configured tunnels
 */
static SharedObjectArray<OutboundTunnel> s_tunnels(0, 8);


/**
 * Parser server connection (tunnel) list
 */
void ParseTunnelList(const StringSet& tunnels)
{
   auto it = tunnels.begin();
   while(it.hasNext())
   {
      const TCHAR *config = it.next();
      shared_ptr<OutboundTunnel> t = OutboundTunnel::createFromConfig(config);
      if (t != nullptr)
      {
         s_tunnels.add(t);
         nxlog_debug_tag(DEBUG_TAG, 1, _T("Added server tunnel %s"), t->getHostname());
      }
      else
      {
         nxlog_write(NXLOG_ERROR, _T("Invalid server connection configuration record \"%s\""), config);
      }
   }
}

/**
 * Parser server connection (tunnel) list from separate configuration sections
 */
void ParseTunnelList(const ObjectArray<ConfigEntry>& config)
{
   for (ConfigEntry *ce : config)
   {
      shared_ptr<OutboundTunnel> t = OutboundTunnel::createFromConfig(*ce);
      if (t != nullptr)
      {
         s_tunnels.add(t);
         nxlog_debug_tag(DEBUG_TAG, 1, _T("Added server tunnel %s"), t->getHostname());
      }
      else
      {
         nxlog_write(NXLOG_ERROR, _T("Invalid server connection configuration record \"%s\""), ce->getName());
      }
   }
}

/**
 * Close all inbound tunnels
 */
void CloseInboundTunnels()
{
   s_inboundTunnelLock.lock();
   SharedObjectArray<InboundTunnel> tunnels(s_inboundTunnels.size(), 16);
   for(int i = 0; i < s_inboundTunnels.size(); i++)
      tunnels.add(s_inboundTunnels.getShared(i));
   s_inboundTunnelLock.unlock();

   for(int i = 0; i < tunnels.size(); i++)
      tunnels.get(i)->disconnect();
}

/**
 * Tunnel manager
 */
void TunnelManager()
{
   if (s_tunnels.size() == 0)
   {
      nxlog_debug_tag(DEBUG_TAG, 3, _T("No tunnels configured, tunnel manager will not start"));
      return;
   }

   g_tunnelKeepaliveInterval *= 1000;  // convert to milliseconds
   nxlog_debug_tag(DEBUG_TAG, 3, _T("Tunnel manager started"));
   do
   {
      for(int i = 0; i < s_tunnels.size(); i++)
      {
         OutboundTunnel *t = s_tunnels.get(i);
         t->checkConnection();
      }
   }
   while(!AgentSleepAndCheckForShutdown(g_tunnelKeepaliveInterval));

   // Shutdown all running tunnels
   for(int i = 0; i < s_tunnels.size(); i++)
      s_tunnels.get(i)->disconnect();

   nxlog_debug_tag(DEBUG_TAG, 3, _T("Tunnel manager stopped"));
}
