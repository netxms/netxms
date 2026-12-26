/*
** NetXMS - Network Management System
** Copyright (C) 2003-2026 Raden Solutions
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
** File: session.cpp
**
**/

#include "nxcore.h"
#include <atomic>
#include <sstream>
#include <netxms_mt.h>
#include <nxtools.h>
#include <nxstat.h>
#include <entity_mib.h>
#include <nxcore_websvc.h>
#include <nxcore_netconf.h>
#include <nxcore_logs.h>
#include <nxcore_syslog.h>
#include <nxbacnet.h>
#include <nxcore_ps.h>
#include <nxcore_discovery.h>
#include <nms_pkg.h>
#include <nxcore_2fa.h>
#include <nxcore_agent_tunnel.h>
#include <nxtask.h>
#include <netxms_maps.h>
#include <asset_management.h>
#include <nms_users.h>
#include <nms_incident.h>
#include <netxms-version.h>
#include <nxai.h>
#include <ai_messages.h>
#include <device-backup.h>
#include <cloud-connector.h>
#include <traffic-connector.h>

#ifndef _WIN32
#include <dirent.h>
#endif

/**
 * Constants
 */
#define TRAP_CREATE     1
#define TRAP_UPDATE     2
#define TRAP_DELETE     3

#define DEBUG_TAG _T("client.session")

/**
 * Maximum number of DCIs in a single DCI copy, last values or active thresholds request
 */
#define MAX_DCI_LIST_REQUEST_SIZE   65536

/**
 * Client login information
 */
struct LoginInfo
{
   TwoFactorAuthenticationToken *token;
   TCHAR loginName[MAX_USER_NAME];
   uint32_t graceLogins;
   bool changePassword;
   bool closeOtherSessions;
   bool keepOtherSessions;
   bool intruderLockout;

   // RADIUS Access-Challenge state
   bool radiusChallengeActive;
   RADIUSChallengeData radiusChallenge;

   LoginInfo()
   {
      token = nullptr;
      _tcscpy(loginName, _T("(null)"));
      graceLogins = 0;
      changePassword = false;
      closeOtherSessions = false;
      keepOtherSessions = false;
      intruderLockout = false;
      radiusChallengeActive = false;
   }
   ~LoginInfo()
   {
      delete token;
   }
};

/**
 * Externals
 */
extern ThreadPool *g_dataCollectorThreadPool;

int RadiusChallengeResponse(const wchar_t *login, const wchar_t *otp, const RADIUSChallengeData *challengeData);

void UnregisterClientSession(session_id_t id);
void ResetDiscoveryPoller();
NXCPMessage *ForwardMessageToReportingServer(NXCPMessage *request, ClientSession *session);
void RemovePendingFileTransferRequests(ClientSession *session);
uint32_t StreamFileToReportingServer(const TCHAR *localFilePath, const TCHAR *remoteFileName);
bool UpdateAddressListFromMessage(const NXCPMessage& msg);
void FillComponentsMessage(NXCPMessage *msg);
void GetClientConfigurationHints(NXCPMessage *msg, uint32_t userId);

bool RecalculateDCIValues(DataCollectionTarget *object, DCItem *dci, BackgroundTask *task);

bool GetSummaryTableScriptDependencies(uint32_t id, StringSet *dependencies);

void StartManualActiveDiscovery(ObjectArray<InetAddressListElement> *addressList);

void GetObjectPhysicalLinks(const NetObj *object, uint32_t userId, uint32_t patchPanelId, NXCPMessage *msg);
uint32_t AddPhysicalLink(const NXCPMessage& msg, uint32_t userId);
bool DeletePhysicalLink(uint32_t id, uint32_t userId);

unique_ptr<ObjectArray<EventReference>> GetAllEventReferences(uint32_t eventCode);

uint32_t ReadMaintenanceJournal(SharedObjectArray<NetObj>& sources, NXCPMessage* response, uint32_t maxEntries);
uint32_t AddMaintenanceJournalRecord(const NXCPMessage& request, uint32_t userId);
uint32_t UpdateMaintenanceJournalRecord(const NXCPMessage& request, uint32_t userId);

uint32_t CompileMibFiles(ClientSession *session, uint32_t requestId);

uint64_t StartFileUploadToAgent(const shared_ptr<Node>& node, const TCHAR *localFile, const TCHAR *remoteFile, uint32_t userId);

void FillAITaskListMessage(NXCPMessage *msg, uint32_t userId);

void ExportSyslogParserRulesJSON(const NXCPMessage& request, long countFieldId, long baseId, json_t *object);
void ExportWinlogParserRulesJSON(const NXCPMessage& request, long countFieldId, long baseId, json_t *object);
void ExportOtelLogParserRulesJSON(const NXCPMessage& request, long countFieldId, long baseId, json_t *object);

/**
 * Maximum client message size
 */
uint64_t g_maxClientMessageSize = 4 * 1024 * 1024; // 4MB

/**
 * Maximum wait time for first packet
 */
uint32_t g_clientFirstPacketTimeout = 2000;

/**
 * Time (in seconds) from connection to successful login after which session is terminated (0 to disable)
 */
uint32_t g_clientLoginTimeout = 180;

/**
 * Client session console constructor
 */
ClientSessionConsole::ClientSessionConsole(ClientSession *session, uint16_t msgCode)
{
   m_session = session;
   m_messageCode = msgCode;
}

/**
 * Client session console destructor
 */
ClientSessionConsole::~ClientSessionConsole()
{
}

/**
 * Get client session this console runs in
 */
const GenericClientSession *ClientSessionConsole::getClientSession() const
{
   return m_session;
}

/**
 * Client session console constructor
 */
void ClientSessionConsole::write(const TCHAR *text)
{
   NXCPMessage msg(m_messageCode, 0);
   msg.setField(VID_MESSAGE, text);
   m_session->postMessage(&msg);
}

/**
 * Callback for sending image library delete notifications
 */
static void ImageLibraryDeleteCallback(ClientSession *pSession, void *context)
{
	pSession->onLibraryImageChange(*static_cast<const uuid*>(context), true);
}

/**
 * Socket poller callback
 */
void ClientSession::socketPollerCallback(BackgroundSocketPollResult pollResult, SOCKET hSocket, ClientSession *session)
{
   if (pollResult == BackgroundSocketPollResult::SUCCESS)
   {
      session->readSocketAndWait();
      return;
   }
   if (session->getFlags() & CSF_TERMINATE_REQUESTED)
   {
      ThreadPoolExecute(g_clientThreadPool, terminate, session);
      return;
   }
   if ((pollResult == BackgroundSocketPollResult::TIMEOUT) && session->m_loginDeadlinePoll)
   {
      // Login deadline reached, or session logged in while waiting with shorter timeout
      session->waitForSocketData();
      return;
   }
   session->debugPrintf(5, _T("Socket poll error (%d)"), static_cast<int>(pollResult));
   ThreadPoolExecute(g_clientThreadPool, terminate, session);
}

/**
 * Terminate session
 */
void ClientSession::terminate(ClientSession *session)
{
   session->finalize();
   UnregisterClientSession(session->m_id);
   delete session;
}

/**
 * Client session class constructor
 */
ClientSession::ClientSession(SOCKET hSocket, const InetAddress& addr) : m_downloadFileMap(Ownership::True), m_encryptionLock(MutexType::FAST), m_condEncryptionSetup(false),
         m_subscriptions(true), m_subscriptionLock(MutexType::FAST), m_tcpProxyConnections(0, 16),
         m_pendingObjectNotificationsLock(MutexType::FAST), m_scriptExecutorsLock(MutexType::FAST)
{
   m_id = -1;
   m_socket = hSocket;
   m_socketPoller = nullptr;
   m_messageReceiver = nullptr;
   m_loginInfo = nullptr;
   m_flags = 0;
	m_clientType = CLIENT_TYPE_DESKTOP;
	m_clientAddr = addr;
	m_clientAddr.toString(m_workstation);
   m_webServerAddress[0] = 0;
   m_loginName[0] = 0;
   wcscpy(m_sessionName, L"<not logged in>");
	wcscpy(m_clientInfo, L"n/a");
   m_userId = INVALID_INDEX;
   m_systemAccessRights = 0;
   m_eppExpectedRuleCount = 0;
   m_eppRequestId = 0;
   m_eppDeletedRules = nullptr;
   m_eppDeletedRuleCount = 0;
   m_eppChainId = 0;
   m_eppBaseVersion = 0;
   m_refCount = 0;
   m_encryptionSetupState = EncryptionSetupState::NONE;
   m_encryptionRqId = 0;
   m_sessionKeyMessage = nullptr;
   m_socketReadSuspended = false;
   m_loginDeadlinePoll = false;
   m_messageReceived = false;
   m_agentRequestReceived = false;
	m_console = nullptr;
   m_loginTime = time(nullptr);
   m_soundFileTypes.add(_T("wav"));
   _tcscpy(m_language, _T("en"));
   m_tcpProxyChannelId = 0;
   m_objectNotificationScheduled = false;
   m_objectSyncAccessSequence = 0;
   m_objectSyncHandoffPending = false;
   m_activeObjectSyncs = 0;
   m_objectNotificationBatchSize = 500;
   m_objectNotificationDelay = 200;
   m_lastScreenshotObject = 0;
   m_lastScreenshotTime = 0;
   m_scriptExecutorId = 0;
   RAND_bytes(m_challenge, CLIENT_CHALLENGE_SIZE);
}

/**
 * Destructor
 */
ClientSession::~ClientSession() noexcept
{
   // Double-check reference count
   if (m_refCount > 0)
   {
      debugPrintf(3, _T("Pending requests after ClientSession::finalize() call, waiting for completion"));
      do
      {
         ThreadSleepMs(100);
      } while(m_refCount > 0);
   }

   if (m_socketPoller != nullptr)
      InterlockedDecrement(&m_socketPoller->usageCount);
   delete m_messageReceiver;
   delete m_sessionKeyMessage;
   if (m_socket != INVALID_SOCKET)
   {
      shutdown(m_socket, SHUT_RDWR);
      closesocket(m_socket);
      debugPrintf(6, _T("Socket closed"));
   }
   // m_eppRuleList uses shared_ptr, no manual cleanup needed
   MemFree(m_eppDeletedRules);

	delete m_console;

   m_soundFileTypes.clear();

   m_downloadFileMap.forEach([] (const uint32_t& key, ServerDownloadFileInfo *file) -> EnumerationCallbackResult
      {
         file->close(false);
         return _CONTINUE;
      });

   delete m_loginInfo;

   debugPrintf(5, _T("Session object destroyed"));
}

/**
 * Start session
 */
bool ClientSession::start()
{
   if (m_socketPoller == nullptr)
      return false;
   m_messageReceiver = new SocketMessageReceiver(m_socket, 4096, static_cast<size_t>(g_maxClientMessageSize));
   m_socketPoller->poller.poll(m_socket, g_clientFirstPacketTimeout, socketPollerCallback, this);
   return true;
}

/**
 * Check if file transfer is stalled and should be cancelled
 */
EnumerationCallbackResult ClientSession::checkFileTransfer(const uint32_t &key, ServerDownloadFileInfo *fileTransfer,
      std::pair<ClientSession*, IntegerArray<uint32_t>*> *context)
{
   if (time(nullptr) - fileTransfer->getLastUpdateTime() > 60)
   {
      context->first->debugPrintf(3, _T("File transfer [%u] for file \"%s\" cancelled by timeout"), key, fileTransfer->getFileName());
      context->second->add(key);
      fileTransfer->close(false);
   }
   return _CONTINUE;
}

/**
 * Run session housekeeper
 */
void ClientSession::runHousekeeper()
{
   IntegerArray<uint32_t> cancelList;
   std::pair<ClientSession*, IntegerArray<uint32_t>*> context(this, &cancelList);
   m_downloadFileMap.forEach(ClientSession::checkFileTransfer, &context);
   for (int i = 0; i < cancelList.size(); i++)
   {
      m_downloadFileMap.remove(cancelList.get(i));
   }

   // Agent drops sessions without incoming messages after SessionIdleTimeout, and an idle TCP proxy
   // or SSH terminal channel produces no server to agent traffic. Agent connection keeps raw pointer to
   // this session as TCP proxy callback, so session must outlive the connection reference held by the task.
   m_tcpProxyLock.lock();
   for(int i = 0; i < m_tcpProxyConnections.size(); i++)
   {
      incRefCount();
      shared_ptr<AgentConnectionEx> conn = m_tcpProxyConnections.get(i)->agentConnection;
      ThreadPoolExecute(g_clientThreadPool,
         [this, conn] () mutable -> void
         {
            conn->nop();
            conn.reset();
            decRefCount();
         });
   }
   m_tcpProxyLock.unlock();
}

/**
 * Print debug information
 */
void ClientSession::debugPrintf(int level, const TCHAR *format, ...)
{
   va_list args;
   va_start(args, format);
   nxlog_debug_tag_object2(DEBUG_TAG, m_id, level, format, args);
   va_end(args);
}

/**
 * Write audit log
 */
void ClientSession::writeAuditLog(const wchar_t *subsys, bool success, uint32_t objectId, const wchar_t *format, ...) const
{
   va_list args;
   va_start(args, format);
   WriteAuditLog2(subsys, success, m_userId, m_workstation, m_id, objectId, format, args);
   va_end(args);
}

/**
 * Write audit log with old and new values for changed entity
 */
void ClientSession::writeAuditLogWithValues(const wchar_t *subsys, bool success, uint32_t objectId, const wchar_t *oldValue, const wchar_t *newValue, char valueType, const wchar_t *format, ...) const
{
   va_list args;
   va_start(args, format);
   WriteAuditLogWithValues2(subsys, success, m_userId, m_workstation, m_id, objectId, oldValue, newValue, valueType, format, args);
   va_end(args);
}

/**
 * Write audit log with old and new values for changed entity
 */
void ClientSession::writeAuditLogWithValues(const wchar_t *subsys, bool success, uint32_t objectId, json_t *oldValue, json_t *newValue, const wchar_t *format, ...) const
{
   va_list args;
   va_start(args, format);
   WriteAuditLogWithJsonValues2(subsys, success, m_userId, m_workstation, m_id, objectId, oldValue, newValue, format, args);
   va_end(args);
}

/**
 * Check channel subscription
 */
bool ClientSession::isSubscribedTo(const wchar_t *channel) const
{
   m_subscriptionLock.lock();
   bool subscribed = m_subscriptions.contains(channel);
   m_subscriptionLock.unlock();
   return subscribed;
}

/**
 * Callback for closing all open data collection configurations
 */
static EnumerationCallbackResult CloseDataCollectionConfiguration(const uint32_t *id, void *arg)
{
   shared_ptr<NetObj> object = FindObjectById(*id);
   if ((object != nullptr) && (object->isDataCollectionTarget() || (object->getObjectClass() == OBJECT_TEMPLATE)))
      static_cast<DataCollectionOwner&>(*object).applyDCIChanges(false);
   return _CONTINUE;
}

/**
 * Read from socket (called from socket poller callback)
 */
bool ClientSession::readSocket()
{
   MessageReceiverResult result = readMessage(true);
   while((result == MSGRECV_SUCCESS) && !m_socketReadSuspended)
      result = readMessage(false);
   return (result == MSGRECV_SUCCESS) || (result == MSGRECV_WANT_READ) || (result == MSGRECV_WANT_WRITE);
}

/**
 * Read available messages from socket and wait for more data, or terminate session on error. Called from socket
 * poller callback, and from encryption setup thread when it resumes reading after processing session key.
 */
void ClientSession::readSocketAndWait()
{
   if (!(getFlags() & CSF_TERMINATE_REQUESTED) && readSocket())
   {
      if (m_socketReadSuspended)
      {
         // Session key received: encryption setup thread processes it on thread pool, sets encryption
         // context for message receiver, and then continues reading from socket
         m_condEncryptionSetup.set();
         return;
      }
      if (!(getFlags() & CSF_TERMINATE_REQUESTED))
      {
         waitForSocketData();
         return;
      }
   }
   ThreadPoolExecute(g_clientThreadPool, terminate, this);
}

/**
 * Wait for more data from socket. Session that is not logged in within login timeout is terminated.
 */
void ClientSession::waitForSocketData()
{
   uint32_t timeout = 900000;
   m_loginDeadlinePoll = false;
   uint32_t loginTimeout = g_clientLoginTimeout;
   if (!isAuthenticated() && (loginTimeout > 0))
   {
      time_t elapsed = time(nullptr) - m_loginTime;
      if (elapsed >= static_cast<time_t>(loginTimeout))
      {
         debugPrintf(4, L"Session not logged in within %u seconds", loginTimeout);
         ThreadPoolExecute(g_clientThreadPool, terminate, this);
         return;
      }
      timeout = std::min(timeout, (loginTimeout - static_cast<uint32_t>(elapsed)) * 1000);
      m_loginDeadlinePoll = true;
   }
   m_socketPoller->poller.poll(m_socket, timeout, socketPollerCallback, this);
}

/**
 * Read single message from socket (called from socket poller callback)
 */
MessageReceiverResult ClientSession::readMessage(bool allowSocketRead)
{
   MessageReceiverResult result;
   NXCPMessage *msg = m_messageReceiver->readMessage(0, &result, allowSocketRead);

   if ((result == MSGRECV_WANT_READ) || (result == MSGRECV_WANT_WRITE))
      return result;

   if (result == MSGRECV_DECRYPTION_FAILURE)
   {
      debugPrintf(4, _T("readSocket: Unable to decrypt received message"));
      return result;
   }

   // Receive error
   if (msg == nullptr)
   {
      if (result == MSGRECV_CLOSED)
         debugPrintf(5, _T("readSocket: connection closed"));
      else
         debugPrintf(5, _T("readSocket: message receiving error (%s)"), AbstractMessageReceiver::resultToText(result));
      return result;
   }

   // Request from agent (configuration download or registration) is the only request processed in a session; session is closed after response
   if (m_agentRequestReceived)
   {
      debugPrintf(5, L"Message ignored: session is closing after request from agent");
      delete msg;
      return MSGRECV_SUCCESS;
   }
   bool firstMessage = !m_messageReceived;
   m_messageReceived = true;

   // Skip raw dumps of authentication and password-change requests
   uint16_t code = msg->getCode();
   if ((nxlog_get_debug_level_tag_object(DEBUG_TAG, m_id) >= 8) && (code != CMD_LOGIN) && (code != CMD_SET_PASSWORD) &&
       (code != CMD_VALIDATE_PASSWORD) && (code != CMD_2FA_VALIDATE_RESPONSE))
   {
      String msgDump = NXCPMessage::dump(m_messageReceiver->getRawMessageBuffer(), NXCP_VERSION);
      debugPrintf(8, _T("Message dump:\n%s"), (const TCHAR *)msgDump);
   }

   // Special handling for raw messages
   if (msg->isBinary())
   {
      TCHAR buffer[256];
      debugPrintf(6, _T("Received raw message %s"), NXCPMessageCodeName(msg->getCode(), buffer));

      if ((msg->getCode() == CMD_FILE_DATA) || (msg->getCode() == CMD_ABORT_FILE_TRANSFER))
      {
         incRefCount();
         TCHAR key[32];
         _sntprintf(key, 32, _T("FT_%d"), m_id);
         ThreadPoolExecuteSerialized(g_clientThreadPool, key, this, &ClientSession::processFileTransferMessage, msg);
         msg = nullptr;
      }
      else if (msg->getCode() == CMD_TCP_PROXY_DATA)
      {
         shared_ptr<AgentConnectionEx> conn;
         uint32_t agentChannelId = 0;
         bool sshChannel = false;
         m_tcpProxyLock.lock();
         for(int i = 0; i < m_tcpProxyConnections.size(); i++)
         {
            TcpProxy *p = m_tcpProxyConnections.get(i);
            if (p->clientChannelId == msg->getId())
            {
               conn = p->agentConnection;
               agentChannelId = p->agentChannelId;
               sshChannel = p->sshChannel;
               break;
            }
         }
         m_tcpProxyLock.unlock();
         if ((conn != nullptr) && conn->isConnected() && sshChannel)
         {
            conn->sendSSHChannelData(agentChannelId, static_cast<const BYTE*>(msg->getBinaryData()), msg->getBinaryDataSize());
         }
         else if ((conn != nullptr) && conn->isConnected())
         {
            size_t size = msg->getBinaryDataSize();
            size_t msgSize = size + NXCP_HEADER_SIZE;
            if (msgSize % 8 != 0)
               msgSize += 8 - msgSize % 8;
            NXCP_MESSAGE *fwmsg = static_cast<NXCP_MESSAGE*>(MemAlloc(msgSize));
            fwmsg->code = htons(CMD_TCP_PROXY_DATA);
            fwmsg->flags = htons(MF_BINARY);
            fwmsg->id = htonl(agentChannelId);
            fwmsg->numFields = htonl(static_cast<uint32_t>(size));
            fwmsg->size = htonl(static_cast<uint32_t>(msgSize));
            memcpy(fwmsg->fields, msg->getBinaryData(), size);
            conn->postRawMessage(fwmsg);
         }
         else
         {
            debugPrintf(5, _T("Missing or broken TCP proxy channel %u"), msg->getId());
            if (conn != nullptr)
            {
               m_tcpProxyLock.lock();
               for(int i = 0; i < m_tcpProxyConnections.size(); i++)
               {
                  TcpProxy *p = m_tcpProxyConnections.get(i);
                  if (p->clientChannelId == msg->getId())
                  {
                     m_tcpProxyConnections.remove(i);
                     break;
                  }
               }
               m_tcpProxyLock.unlock();
               conn->setTcpProxyCallback(nullptr);
            }

            NXCPMessage response(CMD_CLOSE_TCP_PROXY, 0);
            response.setField(VID_CHANNEL_ID, msg->getId());
            response.setField(VID_RCC, RCC_COMM_FAILURE);
            postMessage(response);
         }
      }
      delete msg;
   }
   else
   {
      if (msg->getCode() == CMD_SESSION_KEY)
      {
         // Session key is accepted only as response to key request sent by setupEncryption(). Reading from socket
         // is suspended until key is processed, because messages following it can be encrypted with that key.
         m_encryptionLock.lock();
         bool accepted = (m_encryptionSetupState == EncryptionSetupState::WAITING_FOR_KEY) && (msg->getId() == m_encryptionRqId);
         if (accepted)
         {
            m_sessionKeyMessage = msg;
            m_encryptionSetupState = EncryptionSetupState::KEY_RECEIVED;
            m_socketReadSuspended = true;
         }
         m_encryptionLock.unlock();
         if (accepted)
         {
            debugPrintf(6, L"Received message CMD_SESSION_KEY");
         }
         else
         {
            debugPrintf(5, L"Unexpected message CMD_SESSION_KEY ignored");
            delete msg;
         }
      }
      else if ((msg->getCode() == CMD_GET_MY_CONFIG) || (msg->getCode() == CMD_REGISTER_AGENT))
      {
         if (firstMessage)
         {
            m_agentRequestReceived = true;
            incRefCount();
            ThreadPoolExecute(g_clientThreadPool, this, &ClientSession::processRequest, msg);
         }
         else
         {
            debugPrintf(4, L"Agent %s request from %s rejected: not first message in session",
               (msg->getCode() == CMD_GET_MY_CONFIG) ? L"configuration" : L"registration", m_clientAddr.toString().cstr());
            NXCPMessage response(CMD_REQUEST_COMPLETED, msg->getId());
            response.setField(VID_RCC, RCC_OUT_OF_STATE_REQUEST);
            postMessage(response);
            delete msg;
         }
      }
      else if (msg->getCode() == CMD_KEEPALIVE)
      {
         debugPrintf(6, L"Received message CMD_KEEPALIVE");
         respondToKeepalive(msg->getId());
         delete msg;
      }
      else if ((msg->getCode() == CMD_LOGIN) || (msg->getCode() == CMD_2FA_PREPARE_CHALLENGE) || (msg->getCode() == CMD_2FA_VALIDATE_RESPONSE) ||
               (msg->getCode() == CMD_EPP_RECORD) || (msg->getCode() == CMD_GET_EPP) || (msg->getCode() == CMD_SAVE_EPP))
      {
         incRefCount();
         wchar_t key[64] = L"CLSE-";
         IntegerToString(m_id, &key[5]);
         ThreadPoolExecuteSerialized(g_clientThreadPool, key, this, &ClientSession::processRequest, msg);
      }
      else
      {
         incRefCount();
         ThreadPoolExecute(g_clientThreadPool, this, &ClientSession::processRequest, msg);
      }
   }
   return MSGRECV_SUCCESS;
}

/**
 * Finalize session termination
 */
void ClientSession::finalize()
{
   // Mark as terminated (sendMessage calls will not work after that point)
   InterlockedOr(&m_flags, CSF_TERMINATED);

   RemovePendingFileTransferRequests(this);
   RemoveFileMonitorsBySessionId(m_id);
   m_openDataCollectionConfigurations.forEach(CloseDataCollectionConfiguration, nullptr);

   m_scriptExecutorsLock.lock();
   m_scriptExecutors.forEach(
      [] (const uint32_t& id, NXSL_VM *vm) -> EnumerationCallbackResult
      {
         vm->stop();
         return _CONTINUE;
      });
   m_scriptExecutorsLock.unlock();

   m_rtDciFeeds.forEach(
      [] (const uint32_t& id, const shared_ptr<RealTimeDciFeed>& feed) -> EnumerationCallbackResult
      {
         feed->cancel();
         return _CONTINUE;
      });
   m_rtDciFeeds.clear();

   // Waiting while reference count becomes 0
   if (m_refCount > 0)
   {
      debugPrintf(3, _T("Waiting for pending requests..."));
      do
      {
         ThreadSleep(1);
      } while(m_refCount > 0);
   }

   // Close TCP proxy and SSH terminal channels. Agent connections keep raw pointer to this session as TCP proxy
   // callback, and SSH data handlers registered on them capture this session. Records are detached from the list
   // under lock so that callbacks cannot queue messages for this session afterwards (anything queued before that
   // point is covered by reference count check in destructor). setTcpProxyCallback() and closeSSHChannel() wait
   // for callback invocation in progress on agent connection receiver thread, which acquires m_tcpProxyLock,
   // so they are called without holding it. TCP proxy callback that has already removed its record holds session
   // reference instead, and is also covered by reference count check in destructor.
   m_tcpProxyLock.lock();
   SharedObjectArray<TcpProxy> proxyChannels(m_tcpProxyConnections);
   m_tcpProxyConnections.clear();
   m_tcpProxyLock.unlock();
   for(int i = 0; i < proxyChannels.size(); i++)
   {
      TcpProxy *p = proxyChannels.get(i);
      p->agentConnection->setTcpProxyCallback(nullptr);
      if (p->sshChannel)
         p->agentConnection->closeSSHChannel(p->agentChannelId);
      debugPrintf(5, _T("%s channel %u closed on session shutdown"), p->sshChannel ? _T("SSH terminal") : _T("TCP proxy"), p->clientChannelId);
   }

   CloseAllLogsForSession(m_id);

   if (isAuthenticated())
   {
      CALL_ALL_MODULES(pfClientSessionClose, (this));
      WriteAuditLog(AUDIT_SECURITY, TRUE, m_userId, m_workstation, m_id, 0, _T("User logged out (client: %s)"), m_clientInfo);
   }
   debugPrintf(3, _T("Session closed"));
}

/**
 * Finalize file transfer to agent
 */
void ClientSession::finalizeFileTransferToAgent(shared_ptr<AgentConnection> conn, uint32_t requestId)
{
   debugPrintf(6, L"Waiting for final file transfer confirmation from agent for request ID %u", requestId);
   uint32_t rcc = conn->waitForRCC(requestId, 60000); // Wait up to 60 seconds for final confirmation
   debugPrintf(6, L"File transfer request %u: %s", requestId, AgentErrorCodeToText(rcc));

   // Send final confirmation to client
   NXCPMessage response(CMD_REQUEST_COMPLETED, requestId);
   response.setEndOfSequence();
   response.setField(VID_RCC, AgentErrorToRCC(rcc));
   sendMessage(response);
   decRefCount();
}

/**
 * Prepare for receiving a file that the client will send with ID of given request (to be called by handler
 * of that request before it sends the response, so that the client starts sending the file only after that).
 * File is written under given name. Completion handler is called with the file name when file is received
 * (second argument is true) or when transfer has failed or was cancelled (second argument is false, file is
 * already deleted); it is called by the thread that processes file transfer messages of this session.
 * Returns false if file cannot be opened for writing.
 */
bool ClientSession::receiveFile(uint32_t requestId, const wchar_t *fileName, std::function<void (const wchar_t*, bool)> completionHandler)
{
   auto fileInfo = new ServerDownloadFileInfo(fileName,
      [completionHandler] (const wchar_t *fileName, uint32_t uploadData, bool success) -> void
      {
         completionHandler(fileName, success);
      });
   if (!fileInfo->open())
   {
      delete fileInfo;
      return false;
   }
   m_downloadFileMap.set(requestId, fileInfo);
   return true;
}

/**
 * Process file transfer message
 */
void ClientSession::processFileTransferMessage(NXCPMessage *msg)
{
   ServerDownloadFileInfo *dInfo = m_downloadFileMap.get(msg->getId());
   if (dInfo != nullptr)
   {
      if (msg->getCode() == CMD_FILE_DATA)
      {
         if (dInfo->write(msg->getBinaryData(), msg->getBinaryDataSize(), msg->isCompressedStream()))
         {
            if (msg->isEndOfFile())
            {
               debugPrintf(6, _T("Got end of file marker"));

               NXCPMessage response(CMD_REQUEST_COMPLETED, msg->getId());
               response.setField(VID_RCC, RCC_SUCCESS);
               sendMessage(response);

               dInfo->close(true);
               m_downloadFileMap.remove(msg->getId());
            }
         }
         else
         {
            debugPrintf(6, _T("I/O error"));

            NXCPMessage response(CMD_REQUEST_COMPLETED, msg->getId());
            response.setField(VID_RCC, RCC_IO_ERROR);
            sendMessage(response);

            dInfo->close(false);
            m_downloadFileMap.remove(msg->getId());
         }
      }
      else
      {
         // Abort current file transfer because of client's problem
         dInfo->close(false);
         m_downloadFileMap.remove(msg->getId());
      }
   }
   else
   {
      shared_ptr<AgentFileTransfer> ft = m_agentFileTransfers.get(msg->getId());
      if (ft != nullptr)
      {
         if (msg->getCode() == CMD_FILE_DATA)
         {
            // Check if we should start caching file on file system - this could happen if connection to agent is much slower
            // than connection from client (32 requests is about 1MB of file data)
            if ((ft->fileName == nullptr) && (ThreadPoolGetSerializedRequestCount(g_clientThreadPool, ft->key) > 32))
            {
               debugPrintf(6, _T("Slow file send to agent (request ID %u), start caching on file system"), msg->getId());
               TCHAR fileName[MAX_PATH];
               GetNetXMSDirectory(nxDirData, fileName);
               _tcslcat(fileName, FS_PATH_SEPARATOR, MAX_PATH);
               _tcslcat(fileName, ft->key, MAX_PATH);
               ft->fileName = MemCopyString(fileName);
               incRefCount();
               ThreadPoolExecuteSerialized(g_clientThreadPool, ft->key, this, &ClientSession::agentFileTransferFromFile, ft);
            }

            if (ft->fileName != nullptr)
            {
               bool success;
               ft->mutex.lock();
               int fd = _topen(ft->fileName, O_CREAT | O_APPEND | O_WRONLY | O_BINARY, S_IRUSR | S_IWUSR);
               if (fd != -1)
               {
                  NXCP_MESSAGE *data = msg->serialize(ft->connection->isCompressionAllowed());
                  int bytes = static_cast<int>(ntohl(data->size));
                  success = (_write(fd, data, bytes) == bytes);
                  _close(fd);
                  MemFree(data);
               }
               else
               {
                  success = false;
               }
               ft->mutex.unlock();
               if (success && msg->isEndOfFile())
               {
                  ft->active = false;
               }
               else if (!success)
               {
                  debugPrintf(6, _T("Error writing to file transfer cache file (request ID %u): %s"), msg->getId(), _tcserror(errno));

                  NXCPMessage response(CMD_REQUEST_COMPLETED, msg->getId());
                  response.setField(VID_RCC, RCC_COMM_FAILURE);
                  sendMessage(response);

                  ft->failure = true;
                  ft->active = false;
                  m_agentFileTransfers.remove(msg->getId());
               }
            }
            else
            {
               incRefCount();
               ThreadPoolExecuteSerialized(g_clientThreadPool, ft->key, this, &ClientSession::sendAgentFileTransferMessage, ft, msg);
               msg = nullptr;
            }
         }
         else if (msg->getCode() == CMD_ABORT_FILE_TRANSFER)
         {
            // Resend abort message
            incRefCount();
            ft->failure = true;
            ft->active = false;
            ThreadPoolExecuteSerialized(g_clientThreadPool, ft->key, this, &ClientSession::sendAgentFileTransferMessage, ft, msg);
            m_agentFileTransfers.remove(msg->getId());
            msg = nullptr;
         }
      }
      else
      {
         debugPrintf(4, _T("Out of state message (ID: %d)"), msg->getId());
      }
   }
   delete msg;
   decRefCount();
}

/**
 * Send agent file transfer message
 */
void ClientSession::sendAgentFileTransferMessage(shared_ptr<AgentFileTransfer> ft, NXCPMessage *msg)
{
   bool success = ft->connection->sendMessage(msg);
   if (msg->getCode() == CMD_FILE_DATA)
   {
      if (success)
      {
         if (msg->isEndOfFile())
         {
            debugPrintf(6, _T("Got end of file marker for request ID %u"), msg->getId());
            incRefCount();
            ThreadPoolExecuteSerialized(g_clientThreadPool, ft->key, this, &ClientSession::finalizeFileTransferToAgent, ft->connection, msg->getId());
            m_agentFileTransfers.remove(msg->getId());
         }
         else if (ft->reportProgress)
         {
            // Update number of bytes transferred
            uint64_t bytes;
            if (msg->isCompressedStream())
            {
               const BYTE *payload = msg->getBinaryData();
               bytes = (static_cast<uint64_t>(payload[2]) << 8) | static_cast<uint64_t>(payload[3]);
            }
            else
            {
               bytes = msg->getBinaryDataSize();
            }
            ft->bytesTransferred += bytes;

            time_t now = time(nullptr);
            if (now - ft->lastReportTime >= 2)
            {
               NXCPMessage response(CMD_REQUEST_COMPLETED, msg->getId());
               response.setField(VID_RCC, RCC_SUCCESS);
               response.setField(VID_FILE_SIZE, ft->bytesTransferred);
               sendMessage(response);
               ft->lastReportTime = now;
            }
         }
      }
      else
      {
         debugPrintf(6, _T("Error while sending file to agent (request ID %u)"), msg->getId());
         m_agentFileTransfers.remove(msg->getId());

         NXCPMessage response(CMD_REQUEST_COMPLETED, msg->getId());
         response.setField(VID_RCC, RCC_COMM_FAILURE);
         sendMessage(response);
      }
   }
   delete msg;
   decRefCount();
}

/**
 * Send data from agent file transfer cache file
 */
bool ClientSession::sendDataFromCacheFile(AgentFileTransfer *ft)
{
   if (_taccess(ft->fileName, 0) != 0)
      return true;   // Assume cache file does not exist yet

   TCHAR tempFileName[MAX_PATH];
   _tcscpy(tempFileName, ft->fileName);
   _tcscat(tempFileName, _T(".out"));

   ft->mutex.lock();
   _trename(ft->fileName, tempFileName);
   ft->mutex.unlock();

   int fd = _topen(tempFileName, O_RDONLY | O_BINARY);
   if (fd == -1)
   {
      debugPrintf(6, _T("Cannot open file transfer cache file %s (%s)"), tempFileName, _tcserror(errno));
      _tremove(tempFileName);
      return false;
   }

   bool success = true;
   uint32_t msgCount = 0;
   time_t lastProbeTime = time(nullptr);
   size_t bufferSize = FILE_BUFFER_SIZE + 64;
   char *buffer = MemAllocArrayNoInit<char>(bufferSize);

   while(true)
   {
      int bytes = _read(fd, buffer, NXCP_HEADER_SIZE);
      if (bytes < 0)
      {
         debugPrintf(6, _T("Cannot read file transfer cache file %s (%s)"), tempFileName, _tcserror(errno));
         success = false;
         break;
      }

      if (bytes == 0)
         break;

      if (bytes < NXCP_HEADER_SIZE)
      {
         debugPrintf(6, _T("Corrupted file transfer cache file %s"), tempFileName);
         success = false;
         break;
      }

      int msgSize = ntohl(reinterpret_cast<NXCP_MESSAGE*>(buffer)->size);
      if (msgSize > bufferSize)
      {
         bufferSize = msgSize;
         buffer = MemRealloc(buffer, bufferSize);
      }

      bytes = _read(fd, buffer + NXCP_HEADER_SIZE, msgSize - NXCP_HEADER_SIZE);
      if (bytes != msgSize - NXCP_HEADER_SIZE)
      {
         if (bytes < 0)
            debugPrintf(6, _T("Cannot read file transfer cache file %s (%s)"), tempFileName, _tcserror(errno));
         else
            debugPrintf(6, _T("Corrupted file transfer cache file %s"), tempFileName);
         success = false;
         break;
      }

      success = ft->connection->sendRawMessage(reinterpret_cast<NXCP_MESSAGE*>(buffer));
      if (!success)
      {
         debugPrintf(6, _T("Cannot send data from file transfer cache file %s"), tempFileName);
         break;
      }
      msgCount++;

      // Call nop() method on agent connection to send keepalive request
      // This will throttle file transfer (because server will wait for agent response) and
      // prevent timeout in background poller on server side
      time_t now = time(nullptr);
      if ((now - lastProbeTime > 5) || (msgCount > 8))
      {
         uint32_t rcc = ft->connection->nop();
         if (rcc != ERR_SUCCESS)
         {
            debugPrintf(6, _T("Agent connection validation failed for file transfer %u (%s)"), ft->requestId, AgentErrorCodeToText(rcc));
            success = false;
            break;
         }
         lastProbeTime = now;
         msgCount = 0;
      }

      if (ft->reportProgress)
      {
         // Update number of bytes transferred
         uint16_t flags = ntohs(reinterpret_cast<NXCP_MESSAGE*>(buffer)->flags);
         uint64_t dataBytes;
         if ((flags & (MF_COMPRESSED | MF_STREAM)) == (MF_COMPRESSED | MF_STREAM))
         {
            dataBytes = ntohs(*reinterpret_cast<uint16_t*>(buffer + NXCP_HEADER_SIZE + 2));
         }
         else
         {
            dataBytes = ntohl(reinterpret_cast<NXCP_MESSAGE*>(buffer)->numFields);
         }
         ft->bytesTransferred += dataBytes;

         if (now - ft->lastReportTime >= 5)
         {
            NXCPMessage notification(CMD_REQUEST_COMPLETED, ft->requestId);
            notification.setField(VID_RCC, RCC_SUCCESS);
            notification.setField(VID_FILE_SIZE, ft->bytesTransferred);
            sendMessage(notification);
            ft->lastReportTime = now;
         }
      }
   }

   _close(fd);
   _tremove(tempFileName);
   MemFree(buffer);
   return success;
}

/**
 * Continue file transfer from file
 */
void ClientSession::agentFileTransferFromFile(shared_ptr<AgentFileTransfer> ft)
{
   // If server switched to cached file transfer mode it means that connection to agent is slow
   // Increase command timeout on agent connection so connection checks does not fail
   ft->connection->setCommandTimeout(60000);

   bool failure = false;
   while(ft->active)
   {
      if (!sendDataFromCacheFile(ft.get()))
      {
         failure = true;
         break;
      }
   }

   if (!failure && !ft->failure)
   {
      // Transfer from client complete, send rest of cache file to agent
      if (sendDataFromCacheFile(ft.get()))
      {
         debugPrintf(6, _T("Got end of file marker for request ID %u"), ft->requestId);
         incRefCount();
         ThreadPoolExecuteSerialized(g_clientThreadPool, ft->key, this, &ClientSession::finalizeFileTransferToAgent, ft->connection, ft->requestId);
      }
      else
      {
         failure = true;
      }
   }

   if (failure || ft->failure)
   {
      NXCPMessage response(CMD_REQUEST_COMPLETED, ft->requestId);
      response.setField(VID_RCC, RCC_IO_ERROR);
      sendMessage(response);

      NXCP_MESSAGE *msg = CreateRawNXCPMessage(CMD_FILE_DATA, ft->requestId, MF_STREAM | MF_END_OF_FILE, nullptr, 0, nullptr, false);
      ft->connection->sendRawMessage(msg);
      MemFree(msg);
   }

   m_agentFileTransfers.remove(ft->requestId);
   decRefCount();
}

/**
 * Request processing
 */
void ClientSession::processRequest(NXCPMessage *request)
{
   uint16_t code = request->getCode();

   TCHAR buffer[128];
   debugPrintf(6, _T("Received message %s"), NXCPMessageCodeName(code, buffer));
   if (!isAuthenticated() &&
       (code != CMD_LOGIN) &&
       (code != CMD_GET_SERVER_INFO) &&
       (code != CMD_REQUEST_ENCRYPTION) &&
       (code != CMD_GET_MY_CONFIG) &&
       (code != CMD_REGISTER_AGENT) &&
       (code != CMD_2FA_PREPARE_CHALLENGE) &&
       (code != CMD_2FA_VALIDATE_RESPONSE))
   {
      debugPrintf(6, _T("Cannot process request: session is not authenticated"));
      delete request;
      decRefCount();
      return;
   }

   if ((getEncryptionContext() == nullptr) &&
       (code != CMD_GET_SERVER_INFO) &&
       (code != CMD_REQUEST_ENCRYPTION) &&
       (code != CMD_GET_MY_CONFIG) &&
       (code != CMD_REGISTER_AGENT))
   {
      debugPrintf(6, _T("Cannot process request: session is not encrypted"));
      NXCPMessage response(CMD_REQUEST_COMPLETED, request->getId());
      response.setField(VID_RCC, RCC_OUT_OF_STATE_REQUEST);
      sendMessage(response);
      delete request;
      decRefCount();
      return;
   }

   // A cluster node in standby role serves protocol negotiation only; any
   // other request (including login) is answered with RCC_SERVER_IS_STANDBY
   // and the active node's address so the client can redirect
   if (HAIsClusterMode() && !(g_flags & AF_SERVER_INITIALIZED) &&
       (code != CMD_GET_SERVER_INFO) &&
       (code != CMD_REQUEST_ENCRYPTION))
   {
      debugPrintf(6, _T("Cannot process request: server is in standby role"));
      NXCPMessage response(CMD_REQUEST_COMPLETED, request->getId());
      response.setField(VID_RCC, RCC_SERVER_IS_STANDBY);
      wchar_t activeServerAddress[256];
      HAGetActiveServerAddress(activeServerAddress, 256);
      response.setField(VID_ACTIVE_SERVER_ADDRESS, activeServerAddress);
      sendMessage(response);
      delete request;
      decRefCount();
      return;
   }

   switch(code)
   {
      case CMD_LOGIN:
         login(*request);
         break;
      case CMD_REQUEST_AUTH_TOKEN:
         issueAuthToken(*request);
         break;
      case CMD_GET_AUTH_TOKENS:
         getAuthTokens(*request);
         break;
      case CMD_GET_AUTH_TOKEN_SCOPES:
         getAuthTokenScopes(*request);
         break;
      case CMD_REVOKE_AUTH_TOKEN:
         revokeAuthToken(*request);
         break;
      case CMD_GET_SERVER_INFO:
         sendServerInfo(*request);
         break;
      case CMD_GET_MY_CONFIG:
      case CMD_REGISTER_AGENT:
         if (code == CMD_GET_MY_CONFIG)
            sendConfigForAgent(*request);
         else
            registerAgent(*request);
         // Request from agent is the only request of the session
         InterlockedOr(&m_flags, CSF_TERMINATE_REQUESTED);
         m_socketPoller->poller.cancel(m_socket);
         break;
      case CMD_GET_OBJECTS:
         getObjects(*request);
         break;
      case CMD_GET_SELECTED_OBJECTS:
         getSelectedObjects(*request);
         break;
      case CMD_QUERY_OBJECT_DETAILS:
         queryObjectDetails(*request);
         break;
      case CMD_GET_OBJECT_QUERIES:
         getObjectQueries(*request);
         break;
      case CMD_MODIFY_OBJECT_QUERY:
         modifyObjectQuery(*request);
         break;
      case CMD_DELETE_OBJECT_QUERY:
         deleteObjectQuery(*request);
         break;
      case CMD_GET_CONFIG_VARLIST:
         getConfigurationVariables(*request);
         break;
      case CMD_GET_PUBLIC_CONFIG_VAR:
         getPublicConfigurationVariable(*request);
         break;
      case CMD_SET_CONFIG_VARIABLE:
         setConfigurationVariable(*request);
         break;
      case CMD_SET_CONFIG_TO_DEFAULT:
         setDefaultConfigurationVariableValues(*request);
         break;
      case CMD_DELETE_CONFIG_VARIABLE:
         deleteConfigurationVariable(*request);
         break;
      case CMD_CONFIG_GET_CLOB:
         getConfigCLOB(*request);
         break;
      case CMD_CONFIG_SET_CLOB:
         setConfigCLOB(*request);
         break;
      case CMD_GET_ALARM_CATEGORIES:
         getAlarmCategories(*request);
         break;
      case CMD_MODIFY_ALARM_CATEGORY:
         modifyAlarmCategory(*request);
         break;
      case CMD_DELETE_ALARM_CATEGORY:
         deleteAlarmCategory(*request);
         break;
      case CMD_LOAD_EVENT_DB:
         getEventTemplates(*request);
         break;
      case CMD_SET_EVENT_INFO:
         modifyEventTemplate(*request);
         break;
      case CMD_DELETE_EVENT_TEMPLATE:
         deleteEventTemplate(*request);
         break;
      case CMD_MODIFY_OBJECT:
         modifyObject(*request);
         break;
      case CMD_ENABLE_ANONYMOUS_ACCESS:
         enableAnonymousObjectAccess(*request);
         break;
      case CMD_SET_OBJECT_MGMT_STATUS:
         changeObjectMgmtStatus(*request);
         break;
      case CMD_ENTER_MAINT_MODE:
         enterMaintenanceMode(*request);
         break;
      case CMD_LEAVE_MAINT_MODE:
         leaveMaintenanceMode(*request);
         break;
      case CMD_LOAD_USER_DB:
         sendUserDB(*request);
         break;
      case CMD_GET_SELECTED_USERS:
         getSelectedUsers(*request);
         break;
      case CMD_CREATE_USER:
         createUser(*request);
         break;
      case CMD_UPDATE_USER:
         updateUser(*request);
         break;
      case CMD_DETACH_LDAP_USER:
         detachLdapUser(*request);
         break;
      case CMD_DELETE_USER:
         deleteUser(*request);
         break;
      case CMD_SET_PASSWORD:
         setPassword(*request);
         break;
      case CMD_VALIDATE_PASSWORD:
         validatePassword(*request);
         break;
      case CMD_GET_NODE_DCI_LIST:
         openNodeDCIList(*request);
         break;
      case CMD_UNLOCK_NODE_DCI_LIST:
         closeNodeDCIList(*request);
         break;
      case CMD_GET_DC_OBJECT:
         getDCObject(*request);
         break;
      case CMD_MODIFY_NODE_DCI:
      case CMD_DELETE_NODE_DCI:
         modifyNodeDCI(*request);
         break;
      case CMD_SET_DCI_STATUS:
         changeDCIStatus(*request);
         break;
      case CMD_COPY_DCI:
         copyDCI(*request);
         break;
      case CMD_BULK_DCI_UPDATE:
         bulkDCIUpdate(*request);
         break;
      case CMD_GET_DCI_DATA:
         getCollectedData(*request);
         break;
      case CMD_GET_TABLE_DCI_DATA:
         getTableCollectedData(*request);
         break;
      case CMD_CLEAR_DCI_DATA:
         clearDCIData(*request);
         break;
      case CMD_DELETE_DCI_ENTRY:
         deleteDCIEntry(*request);
         break;
      case CMD_FORCE_DCI_POLL:
         forceDCIPoll(*request);
         break;
      case CMD_RECALCULATE_DCI_VALUES:
         recalculateDCIValues(*request);
         break;
      case CMD_REGENERATE_ANOMALY_PROFILE:
         regenerateAnomalyProfile(*request);
         break;
      case CMD_GET_MIB_TIMESTAMP:
         getMIBTimestamp(*request);
         break;
      case CMD_GET_MIB:
         getMIBFile(*request);
         break;
      case CMD_CREATE_OBJECT:
         createObject(*request);
         break;
      case CMD_BIND_OBJECT:
         changeObjectBinding(*request, true);
         break;
      case CMD_UNBIND_OBJECT:
         changeObjectBinding(*request, false);
         break;
      case CMD_MOVE_OBJECT:
         moveObject(*request);
         break;
      case CMD_ADD_CLUSTER_NODE:
         addClusterNode(*request);
         break;
      case CMD_ADD_WIRELESS_DOMAIN_CNTRL:
         addWirelessDomainController(*request);
         break;
      case CMD_GET_ALL_ALARMS:
         getAlarms(*request);
         break;
      case CMD_GET_ALARM_COMMENTS:
         getAlarmComments(*request);
         break;
      case CMD_UPDATE_ALARM_COMMENT:
         updateAlarmComment(*request);
         break;
      case CMD_DELETE_ALARM_COMMENT:
         deleteAlarmComment(*request);
         break;
      case CMD_GET_ALARM:
         getAlarm(*request);
         break;
      case CMD_GET_ALARM_EVENTS:
         getAlarmEvents(*request);
         break;
      case CMD_ACK_ALARM:
         acknowledgeAlarm(*request);
         break;
      case CMD_RESOLVE_ALARM:
         resolveAlarm(*request, false);
         break;
      case CMD_TERMINATE_ALARM:
         resolveAlarm(*request, true);
         break;
      case CMD_BULK_RESOLVE_ALARMS:
         bulkResolveAlarms(*request, false);
         break;
      case CMD_BULK_TERMINATE_ALARMS:
         bulkResolveAlarms(*request, true);
         break;
      case CMD_OPEN_HELPDESK_ISSUE:
         openHelpdeskIssue(*request);
         break;
      case CMD_GET_HELPDESK_URL:
         getHelpdeskUrl(*request);
         break;
      case CMD_UNLINK_HELPDESK_ISSUE:
         unlinkHelpdeskIssue(*request);
         break;
      case CMD_GET_INCIDENTS:
         getIncidents(*request);
         break;
      case CMD_GET_INCIDENT_DETAILS:
         getIncidentDetails(*request);
         break;
      case CMD_CREATE_INCIDENT:
         createIncident(*request);
         break;
      case CMD_UPDATE_INCIDENT:
         updateIncident(*request);
         break;
      case CMD_CHANGE_INCIDENT_STATE:
         changeIncidentState(*request);
         break;
      case CMD_ASSIGN_INCIDENT:
         assignIncident(*request);
         break;
      case CMD_LINK_ALARM_TO_INCIDENT:
         linkAlarmToIncident(*request);
         break;
      case CMD_UNLINK_ALARM_FROM_INCIDENT:
         unlinkAlarmFromIncident(*request);
         break;
      case CMD_ADD_INCIDENT_COMMENT:
         addIncidentComment(*request);
         break;
      case CMD_GET_INCIDENT_ACTIVITY:
         getIncidentActivity(*request);
         break;
      case CMD_CREATE_ACTION:
         createAction(*request);
         break;
      case CMD_MODIFY_ACTION:
         updateAction(*request);
         break;
      case CMD_DELETE_ACTION:
         deleteAction(*request);
         break;
      case CMD_LOAD_ACTIONS:
         sendAllActions(*request);
         break;
      case CMD_DELETE_OBJECT:
         deleteObject(*request);
         break;
      case CMD_DECOMMISSION_NODE:
         decommissionNode(*request);
         break;
      case CMD_POLL_OBJECT:
         forcedObjectPoll(*request);
         break;
      case CMD_TRAP:
         onTrap(*request);
         break;
      case CMD_WAKEUP_NODE:
         onWakeUpNode(*request);
         break;
      case CMD_CREATE_TRAP:
         editTrap(*request, TRAP_CREATE);
         break;
      case CMD_MODIFY_TRAP:
         editTrap(*request, TRAP_UPDATE);
         break;
      case CMD_DELETE_TRAP:
         editTrap(*request, TRAP_DELETE);
         break;
      case CMD_LOAD_TRAP_CFG:
         sendAllTraps(*request);
         break;
      case CMD_GET_TRAP_CFG_RO:
         sendAllTraps2(*request);
         break;
      case CMD_QUERY_PARAMETER:
         queryMetric(*request);
         break;
      case CMD_QUERY_LIST:
         queryList(*request);
         break;
      case CMD_QUERY_TABLE:
         queryTable(*request);
         break;
      case CMD_GET_PACKAGE_LIST:
         getInstalledPackages(*request);
         break;
      case CMD_INSTALL_PACKAGE:
         installPackage(*request);
         break;
      case CMD_UPDATE_PACKAGE_METADATA:
         updatePackageMetadata(*request);
         break;
      case CMD_REMOVE_PACKAGE:
         removePackage(*request);
         break;
      case CMD_DEPLOY_PACKAGE:
         deployPackage(*request);
         break;
      case CMD_GET_PACKAGE_DEPLOYMENT_JOBS:
         getPackageDeploymentJobs(*request);
         break;
      case CMD_CANCEL_PACKAGE_DEPLOYMENT_JOB:
         cancelPackageDeploymentJob(*request);
         break;
      case CMD_GET_PARAMETER_LIST:
         getParametersList(*request);
         break;
      case CMD_GET_LIST_LIST:
         getListsList(*request);
         break;
      case CMD_GET_DATA_COLLECTION_SUMMARY:
         getDataCollectionSummary(*request);
         break;
      case CMD_GET_RECONCILIATION_STATUS:
         getReconciliationStatus(*request);
         break;
      case CMD_GET_DCI_VALUES:
         getLastValuesByDciId(*request);
         break;
      case CMD_GET_TOOLTIP_LAST_VALUES:
         getTooltipLastValues(*request);
         break;
      case CMD_GET_TABLE_LAST_VALUE:
         getTableLastValue(*request);
         break;
      case CMD_GET_DCI_LAST_VALUE:
         getLastValue(*request);
         break;
      case CMD_GET_THRESHOLD_SUMMARY:
         getThresholdSummary(*request);
         break;
      case CMD_GET_USER_VARIABLE:
         getUserVariable(*request);
         break;
      case CMD_SET_USER_VARIABLE:
         setUserVariable(*request);
         break;
      case CMD_DELETE_USER_VARIABLE:
         deleteUserVariable(*request);
         break;
      case CMD_ENUM_USER_VARIABLES:
         enumUserVariables(*request);
         break;
      case CMD_CHANGE_ZONE:
         changeObjectZone(*request);
         break;
      case CMD_REQUEST_ENCRYPTION:
         setupEncryption(*request);
         break;
      case CMD_READ_AGENT_CONFIG_FILE:
         readAgentConfiguration(*request, AgentConfigType::MASTER_FILE);
         break;
      case CMD_GET_AGENT_EFFECTIVE_CONFIG:
         readAgentConfiguration(*request, AgentConfigType::EFFECTIVE);
         break;
      case CMD_WRITE_AGENT_CONFIG_FILE:
         writeAgentConfigFile(*request);
         break;
      case CMD_EXECUTE_ACTION:
         executeAction(*request);
         break;
      case CMD_GET_OBJECT_TOOLS:
         getObjectTools(*request);
         break;
      case CMD_EXEC_TABLE_TOOL:
         execTableTool(*request);
         break;
      case CMD_GET_OBJECT_TOOL_DETAILS:
         getObjectToolDetails(*request);
         break;
      case CMD_UPDATE_OBJECT_TOOL:
         updateObjectTool(*request);
         break;
      case CMD_DELETE_OBJECT_TOOL:
         deleteObjectTool(*request);
         break;
      case CMD_CHANGE_OBJECT_TOOL_STATUS:
         changeObjectToolStatus(*request);
         break;
      case CMD_GENERATE_OBJECT_TOOL_ID:
         generateObjectToolId(*request);
         break;
      case CMD_CHANGE_SUBSCRIPTION:
         changeSubscription(*request);
         break;
      case CMD_GET_SCRIPT_LIST:
         sendScriptList(*request);
         break;
      case CMD_GET_SCRIPT:
         sendScript(*request);
         break;
      case CMD_UPDATE_SCRIPT:
         updateScript(*request);
         break;
      case CMD_RENAME_SCRIPT:
         renameScript(*request);
         break;
      case CMD_DELETE_SCRIPT:
         deleteScript(*request);
         break;
      case CMD_START_SNMP_WALK:
         startSnmpWalk(*request);
         break;
      case CMD_RESOLVE_DCI_NAMES:
         resolveDCINames(*request);
         break;
      case CMD_GET_DCI_THRESHOLDS:
         sendDCIThresholds(*request);
         break;
      case CMD_GET_RELATED_EVENTS_LIST:
         getRelatedEventList(*request);
         break;
      case CMD_GET_DCI_SCRIPT_LIST:
         getDCIScriptList(*request);
         break;
      case CMD_GET_EPP_SCRIPT_LIST:
         getEPPScriptList(*request);
         break;
      case CMD_GET_SUMMARY_TABLE_SCRIPT_LIST:
         getSummaryTableScriptList(*request);
         break;
      case CMD_GET_SCRIPT_DEPENDENCIES:
         getScriptDependencies(*request);
         break;
      case CMD_GET_PERFTAB_DCI_LIST:
         getPerfTabDCIList(*request);
         break;
      case CMD_PUSH_DCI_DATA:
         pushDCIData(*request);
         break;
      case CMD_GET_AGENT_CONFIGURATION_LIST:
         getAgentConfigurationList(*request);
         break;
      case CMD_GET_AGENT_CONFIGURATION:
         getAgentConfiguration(*request);
         break;
      case CMD_UPDATE_AGENT_CONFIGURATION:
         updateAgentConfiguration(*request);
         break;
      case CMD_DELETE_AGENT_CONFIGURATION:
         deleteAgentConfiguration(*request);
         break;
      case CMD_SWAP_AGENT_CONFIGURATIONS:
         swapAgentConfigurations(*request);
         break;
      case CMD_UPDATE_OBJECT_COMMENTS:
         updateObjectComments(*request);
         break;
      case CMD_UPDATE_RESPONSIBLE_USERS:
         updateResponsibleUsers(*request);
         break;
      case CMD_GET_EFFECTIVE_RESPONSIBLE_USERS:
         getEffectiveResponsibleUsers(*request);
         break;
      case CMD_GET_ADDR_LIST:
         getAddrList(*request);
         break;
      case CMD_SET_ADDR_LIST:
         setAddrList(*request);
         break;
      case CMD_RESET_COMPONENT:
         resetComponent(*request);
         break;
      case CMD_EXPORT_CONFIGURATION:
         exportConfiguration(*request);
         break;
      case CMD_IMPORT_CONFIGURATION:
         importConfiguration(*request);
         break;
      case CMD_IMPORT_CONFIGURATION_FILE:
         importConfigurationFromFile(*request);
         break;
      case CMD_GET_GRAPH_LIST:
         getGraphList(*request);
         break;
      case CMD_GET_GRAPH:
         getGraph(*request);
         break;
      case CMD_SAVE_GRAPH:
         saveGraph(*request);
         break;
      case CMD_DELETE_GRAPH:
         deleteGraph(*request);
         break;
      case CMD_QUERY_L2_TOPOLOGY:
         queryL2Topology(*request);
         break;
      case CMD_QUERY_IP_TOPOLOGY:
         queryIPTopology(*request);
         break;
      case CMD_QUERY_OSPF_TOPOLOGY:
         queryOSPFTopology(*request);
         break;
      case CMD_QUERY_INTERNAL_TOPOLOGY:
         queryInternalCommunicationTopology(*request);
         break;
      case CMD_SEND_NOTIFICATION:
         sendNotification(*request);
         break;
      case CMD_GET_COMMUNITY_LIST:
      case CMD_GET_USM_CREDENTIALS:
      case CMD_GET_WELL_KNOWN_PORT_LIST:
      case CMD_GET_SHARED_SECRET_LIST:
      case CMD_GET_SSH_CREDENTIALS:
         getNetworkCredentials(*request);
         break;
      case CMD_UPDATE_COMMUNITY_LIST:
         updateCommunityList(*request);
         break;
      case CMD_UPDATE_SHARED_SECRET_LIST:
         updateSharedSecretList(*request);
         break;
      case CMD_UPDATE_WELL_KNOWN_PORT_LIST:
         updateWellKnownPortList(*request);
         break;
      case CMD_UPDATE_USM_CREDENTIALS:
         updateUsmCredentials(*request);
         break;
      case CMD_UPDATE_SSH_CREDENTIALS:
         updateSshCredentials(*request);
         break;
      case CMD_GET_PERSISTENT_STORAGE:
         getPersistantStorage(*request);
         break;
      case CMD_SET_PSTORAGE_VALUE:
         setPstorageValue(*request);
         break;
      case CMD_DELETE_PSTORAGE_VALUE:
         deletePstorageValue(*request);
         break;
      case CMD_GET_SERVER_FILE:
         getServerFile(*request);
         break;
      case CMD_GET_AGENT_FILE:
         getAgentFile(*request);
         break;
      case CMD_GET_AGENT_LOG_FILE:
         getAgentLogFile(*request);
         break;
      case CMD_GET_FIRMWARE_PLATFORMS:
         getFirmwarePlatforms(*request);
         break;
      case CMD_CANCEL_FILE_MONITORING:
         cancelFileMonitoring(*request);
         break;
      case CMD_TEST_DCI_TRANSFORMATION:
         testDCITransformation(*request);
         break;
      case CMD_EXECUTE_SCRIPT:
         executeScript(*request);
         break;
      case CMD_EXECUTE_LIBRARY_SCRIPT:
         executeLibraryScript(*request);
         break;
      case CMD_EXECUTE_DASHBOARD_SCRIPT:
         executeDashboardScript(*request);
         break;
      case CMD_STOP_SCRIPT:
         stopScript(*request);
         break;
      case CMD_GET_BACKGROUND_TASK_STATE:
         getBackgroundTaskState(*request);
         break;
      case CMD_OPEN_SERVER_LOG:
         openServerLog(*request);
         break;
      case CMD_CLOSE_SERVER_LOG:
         closeServerLog(*request);
         break;
      case CMD_QUERY_LOG:
         queryServerLog(*request);
         break;
      case CMD_GET_LOG_DATA:
         getServerLogQueryData(*request);
         break;
      case CMD_GET_LOG_RECORD_DETAILS:
         getServerLogRecordDetails(*request);
         break;
      case CMD_GET_LOG_QUERY_SQL:
         getServerLogQuerySql(*request);
         break;
      case CMD_FIND_NODE_CONNECTION:
         findNodeConnection(*request);
         break;
      case CMD_FIND_MAC_LOCATION:
         findMacAddress(*request);
         break;
      case CMD_FIND_IP_LOCATION:
         findIpAddress(*request);
         break;
      case CMD_FIND_HOSTNAME_LOCATION:
         findHostname(*request);
         break;
      case CMD_GET_IMAGE:
         sendImage(*request);
         break;
      case CMD_UPDATE_IMAGE:
         updateImage(*request);
         break;
      case CMD_DELETE_IMAGE:
         deleteImage(*request);
         break;
      case CMD_LIST_IMAGES:
         listImages(*request);
         break;
      case CMD_EXECUTE_SERVER_COMMAND:
         executeServerCommand(*request);
         break;
      case CMD_STOP_SERVER_COMMAND:
         stopServerCommand(*request);
         break;
      case CMD_LIST_SERVER_FILES:
         listServerFileStore(*request);
         break;
      case CMD_UPLOAD_FILE_TO_AGENT:
         uploadFileToAgent(*request);
         break;
      case CMD_UPLOAD_FILE:
         receiveFile(*request);
         break;
      case CMD_RENAME_FILE:
         renameFile(*request);
         break;
      case CMD_DELETE_FILE:
         deleteFile(*request);
         break;
      case CMD_OPEN_CONSOLE:
         openConsole(*request);
         break;
      case CMD_CLOSE_CONSOLE:
         closeConsole(*request);
         break;
      case CMD_ADM_REQUEST:
         processConsoleCommand(*request);
         break;
      case CMD_GET_VLANS:
         getVlans(*request);
         break;
      case CMD_GET_NETWORK_PATH:
         getNetworkPath(*request);
         break;
      case CMD_GET_L2_NETWORK_PATH:
         getL2NetworkPath(*request);
         break;
      case CMD_GET_NODE_COMPONENTS:
         getNodeComponents(*request);
         break;
      case CMD_GET_DEVICE_VIEW:
         getDeviceView(*request);
         break;
      case CMD_GET_NODE_SOFTWARE:
         getNodeSoftware(*request);
         break;
      case CMD_GET_NODE_HARDWARE:
         getNodeHardware(*request);
         break;
      case CMD_GET_WINPERF_OBJECTS:
         getWinPerfObjects(*request);
         break;
      case CMD_GET_USER_SESSIONS:
         getUserSessions(*request);
         break;
      case CMD_LIST_MAPPING_TABLES:
         listMappingTables(*request);
         break;
      case CMD_GET_MAPPING_TABLE:
         getMappingTable(*request);
         break;
      case CMD_UPDATE_MAPPING_TABLE:
         updateMappingTable(*request);
         break;
      case CMD_DELETE_MAPPING_TABLE:
         deleteMappingTable(*request);
         break;
      case CMD_LIST_DCI_RETENTION_POLICIES:
         listRetentionPolicies(*request);
         break;
      case CMD_UPDATE_DCI_RETENTION_POLICY:
         updateRetentionPolicy(*request);
         break;
      case CMD_DELETE_DCI_RETENTION_POLICY:
         deleteRetentionPolicy(*request);
         break;
      case CMD_GET_WIRELESS_STATIONS:
         getWirelessStations(*request);
         break;
      case CMD_GET_DHCP_SCOPES:
         getDhcpScopes(*request);
         break;
      case CMD_GET_DHCP_LEASES:
         getDhcpLeases(*request);
         break;
      case CMD_GET_SUMMARY_TABLES:
         getSummaryTables(*request);
         break;
      case CMD_GET_SUMMARY_TABLE_DETAILS:
         getSummaryTableDetails(*request);
         break;
      case CMD_MODIFY_SUMMARY_TABLE:
         modifySummaryTable(*request);
         break;
      case CMD_DELETE_SUMMARY_TABLE:
         deleteSummaryTable(*request);
         break;
      case CMD_QUERY_SUMMARY_TABLE:
         querySummaryTable(*request);
         break;
      case CMD_QUERY_ADHOC_SUMMARY_TABLE:
         queryAdHocSummaryTable(*request);
         break;
      case CMD_GET_SUBNET_ADDRESS_MAP:
         getSubnetAddressMap(*request);
         break;
      case CMD_GET_EFFECTIVE_RIGHTS:
         getEffectiveRights(*request);
         break;
      case CMD_GET_STATUS_EXPLANATION:
         getStatusExplanation(*request);
         break;
      case CMD_START_CONFIG_BACKUP_JOB:
         startDeviceConfigBackup(*request);
         break;
      case CMD_GET_LAST_CONFIG_BACKUP:
         getLastDeviceConfigBackup(*request);
         break;
      case CMD_GET_DEVICE_CONFIG_BACKUPS:
         getDeviceConfigBackups(*request);
         break;
      case CMD_GET_DEVICE_CONFIG_BACKUP:
         getDeviceConfigBackup(*request);
         break;
      case CMD_RESTORE_DEVICE_CONFIG:
         restoreDeviceConfig(*request);
         break;
      case CMD_GET_FOLDER_CONTENT:
      case CMD_GET_FOLDER_SIZE:
      case CMD_FILEMGR_COPY_FILE:
      case CMD_FILEMGR_CREATE_FOLDER:
      case CMD_FILEMGR_DELETE_FILE:
      case CMD_FILEMGR_GET_FILE_FINGERPRINT:
      case CMD_FILEMGR_MOVE_FILE:
      case CMD_FILEMGR_RENAME_FILE:
         fileManagerControl(request);
         break;
      case CMD_FILEMGR_UPLOAD:
         uploadUserFileToAgent(request);
         break;
      case CMD_GET_SWITCH_FDB:
         getSwitchForwardingDatabase(*request);
         break;
      case CMD_GET_LINK_LAYER_NEIGHBORS:
         getLinkLayerNeighbors(*request);
         break;
      case CMD_GET_ROUTING_TABLE:
         getRoutingTable(*request);
         break;
      case CMD_GET_ARP_CACHE:
         getArpCache(*request);
         break;
      case CMD_GET_LOC_HISTORY:
         getLocationHistory(*request);
         break;
      case CMD_TAKE_SCREENSHOT:
         getScreenshot(*request);
         break;
      case CMD_COMPILE_SCRIPT:
         compileScript(*request);
         break;
      case CMD_CLEAN_AGENT_DCI_CONF:
         cleanAgentDciConfiguration(*request);
         break;
      case CMD_RESYNC_AGENT_DCI_CONF:
         resyncAgentDciConfiguration(*request);
         break;
      case CMD_LIST_SCHEDULE_CALLBACKS:
         getSchedulerTaskHandlers(*request);
         break;
      case CMD_LIST_SCHEDULES:
         getScheduledTasks(*request);
         break;
      case CMD_ADD_SCHEDULE:
         addScheduledTask(*request);
         break;
      case CMD_UPDATE_SCHEDULE:
         updateScheduledTask(*request);
         break;
      case CMD_REMOVE_SCHEDULE:
         removeScheduledTask(*request);
         break;
      case CMD_GET_REPOSITORIES:
         getRepositories(*request);
         break;
      case CMD_ADD_REPOSITORY:
         addRepository(*request);
         break;
      case CMD_MODIFY_REPOSITORY:
         modifyRepository(*request);
         break;
      case CMD_DELETE_REPOSITORY:
         deleteRepository(*request);
         break;
      case CMD_GET_AGENT_TUNNELS:
         getAgentTunnels(*request);
         break;
      case CMD_BIND_AGENT_TUNNEL:
         bindAgentTunnel(*request);
         break;
      case CMD_UNBIND_AGENT_TUNNEL:
         unbindAgentTunnel(*request);
         break;
      case CMD_EXPAND_MACROS:
         expandMacros(*request);
         break;
      case CMD_SETUP_TCP_PROXY:
         setupTcpProxy(*request);
         break;
      case CMD_CLOSE_TCP_PROXY:
         closeTcpProxy(*request);
         break;
      case CMD_SETUP_SSH_TERMINAL:
         setupSshTerminal(*request);
         break;
      case CMD_RESIZE_SSH_CHANNEL:
         resizeSshTerminal(*request);
         break;
      case CMD_START_RT_DCI_READ:
         startRealTimeDciRead(*request);
         break;
      case CMD_STOP_RT_DCI_READ:
         stopRealTimeDciRead(*request);
         break;
      case CMD_GET_AGENT_POLICY_LIST:
         getPolicyList(*request);
         break;
      case CMD_GET_AGENT_POLICY:
         getPolicy(*request);
         break;
      case CMD_UPDATE_AGENT_POLICY:
         updatePolicy(*request);
         break;
      case CMD_DELETE_AGENT_POLICY:
         deletePolicy(*request);
         break;
      case CMD_GET_POLICY_FILE:
         getPolicyFile(*request);
         break;
      case CMD_GET_DEPENDENT_NODES:
         getDependentNodes(*request);
         break;
      case CMD_POLICY_EDITOR_CLOSED:
         onPolicyEditorClose(*request);
         break;
      case CMD_POLICY_FORCE_APPLY:
         forceApplyPolicy(*request);
         break;
      case CMD_GET_MATCHING_DCI:
         getMatchingDCI(*request);
         break;
      case CMD_GET_UA_NOTIFICATIONS:
         getUserAgentNotification(*request);
         break;
      case CMD_ADD_UA_NOTIFICATION:
         addUserAgentNotification(*request);
         break;
      case CMD_RECALL_UA_NOTIFICATION:
         recallUserAgentNotification(*request);
         break;
      case CMD_GET_NOTIFICATION_CHANNELS:
         getNotificationChannels(*request);
         break;
      case CMD_ADD_NOTIFICATION_CHANNEL:
         addNotificationChannel(*request);
         break;
      case CMD_UPDATE_NOTIFICATION_CHANNEL:
         updateNotificationChannel(*request);
         break;
      case CMD_DELETE_NOTIFICATION_CHANNEL:
         removeNotificationChannel(*request);
         break;
      case CMD_RENAME_NOTIFICATION_CHANNEL:
         renameNotificationChannel(*request);
         break;
      case CMD_CLEAR_NOTIFICATION_QUEUE:
         clearNotificationChannelQueue(*request);
         break;
      case CMD_GET_NOTIFICATION_DRIVERS:
         getNotificationDrivers(*request);
         break;
      case CMD_GET_EVENT_FORWARDERS:
         getEventForwarders(*request);
         break;
      case CMD_ADD_EVENT_FORWARDER:
         addEventForwarder(*request);
         break;
      case CMD_UPDATE_EVENT_FORWARDER:
         updateEventForwarder(*request);
         break;
      case CMD_DELETE_EVENT_FORWARDER:
         removeEventForwarder(*request);
         break;
      case CMD_RENAME_EVENT_FORWARDER:
         renameEventForwarder(*request);
         break;
      case CMD_GET_EVENT_FORWARDER_DRIVERS:
         getEventForwarderDrivers(*request);
         break;
      case CMD_GET_CHAT_BOTS:
         getChatBots(*request);
         break;
      case CMD_CREATE_CHAT_BOT:
         createChatBot(*request);
         break;
      case CMD_UPDATE_CHAT_BOT:
         updateChatBot(*request);
         break;
      case CMD_DELETE_CHAT_BOT:
         deleteChatBot(*request);
         break;
      case CMD_RENAME_CHAT_BOT:
         renameChatBot(*request);
         break;
      case CMD_GET_CHAT_BOT_DRIVERS:
         getChatBotDrivers(*request);
         break;
      case CMD_START_ACTIVE_DISCOVERY:
         startActiveDiscovery(*request);
         break;
      case CMD_SCAN_NETWORK_RANGE:
         scanNetworkRange(*request);
         break;
      case CMD_GET_PHYSICAL_LINKS:
         getPhysicalLinks(*request);
         break;
      case CMD_UPDATE_PHYSICAL_LINK:
         updatePhysicalLink(*request);
         break;
      case CMD_DELETE_PHYSICAL_LINK:
         deletePhysicalLink(*request);
         break;
      case CMD_GET_WEB_SERVICES:
         getWebServices(*request);
         break;
      case CMD_MODIFY_WEB_SERVICE:
         modifyWebService(*request);
         break;
      case CMD_DELETE_WEB_SERVICE:
         deleteWebService(*request);
         break;
      case CMD_WEB_SERVICE_CUSTOM_REQUEST:
         queryWebService(*request);
         break;
      case CMD_GET_NETCONF_QUERIES:
         getNetconfQueries(*request);
         break;
      case CMD_MODIFY_NETCONF_QUERY:
         modifyNetconfQuery(*request);
         break;
      case CMD_DELETE_NETCONF_QUERY:
         deleteNetconfQuery(*request);
         break;
      case CMD_GET_OBJECT_CATEGORIES:
         getObjectCategories(*request);
         break;
      case CMD_MODIFY_OBJECT_CATEGORY:
         modifyObjectCategory(*request);
         break;
      case CMD_DELETE_OBJECT_CATEGORY:
         deleteObjectCategory(*request);
         break;
      case CMD_GET_GEO_AREAS:
         getGeoAreas(*request);
         break;
      case CMD_MODIFY_GEO_AREA:
         modifyGeoArea(*request);
         break;
      case CMD_DELETE_GEO_AREA:
         deleteGeoArea(*request);
         break;
      case CMD_FIND_PROXY_FOR_NODE:
         findProxyForNode(*request);
         break;
      case CMD_GET_SCHEDULED_REPORTING_TASKS:
         getScheduledReportingTasks(*request);
         break;
      case CMD_GET_SSH_KEYS_LIST:
         getSshKeys(*request);
         break;
      case CMD_DELETE_SSH_KEY:
         deleteSshKey(*request);
         break;
      case CMD_UPDATE_SSH_KEYS:
         updateSshKey(*request);
         break;
      case CMD_GENERATE_SSH_KEYS:
         generateSshKey(*request);
         break;
      case CMD_2FA_PREPARE_CHALLENGE:
         prepare2FAChallenge(*request);
         break;
      case CMD_2FA_VALIDATE_RESPONSE:
         validate2FAResponse(*request);
         break;
      case CMD_2FA_GET_DRIVERS:
         get2FADrivers(*request);
         break;
      case CMD_2FA_GET_METHODS:
         get2FAMethods(*request);
         break;
      case CMD_2FA_MODIFY_METHOD:
         modify2FAMethod(*request);
         break;
      case CMD_2FA_RENAME_METHOD:
         rename2FAMethod(*request);
         break;
      case CMD_2FA_DELETE_METHOD:
         delete2FAMethod(*request);
         break;
      case CMD_2FA_GET_USER_BINDINGS:
         getUser2FABindings(*request);
         break;
      case CMD_2FA_MODIFY_USER_BINDING:
         modifyUser2FABinding(*request);
         break;
      case CMD_2FA_DELETE_USER_BINDING:
         deleteUser2FABinding(*request);
         break;
      case CMD_GET_BIZSVC_CHECK_LIST:
         getBusinessServiceCheckList(*request);
         break;
      case CMD_UPDATE_BIZSVC_CHECK:
         modifyBusinessServiceCheck(*request);
         break;
      case CMD_DELETE_BIZSVC_CHECK:
         deleteBusinessServiceCheck(*request);
         break;
      case CMD_GET_BUSINESS_SERVICE_UPTIME:
         getBusinessServiceUptime(*request);
         break;
      case CMD_GET_BUSINESS_SERVICE_TICKETS:
         getBusinessServiceTickets(*request);
         break;
      case CMD_SSH_COMMAND:
         executeSshCommand(*request);
         break;
      case CMD_FIND_DCI:
         findDci(*request);
         break;
      case CMD_EXPORT_DCI_DATA:
         exportDciData(*request);
         break;
      case CMD_GET_DCI_DATA_EXPORT_FILE:
         getDciDataExportFile(*request);
         break;
      case CMD_GET_DCI_DATA_EXPORT_METRICS:
         getDciDataExportMetrics(*request);
         break;
      case CMD_GET_EVENT_REFERENCES:
         getEventRefences(*request);
         break;
      case CMD_READ_MAINTENANCE_JOURNAL:
         readMaintenanceJournal(*request);
         break;
      case CMD_WRITE_MAINTENANCE_JOURNAL:
         writeMaintenanceJournal(*request);
         break;
      case CMD_UPDATE_MAINTENANCE_JOURNAL:
         updateMaintenanceJournal(*request);
         break;
      case CMD_CLONE_MAP:
         cloneNetworkMap(*request);
         break;
      case CMD_FIND_VENDOR_BY_MAC:
         findVendorByMac(*request);
         break;
      case CMD_GET_OSPF_DATA:
         getOspfData(*request);
         break;
      case CMD_GET_ASSET_MANAGEMENT_SCHEMA:
         getAssetManagementSchema(*request);
         break;
      case CMD_CREATE_ASSET_ATTRIBUTE:
         createAssetAttribute(*request);
         break;
      case CMD_UPDATE_ASSET_ATTRIBUTE:
         updateAssetAttribute(*request);
         break;
      case CMD_DELETE_ASSET_ATTRIBUTE:
         deleteAssetAttribute(*request);
         break;
      case CMD_SET_ASSET_PROPERTY:
         setAssetProperty(*request);
         break;
      case CMD_DELETE_ASSET_PROPERTY:
         deleteAssetProperty(*request);
         break;
      case CMD_LINK_ASSET:
         linkAsset(*request);
         break;
      case CMD_UNLINK_ASSET:
         unlinkAsset(*request);
         break;
      case CMD_MAP_ELEMENT_UPDATE:
         updateNetworkMapElementLocaiton(*request);
         break;
      case CMD_COMPILE_MIB_FILES:
         compileMibs(*request);
         break;
      case CMD_UPDATE_PEER_INTERFACE:
         updatePeerInterface(*request);
         break;
      case CMD_CLEAR_PEER_INTERFACE:
         clearPeerInterface(*request);
         break;
      case CMD_GET_SMCLP_PROPERTIES:
         getSmclpProperties(*request);
         break;
      case CMD_BACNET_GET_DEVICE_OBJECTS:
         getBACnetDeviceObjects(*request);
         break;
      case CMD_GET_DCI_SAMPLE_ATTRIBUTES:
         getDciSampleAttributes(*request);
         break;
      case CMD_GET_KPI_CATALOG:
      case CMD_GET_KPI_STATUS:
      case CMD_GET_KPI_DAILY_RECORDS:
      case CMD_DERIVE_KPI_WINDOW:
      case CMD_GET_KPI_GAP_MAP:
      case CMD_GET_KPI_CONFIGURATION:
      case CMD_SET_KPI_PROFILE_RECORD:
      case CMD_DELETE_KPI_PROFILE_RECORD:
      case CMD_SET_KPI_DECLARATION:
      case CMD_MODIFY_KPI_PROXY:
      case CMD_COMPUTE_KPI_DAYS:
      case CMD_RECOMPUTE_KPI_DAYS:
      case CMD_RESYNC_KPI_DCIS:
      case CMD_GET_KPI_LEDGER:
      case CMD_ADD_KPI_LEDGER_ENTRY:
      case CMD_SUPERSEDE_KPI_LEDGER_ENTRY:
      case CMD_GET_KPI_LEDGER_QUALIFICATION:
      case CMD_GET_KPI_SNAPSHOTS:
      case CMD_GET_KPI_SNAPSHOT:
      case CMD_FREEZE_KPI_SNAPSHOT:
         processKpiRequest(*request);
         break;
      case CMD_GET_INTERFACE_TRAFFIC_DCIS:
         getInterfaceTrafficDcis(*request);
         break;
      case CMD_LINK_NETWORK_MAP_NODES:
         autoConnectNetworkMapNodes(*request);
         break;
      case CMD_EPP_RECORD:
         processEventProcessingPolicyRecord(*request);
         break;
      case CMD_GET_EPP:
         getEventProcessingPolicy(*request);
         break;
      case CMD_SAVE_EPP:
         saveEventProcessingPolicy(*request);
         break;
      case CMD_CREATE_EPP_CHAIN:
         createEppChain(*request);
         break;
      case CMD_MODIFY_EPP_CHAIN:
         modifyEppChain(*request);
         break;
      case CMD_DELETE_EPP_CHAIN:
         deleteEppChain(*request);
         break;
      case CMD_GET_EPP_CHAIN_CALLERS:
         getEppChainCallers(*request);
         break;
      case CMD_EXPLAIN_EPP_RULE:
         explainEventProcessingPolicyRule(*request);
         break;
      case CMD_QUERY_AI_ASSISTANT:
         queryAiAssistant(*request);
         break;
      case CMD_CREATE_AI_ASSISTANT_CHAT:
         createAiAssistantChat(*request);
         break;
      case CMD_CLEAR_AI_ASSISTANT_CHAT:
         clearAiAssistantChat(*request);
         break;
      case CMD_DELETE_AI_ASSISTANT_CHAT:
         deleteAiAssistantChat(*request);
         break;
      case CMD_GET_AI_ASSISTANT_CHATS:
         getAiAssistantChats(*request);
         break;
      case CMD_GET_AI_ASSISTANT_CHAT_HISTORY:
         getAiAssistantChatHistory(*request);
         break;
      case CMD_UPDATE_AI_ASSISTANT_CHAT:
         updateAiAssistantChat(*request);
         break;
      case CMD_REQUEST_AI_ASSISTANT_COMMENT:
         requestAiAssistantComment(*request);
         break;
      case CMD_GET_AI_SKILLS_AND_TOOLS:
         getAiSkillsAndTools(*request);
         break;
      case CMD_MODIFY_AI_DISABLED_LIST:
         modifyAiDisabledList(*request);
         break;
      case CMD_GET_AI_TASKS:
         getAiTasks(*request);
         break;
      case CMD_DELETE_AI_TASK:
         deleteAiTask(*request);
         break;
      case CMD_ADD_AI_TASK:
         addAiTask(*request);
         break;
      case CMD_AI_ASSISTANT_RESPONSE:
         handleAiQuestionResponse(*request);
         break;
      case CMD_GET_AI_MESSAGES:
         getAIMessages(*request);
         break;
      case CMD_SET_AI_MESSAGE_STATUS:
         setAIMessageStatus(*request);
         break;
      case CMD_DELETE_AI_MESSAGE:
         deleteAIMessage(*request);
         break;
      case CMD_GET_AI_MEMORY:
         getAiMemory(*request);
         break;
      case CMD_MODIFY_AI_MEMORY_ENTRY:
         modifyAiMemoryEntry(*request);
         break;
      case CMD_DELETE_AI_MEMORY_ENTRY:
         deleteAiMemoryEntry(*request);
         break;
      case CMD_GET_AI_OPERATORS:
         getAiOperators(*request);
         break;
      case CMD_MODIFY_AI_OPERATOR:
         modifyAiOperator(*request);
         break;
      case CMD_DELETE_AI_OPERATOR:
         deleteAiOperator(*request);
         break;
      case CMD_RESET_AI_OPERATOR:
         resetAiOperator(*request);
         break;
      case CMD_SET_AI_OBSERVATION_STATE:
         setAiObservationState(*request);
         break;
      case CMD_GET_AI_OPERATOR_CHECKS:
         getAiOperatorChecks(*request);
         break;
      case CMD_MODIFY_AI_OPERATOR_CHECK:
         modifyAiOperatorCheck(*request);
         break;
      case CMD_DELETE_AI_OPERATOR_CHECK:
         deleteAiOperatorCheck(*request);
         break;
      case CMD_GET_AI_OPERATOR_INSTR_HISTORY:
         getAiOperatorInstructionsHistory(*request);
         break;
      case CMD_GET_CLOUD_CONNECTOR_NAMES:
         getCloudConnectorNames(*request);
         break;
      case CMD_GET_TRAFFIC_CONNECTORS:
         getTrafficConnectors(*request);
         break;
      case CMD_GET_TRAFFIC_METRIC_DEFS:
         getTrafficMetricDefinitions(*request);
         break;
      case CMD_QUERY_TRAFFIC_DATA:
         queryTrafficData(*request);
         break;
      case CMD_GET_CONNECTION_HISTORY:
         getConnectionHistory(*request);
         break;
      case CMD_RS_DEPLOY_REPORT_PACKAGE:
         uploadReportDefinition(*request);
         break;
      default:
         if ((code >> 8) == 0x11)
         {
            // Reporting Server range (0x1100 - 0x11FF)
            forwardToReportingServer(request);
         }
         else
         {
            // Pass message to loaded modules
            bool processedByModule = false;
            ENUMERATE_MODULES(pfClientCommandHandler)
            {
               int status = CURRENT_MODULE.pfClientCommandHandler(code, request, this);
               if (status != NXMOD_COMMAND_IGNORED)
               {
                  if (status == NXMOD_COMMAND_ACCEPTED_ASYNC)
                  {
                     request = nullptr;	// Prevent deletion
                  }
                  processedByModule = true;
                  break;   // Message was processed by the module
               }
            }
            if (!processedByModule)
            {
               NXCPMessage response(CMD_REQUEST_COMPLETED, request->getId());
               response.setField(VID_RCC, RCC_NOT_IMPLEMENTED);
               sendMessage(response);
            }
         }
         break;
   }
   delete request;
   decRefCount();
}

/**
 * Send message to client
 */
bool ClientSession::sendMessage(const NXCPMessage& msg)
{
   if (isTerminated())
      return false;

	NXCP_MESSAGE *rawMsg = msg.serialize(isCompressionEnabled());

   if ((nxlog_get_debug_level_tag_object(DEBUG_TAG, m_id) >= 6) && (msg.getCode() != CMD_ADM_MESSAGE))
   {
      TCHAR buffer[128];
      debugPrintf(6, _T("Sending%s message %s (%d bytes)"),
               (ntohs(rawMsg->flags) & MF_COMPRESSED) ? _T(" compressed") : _T(""), NXCPMessageCodeName(msg.getCode(), buffer), ntohl(rawMsg->size));
      if (nxlog_get_debug_level_tag_object(DEBUG_TAG, m_id) >= 8)
      {
         String msgDump = NXCPMessage::dump(rawMsg, NXCP_VERSION);
         debugPrintf(8, _T("Message dump:\n%s"), (const TCHAR *)msgDump);
      }
   }

   bool result;
   shared_ptr<NXCPEncryptionContext> encryptionContext = getEncryptionContext();
   if (encryptionContext != nullptr)
   {
      NXCP_ENCRYPTED_MESSAGE *enMsg = encryptionContext->encryptMessage(rawMsg);
      if (enMsg != nullptr)
      {
         result = (SendEx(m_socket, (char *)enMsg, ntohl(enMsg->size), 0, &m_mutexSocketWrite) == (int)ntohl(enMsg->size));
         MemFree(enMsg);
      }
      else
      {
         result = false;
      }
   }
   else
   {
      result = (SendEx(m_socket, (const char *)rawMsg, ntohl(rawMsg->size), 0, &m_mutexSocketWrite) == (int)ntohl(rawMsg->size));
   }
   MemFree(rawMsg);

   if (!result)
   {
      InterlockedOr(&m_flags, CSF_TERMINATE_REQUESTED);
      m_socketPoller->poller.cancel(m_socket);
   }
   return result;
}

/**
 * Send raw message to client
 */
void ClientSession::sendRawMessage(NXCP_MESSAGE *msg)
{
   if (isTerminated())
      return;

   uint16_t code = htons(msg->code);
   if ((code != CMD_ADM_MESSAGE) && (nxlog_get_debug_level_tag_object(DEBUG_TAG, m_id) >= 6))
   {
      TCHAR buffer[128];
	   debugPrintf(6, _T("Sending%s message %s (%d bytes)"),
	            (ntohs(msg->flags) & MF_COMPRESSED) ? _T(" compressed") : _T(""), NXCPMessageCodeName(ntohs(msg->code), buffer), ntohl(msg->size));
      if (nxlog_get_debug_level_tag_object(DEBUG_TAG, m_id) >= 8)
      {
         String msgDump = NXCPMessage::dump(msg, NXCP_VERSION);
         debugPrintf(8, _T("Message dump:\n%s"), (const TCHAR *)msgDump);
      }
   }

   bool result;
   shared_ptr<NXCPEncryptionContext> encryptionContext = getEncryptionContext();
   if (encryptionContext != nullptr)
   {
      NXCP_ENCRYPTED_MESSAGE *emsg = encryptionContext->encryptMessage(msg);
      if (emsg != nullptr)
      {
         result = (SendEx(m_socket, (char *)emsg, ntohl(emsg->size), 0, &m_mutexSocketWrite) == (int)ntohl(emsg->size));
         MemFree(emsg);
      }
      else
      {
         result = false;
      }
   }
   else
   {
      result = (SendEx(m_socket, (const char *)msg, ntohl(msg->size), 0, &m_mutexSocketWrite) == (int)ntohl(msg->size));
   }

   if (!result)
   {
      InterlockedOr(&m_flags, CSF_TERMINATE_REQUESTED);
      m_socketPoller->poller.cancel(m_socket);
   }
}

/**
 * Send raw message to client and delete message after sending
 */
void ClientSession::sendRawMessageAndDelete(NXCP_MESSAGE *msg)
{
   sendRawMessage(msg);
   MemFree(msg);
   decRefCount();
}

/**
 * Send raw message in background and delete after sending
 */
void ClientSession::postRawMessageAndDelete(NXCP_MESSAGE *msg)
{
   TCHAR key[32];
   _sntprintf(key, 32, _T("POST/%u"), m_id);
   incRefCount();
   ThreadPoolExecuteSerialized(g_clientThreadPool, key, this, &ClientSession::sendRawMessageAndDelete, msg);
}

/**
 * Send file to client
 */
bool ClientSession::sendFile(const TCHAR *file, uint32_t requestId, off64_t offset, bool allowCompression)
{
   return !isTerminated() ? SendFileOverNXCP(m_socket, requestId, file, getEncryptionContext().get(),
            offset, nullptr, nullptr, &m_mutexSocketWrite, isCompressionEnabled() && allowCompression ? NXCP_STREAM_COMPRESSION_DEFLATE : NXCP_STREAM_COMPRESSION_NONE) : false;
}

/**
 * Send in-memory stream to client over NXCP file transfer
 */
bool ClientSession::sendFile(std::istream &stream, uint32_t requestId, bool allowCompression)
{
   return !isTerminated() ? SendFileOverNXCP(m_socket, requestId, &stream, getEncryptionContext().get(),
            0, nullptr, nullptr, &m_mutexSocketWrite, isCompressionEnabled() && allowCompression ? NXCP_STREAM_COMPRESSION_DEFLATE : NXCP_STREAM_COMPRESSION_NONE) : false;
}

/**
 * Send server information to client
 */
void ClientSession::sendServerInfo(const NXCPMessage& request)
{
   static uint32_t protocolVersions[] = {
      CLIENT_PROTOCOL_VERSION_BASE,
      CLIENT_PROTOCOL_VERSION_ALARMS,
      CLIENT_PROTOCOL_VERSION_PUSH,
      CLIENT_PROTOCOL_VERSION_TRAP,
      CLIENT_PROTOCOL_VERSION_MOBILE,
      CLIENT_PROTOCOL_VERSION_FULL,
      CLIENT_PROTOCOL_VERSION_TCPPROXY,
      CLIENT_PROTOCOL_VERSION_SCHEDULER
   };
	wchar_t szBuffer[MAX_CONFIG_VALUE_LENGTH];
	String strURL;

   NXCPMessage msg(CMD_REQUEST_COMPLETED, request.getId());

   // Generate challenge for certificate authentication
   RAND_bytes(m_challenge, CLIENT_CHALLENGE_SIZE);

   // Fill message with server info
   msg.setField(VID_RCC, RCC_SUCCESS);
   msg.setField(VID_SERVER_VERSION, NETXMS_VERSION_STRING);
   msg.setField(VID_SERVER_BUILD, NETXMS_BUILD_TAG);
   msg.setField(VID_SERVER_ID, g_serverId);
   msg.setField(VID_PROTOCOL_VERSION, static_cast<uint32_t>(CLIENT_PROTOCOL_VERSION_BASE));
   msg.setFieldFromInt32Array(VID_PROTOCOL_VERSION_EX, sizeof(protocolVersions) / sizeof(uint32_t), protocolVersions);
   msg.setField(VID_CHALLENGE, m_challenge, CLIENT_CHALLENGE_SIZE);
   msg.setField(VID_TIMESTAMP, (UINT32)time(nullptr));

   GetSystemTimeZone(szBuffer, sizeof(szBuffer) / sizeof(wchar_t));
   msg.setField(VID_TIMEZONE, szBuffer);
   debugPrintf(2, _T("Server time zone: %s"), szBuffer);

   ConfigReadStr(_T("Client.TileServerURL"), szBuffer, MAX_CONFIG_VALUE_LENGTH, _T("https://tile.netxms.org/osm/"));
   msg.setField(VID_TILE_SERVER_URL, szBuffer);

   ConfigReadStr(_T("Client.DefaultConsoleDateFormat"), szBuffer, MAX_CONFIG_VALUE_LENGTH, _T("dd.MM.yyyy"));
   msg.setField(VID_DATE_FORMAT, szBuffer);

   ConfigReadStr(_T("Client.DefaultConsoleTimeFormat"), szBuffer, MAX_CONFIG_VALUE_LENGTH, _T("HH:mm:ss"));
   msg.setField(VID_TIME_FORMAT, szBuffer);

   ConfigReadStr(_T("Client.DefaultConsoleShortTimeFormat"), szBuffer, MAX_CONFIG_VALUE_LENGTH, _T("HH:mm"));
   msg.setField(VID_SHORT_TIME_FORMAT, szBuffer);

   FillComponentsMessage(&msg);

   sendMessage(msg);
}

/**
 * Authenticate user by password
 */
uint32_t ClientSession::authenticateUserByPassword(const NXCPMessage& request, LoginInfo *loginInfo)
{
   request.getFieldAsString(VID_LOGIN_NAME, loginInfo->loginName, MAX_USER_NAME);
   char password[1024];
   request.getFieldAsUtf8String(VID_PASSWORD, password, 256);
   uint32_t rcc = AuthenticateUser(loginInfo->loginName, password, 0, nullptr, nullptr, &m_userId, &m_systemAccessRights, &loginInfo->changePassword,
         &loginInfo->intruderLockout, &loginInfo->closeOtherSessions, false, &loginInfo->graceLogins, &loginInfo->radiusChallenge);
   if (rcc == RCC_RADIUS_ACCESS_CHALLENGE)
   {
      loginInfo->radiusChallengeActive = true;
      debugPrintf(4, _T("RADIUS Access-Challenge received for user %s (reply-message: \"%hs\")"),
            loginInfo->loginName, loginInfo->radiusChallenge.replyMessage);
   }
   SecureZeroMemory(password, sizeof(password));
   return rcc;
}

/**
 * Authenticate user by certificate
 */
uint32_t ClientSession::authenticateUserByCertificate(const NXCPMessage& request, LoginInfo *loginInfo)
{
   uint32_t rcc;
   request.getFieldAsString(VID_LOGIN_NAME, loginInfo->loginName, MAX_USER_NAME);
   X509 *pCert = CertificateFromLoginMessage(request);
   if (pCert != nullptr)
   {
      size_t sigLen;
      const BYTE *signature = request.getBinaryFieldPtr(VID_SIGNATURE, &sigLen);
      if (signature != nullptr)
      {
         rcc = AuthenticateUser(loginInfo->loginName, reinterpret_cast<const char*>(signature), sigLen,
               pCert, m_challenge, &m_userId, &m_systemAccessRights, &loginInfo->changePassword, &loginInfo->intruderLockout,
               &loginInfo->closeOtherSessions, false, &loginInfo->graceLogins);
      }
      else
      {
         rcc = RCC_INVALID_REQUEST;
      }
      X509_free(pCert);
   }
   else
   {
      rcc = RCC_BAD_CERTIFICATE;
   }

   // Challenge is valid for single login attempt
   RAND_bytes(m_challenge, CLIENT_CHALLENGE_SIZE);
   return rcc;
}

/**
 * Authenticate user by SSO ticket
 */
uint32_t ClientSession::authenticateUserBySSOTicket(const NXCPMessage& request, LoginInfo *loginInfo)
{
   uint32_t rcc;
   char ticket[1024];
   request.getFieldAsMBString(VID_PASSWORD, ticket, 1024);
   request.getFieldAsString(VID_LOGIN_NAME, loginInfo->loginName, MAX_USER_NAME);
   bool valid = CASAuthenticate(ticket, loginInfo->loginName);
   SecureZeroMemory(ticket, sizeof(ticket));
   if (valid)
   {
      debugPrintf(5, _T("SSO ticket is valid, login name %s"), loginInfo->loginName);
      rcc = AuthenticateUser(loginInfo->loginName, nullptr, 0, nullptr, nullptr, &m_userId, &m_systemAccessRights,
            &loginInfo->changePassword, &loginInfo->intruderLockout, &loginInfo->closeOtherSessions, true, &loginInfo->graceLogins);
   }
   else
   {
      debugPrintf(5, _T("SSO ticket is invalid"));
      rcc = RCC_ACCESS_DENIED;
   }
   return rcc;
}

/**
 * Authenticate user by token
 */
uint32_t ClientSession::authenticateUserByToken(const NXCPMessage& request, LoginInfo *loginInfo)
{
   TCHAR buffer[64];
   request.getFieldAsString(VID_LOGIN_NAME, buffer, 64);
   UserAuthenticationToken token = UserAuthenticationToken::parse(buffer);

   uint32_t rcc;
   if (!token.isNull())
   {
      uint32_t userId;
      AuthenticationTokenType tokenType = AuthenticationTokenType::EPHEMERAL;
      if (ConsumeAuthenticationToken(token, &userId, &tokenType))
      {
         if (tokenType == AuthenticationTokenType::SINGLE_USE)
            debugPrintf(5, L"Single-use authentication token consumed");

         if (ResolveUserId(userId, loginInfo->loginName) != nullptr)
         {
            debugPrintf(5, _T("Authentication token is valid, login name %s"), loginInfo->loginName);
            rcc = AuthenticateUser(loginInfo->loginName, nullptr, 0, nullptr, nullptr, &m_userId, &m_systemAccessRights,
                  &loginInfo->changePassword, &loginInfo->intruderLockout, &loginInfo->closeOtherSessions, true, &loginInfo->graceLogins);

            // Persistent and service tokens do not authenticate a person (public dashboards all log in as
            // "anonymous"), so such session never closes other sessions, including when it reconnects.
            // Single-use token is a handoff: only spending it does not close other sessions, and the session
            // is an ordinary one after that. Ephemeral token closes them, otherwise a session which missed
            // being closed by a new login would keep reconnecting next to it.
            loginInfo->keepOtherSessions = (tokenType == AuthenticationTokenType::PERSISTENT) || (tokenType == AuthenticationTokenType::SERVICE);
            if (loginInfo->keepOtherSessions || (tokenType == AuthenticationTokenType::SINGLE_USE))
               loginInfo->closeOtherSessions = false;
         }
         else
         {
            debugPrintf(5, _T("Provided authentication token is valid but associated login is not"));
            rcc = RCC_ACCESS_DENIED;
         }
      }
      else
      {
         debugPrintf(5, _T("Provided authentication token is invalid"));
         rcc = RCC_ACCESS_DENIED;
      }
   }
   else
   {
      debugPrintf(5, _T("Provided authentication token has invalid format"));
      rcc = RCC_ACCESS_DENIED;
   }
   return rcc;
}

/**
 * Parse version to int
 */
static uint32_t ParseVersionToInt(const TCHAR *version)
{
   uint32_t major = 0, minor = 0, release = 0, patch = 0;
   int numElements = _stscanf(version, _T("%d.%d.%d.%d"), &major, &minor, &release, &patch);
   if (numElements == 2 && _tcsstr(version, _T("-SNAPSHOT")) != nullptr)
   {
      release = 255;
   }
   return major << 24 | minor << 16 | release << 8 | patch;
}

/**
 * Authenticate client
 */
void ClientSession::login(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   // Client information (including client address supplied by web server) is accepted only before login
   if (isAuthenticated())
   {
      response.setField(VID_RCC, RCC_OUT_OF_STATE_REQUEST);
      sendMessage(response);
      return;
   }

   // Get client info string
   if (request.isFieldExist(VID_CLIENT_INFO))
   {
      TCHAR clientInfo[32], osInfo[32], libVersion[16];
      request.getFieldAsString(VID_CLIENT_INFO, clientInfo, 32);
      request.getFieldAsString(VID_OS_INFO, osInfo, 32);
      request.getFieldAsString(VID_LIBNXCL_VERSION, libVersion, 16);
      _sntprintf(m_clientInfo, 96, _T("%s (%s; libnxcl %s)"), clientInfo, osInfo, libVersion);

      TCHAR *versionString = ConfigReadStr(_T("Client.MinVersion"), _T(""));
      if (*versionString != 0)
      {
         uint32_t clientVersion = ParseVersionToInt(libVersion);
         uint32_t minimalVersion = ParseVersionToInt(versionString);
         if (clientVersion < minimalVersion)
         {
            response.setField(VID_VALUE, versionString);
            response.setField(VID_RCC, RCC_VERSION_MISMATCH);
            sendMessage(response);
            MemFree(versionString);
            return;
         }
      }
      MemFree(versionString);
   }

	m_clientType = request.getFieldAsUInt16(VID_CLIENT_TYPE);
	if ((m_clientType < 0) || (m_clientType > CLIENT_TYPE_APPLICATION))
		m_clientType = CLIENT_TYPE_DESKTOP;

   if ((m_clientType == CLIENT_TYPE_WEB) && (m_webServerAddress[0] == 0))
   {
      _tcscpy(m_webServerAddress, m_workstation);
      if (request.isFieldExist(VID_CLIENT_ADDRESS))
      {
         request.getFieldAsString(VID_CLIENT_ADDRESS, m_workstation, 64);
         debugPrintf(4, _T("Real web client address is %s"), m_workstation);
      }
   }

   if (request.isFieldExist(VID_LANGUAGE))
   {
      request.getFieldAsString(VID_LANGUAGE, m_language, 8);
   }

   uint32_t rcc;
   delete m_loginInfo;
   m_loginInfo = new LoginInfo();
   int authType = request.getFieldAsInt16(VID_AUTH_TYPE);
   debugPrintf(4, L"Selected authentication type is %d", authType);
   switch(authType)
   {
      case NETXMS_AUTH_TYPE_PASSWORD:
         rcc = authenticateUserByPassword(request, m_loginInfo);
         break;
      case NETXMS_AUTH_TYPE_CERTIFICATE:
         rcc = authenticateUserByCertificate(request, m_loginInfo);
         break;
      case NETXMS_AUTH_TYPE_SSO_TICKET:
         rcc = authenticateUserBySSOTicket(request, m_loginInfo);
         break;
      case NETXMS_AUTH_TYPE_TOKEN:
         rcc = authenticateUserByToken(request, m_loginInfo);
         break;
      default:
         rcc = RCC_UNSUPPORTED_AUTH_TYPE;
         break;
   }

   if (rcc == RCC_SUCCESS)
   {
      unique_ptr<StringList> methods = GetUserConfigured2FAMethods(m_userId);
      if (!methods->isEmpty())
      {
         // User has 2FA configured - existing flow
         size_t tokenSize;
         const BYTE *token = request.getBinaryFieldPtr(VID_TRUSTED_DEVICE_TOKEN, &tokenSize);
         if (Validate2FATrustedDeviceToken(token, tokenSize, m_userId))
         {
            debugPrintf(4, L"Two-factor authentication is not required (valid trusted device token provided)");
            rcc = finalizeLogin(request, &response);
         }
         else
         {
            debugPrintf(4, L"Two-factor authentication is required (%d methods available)", methods->size());
            rcc = RCC_NEED_2FA;
            methods->fillMessage(&response, VID_2FA_METHOD_LIST_BASE, VID_2FA_METHOD_COUNT);
            response.setField(VID_TRUSTED_DEVICES_ALLOWED, ConfigReadInt(L"Server.Security.2FA.TrustedDeviceTTL", 0) > 0);
         }
      }
      else if (Is2FAEnforcedForUser(m_userId))
      {
         // 2FA required but not configured - check grace logins
         int graceLogins = Get2FAGraceLogins(m_userId);
         if (graceLogins > 0)
         {
            debugPrintf(4, L"Two-factor authentication enforcement active but not configured, allowing grace login (%d remaining)", graceLogins - 1);
            rcc = finalizeLogin(request, &response);
            if (rcc == RCC_SUCCESS)
            {
               // Grace login is spent only by login that passed all checks
               Decrease2FAGraceLogins(m_userId);
               response.setField(VID_2FA_SETUP_REQUIRED, true);
               response.setField(VID_2FA_GRACE_LOGINS, static_cast<int32_t>(graceLogins - 1));
            }
         }
         else
         {
            debugPrintf(4, L"Two-factor authentication enforcement active, no 2FA configured, and no grace logins remaining - denying login");
            rcc = RCC_2FA_SETUP_MANDATORY;
         }
      }
      else
      {
         debugPrintf(4, L"Two-factor authentication is not required (not configured)");
         rcc = finalizeLogin(request, &response);
      }
   }
   else if (rcc == RCC_RADIUS_ACCESS_CHALLENGE)
   {
      // RADIUS Access-Challenge - pass Reply-Message as challenge text and the
      // configured 2FA token timeout to the client; client will collect the OTP
      // and submit it via CMD_2FA_VALIDATE_RESPONSE without going through the
      // method selection / prepare-challenge phase.
      response.setFieldFromUtf8String(VID_CHALLENGE, m_loginInfo->radiusChallenge.replyMessage);
      int32_t tokenTimeout = ConfigReadInt(L"Server.Security.2FA.TokenTimeout", 120);
      if (tokenTimeout > 0)
         response.setField(VID_TIMEOUT, static_cast<uint32_t>(tokenTimeout));
      debugPrintf(4, L"RADIUS Access-Challenge: presenting challenge to user (reply-message: \"%hs\")",
            m_loginInfo->radiusChallenge.replyMessage);
   }

   if ((rcc != RCC_SUCCESS) && (rcc != RCC_NEED_2FA) && (rcc != RCC_RADIUS_ACCESS_CHALLENGE))
   {
      writeAuditLog(AUDIT_SECURITY, false, 0, L"User \"%s\" login failed with error code %d (client info: %s)", m_loginInfo->loginName, rcc, getClientInfoForAudit().cstr());
      if (m_loginInfo->intruderLockout)
      {
         writeAuditLog(AUDIT_SECURITY, false, 0, L"User account \"%s\" temporary disabled due to excess count of failed authentication attempts", m_loginInfo->loginName);
      }
      m_userId = INVALID_INDEX;   // reset user ID to avoid incorrect count of logged in sessions for that user
   }
   if ((rcc != RCC_NEED_2FA) && (rcc != RCC_RADIUS_ACCESS_CHALLENGE))
      delete_and_null(m_loginInfo);
   response.setField(VID_RCC, rcc);

   sendMessage(response);
}

/**
 * Prepares 2FA challenge for user
 */
void ClientSession::prepare2FAChallenge(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   if (m_loginInfo != nullptr)
   {
      if (m_loginInfo->radiusChallengeActive)
      {
         // Client should respond directly with CMD_2FA_VALIDATE_RESPONSE after
         // receiving RCC_RADIUS_ACCESS_CHALLENGE - prepare-challenge is not part
         // of the RADIUS flow.
         response.setField(VID_RCC, RCC_OUT_OF_STATE_REQUEST);
      }
      else
      {
         TCHAR method[MAX_OBJECT_NAME];
         request.getFieldAsString(VID_2FA_METHOD, method, MAX_OBJECT_NAME);
         delete m_loginInfo->token;
         m_loginInfo->token = Prepare2FAChallenge(method, m_userId);
         if (m_loginInfo->token != nullptr)
         {
            response.setField(VID_CHALLENGE, m_loginInfo->token->getChallenge());
            response.setField(VID_QR_LABEL, m_loginInfo->token->getQRLabel());
            int32_t tokenTimeout = ConfigReadInt(_T("Server.Security.2FA.TokenTimeout"), 120);
            if (tokenTimeout > 0)
               response.setField(VID_TIMEOUT, static_cast<uint32_t>(tokenTimeout));
            response.setField(VID_RCC, RCC_SUCCESS);
         }
         else
         {
            response.setField(VID_RCC, RCC_FAILED_2FA_PREPARATION);
         }
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_OUT_OF_STATE_REQUEST);
   }
   sendMessage(response);
}

/**
 * Validating user 2FA response
 */
void ClientSession::validate2FAResponse(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   if (m_loginInfo != nullptr)
   {
      TCHAR userResponse[1024];
      request.getFieldAsString(VID_2FA_RESPONSE, userResponse, 1024);

      if (m_loginInfo->radiusChallengeActive)
      {
         // RADIUS Access-Challenge response: re-authenticate with RADIUS using State + OTP
         int radResult = RadiusChallengeResponse(m_loginInfo->loginName, userResponse, &m_loginInfo->radiusChallenge);
         if (radResult == RADIUS_RESULT_OK)
         {
            // Fetch effective system rights and re-check account status before finalizing.
            // (m_systemAccessRights is not set by the challenge path in AuthenticateUser.)
            uint32_t lookupRcc = RCC_SUCCESS;
            if (!ValidateUserId(m_userId, m_loginInfo->loginName, &m_systemAccessRights, &lookupRcc))
            {
               writeAuditLog(AUDIT_SECURITY, false, 0, _T("User \"%s\" RADIUS challenge-response succeeded but account validation failed with error code %d (client info: %s)"),
                     m_loginInfo->loginName, lookupRcc, getClientInfoForAudit().cstr());
               response.setField(VID_RCC, lookupRcc);
               m_userId = INVALID_INDEX;
            }
            else
            {
               m_loginInfo->closeOtherSessions = IsCloseOtherSessionsRequested(m_userId);
               uint32_t rcc = finalizeLogin(request, &response);
               response.setField(VID_RCC, rcc);
               if (rcc != RCC_SUCCESS)
               {
                  writeAuditLog(AUDIT_SECURITY, false, 0, _T("User \"%s\" RADIUS challenge-response succeeded but finalize login failed with error code %d (client info: %s)"),
                        m_loginInfo->loginName, rcc, getClientInfoForAudit().cstr());
               }
               else
               {
                  writeAuditLog(AUDIT_SECURITY, true, 0, _T("User \"%s\" successfully authenticated via RADIUS challenge-response (client info: %s)"),
                        m_loginInfo->loginName, getClientInfoForAudit().cstr());
               }
            }
         }
         else
         {
            const TCHAR *outcome = (radResult == RADIUS_RESULT_REJECT) ? _T("rejected by server") :
                  (radResult == RADIUS_RESULT_TIMEOUT) ? _T("timed out") : _T("failed");
            writeAuditLog(AUDIT_SECURITY, false, 0, _T("User \"%s\" RADIUS challenge-response %s (result=%d, client info: %s)"),
                  m_loginInfo->loginName, outcome, radResult, getClientInfoForAudit().cstr());
            if ((radResult == RADIUS_RESULT_REJECT) && RegisterAuthenticationFailure(m_userId))
               writeAuditLog(AUDIT_SECURITY, false, 0, L"User account \"%s\" temporary disabled due to excess count of failed authentication attempts", m_loginInfo->loginName);
            response.setField(VID_RCC, RCC_ACCESS_DENIED);
            m_userId = INVALID_INDEX;
         }
         delete_and_null(m_loginInfo);
      }
      else
      {
         BYTE *trustedDeviceToken = nullptr;
         size_t trustedDeviceTokenSize = 0;
         if (Validate2FAResponse(m_loginInfo->token, userResponse, m_userId, &trustedDeviceToken, &trustedDeviceTokenSize))
         {
            uint32_t rcc = finalizeLogin(request, &response);
            response.setField(VID_RCC, rcc);
            if ((rcc == RCC_SUCCESS) && (trustedDeviceToken != nullptr))
            {
               response.setField(VID_TRUSTED_DEVICE_TOKEN, trustedDeviceToken, trustedDeviceTokenSize);
            }
            if (rcc != RCC_SUCCESS)
            {
               writeAuditLog(AUDIT_SECURITY, false, 0, _T("User \"%s\" login failed after 2FA response validation with error code %d (client info: %s)"), m_loginInfo->loginName, rcc, getClientInfoForAudit().cstr());
               m_userId = INVALID_INDEX;
            }
            MemFree(trustedDeviceToken);
         }
         else
         {
            writeAuditLog(AUDIT_SECURITY, false, 0, _T("User \"%s\" 2FA response validation failed (client info: %s)"), m_loginInfo->loginName, getClientInfoForAudit().cstr());
            if (RegisterAuthenticationFailure(m_userId))
               writeAuditLog(AUDIT_SECURITY, false, 0, L"User account \"%s\" temporary disabled due to excess count of failed authentication attempts", m_loginInfo->loginName);
            response.setField(VID_RCC, RCC_FAILED_2FA_VALIDATION);
            m_userId = INVALID_INDEX;
         }
         delete_and_null(m_loginInfo);
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_OUT_OF_STATE_REQUEST);
   }
   sendMessage(response);
}

/**
 * Execute login hook script for user that passed authentication. Used for both NXCP and WebAPI logins.
 * Returns false if login should be denied.
 */
bool ExecuteLoginHook(GenericClientSession *session, uint32_t userId)
{
   bool allowed = true;
   ScriptVMHandle vm = CreateServerScriptVM(L"Hook::Login", shared_ptr<NetObj>());
   if (vm.isValid())
   {
      vm->setGlobalVariable("$session", vm->createValue(vm->createObject(&g_nxslClientSessionClass, session)));
      vm->setGlobalVariable("$user", GetUserDBObjectForNXSL(userId, vm));
      if (vm->run())
      {
         NXSL_Value *result = vm->getResult();
         if (!result->isNull() && result->isFalse())
         {
            nxlog_debug_tag(DEBUG_TAG, 4, L"Login of user [%u] from %s blocked by hook script", userId, session->getWorkstation());
            allowed = false;
         }
      }
      else
      {
         nxlog_debug_tag(DEBUG_TAG, 4, L"Login hook script execution error (%s)", vm->getErrorText());
         ReportScriptError(SCRIPT_CONTEXT_LOGIN, nullptr, 0, vm->getErrorText(), L"Hook::Login");
      }
      vm.destroy();
   }
   else
   {
      nxlog_debug_tag(DEBUG_TAG, 6, L"Login hook script %s", (vm.failureReason() == ScriptVMFailureReason::SCRIPT_IS_EMPTY) ? L"is empty" : L"not found");
   }
   return allowed;
}

/**
 * Get client information for audit log records: client information string and, for web client sessions, address of web server
 * (client address of such sessions is reported by web server)
 */
String ClientSession::getClientInfoForAudit() const
{
   if (m_webServerAddress[0] == 0)
      return String(m_clientInfo);
   StringBuffer info(m_clientInfo);
   info.append(L"; web server: ");
   info.append(m_webServerAddress);
   return String(info);
}

/**
 * Finalize login
 */
uint32_t ClientSession::finalizeLogin(const NXCPMessage& request, NXCPMessage *response)
{
   uint32_t rcc = ExecuteLoginHook(this, m_userId) ? RCC_SUCCESS : RCC_ACCESS_DENIED;

   // Grace login is spent only by login that passed all checks
   if ((rcc == RCC_SUCCESS) && m_loginInfo->changePassword)
      rcc = SpendGraceLogin(m_userId, &m_loginInfo->graceLogins);

   if (rcc == RCC_SUCCESS)
   {
      InterlockedOr(&m_flags, CSF_AUTHENTICATED);
      _tcslcpy(m_loginName, m_loginInfo->loginName, MAX_USER_NAME);
      _sntprintf(m_sessionName, MAX_SESSION_NAME, _T("%s@%s"), m_loginName, m_workstation);
      m_loginTime = time(nullptr);
      response->setField(VID_USER_SYS_RIGHTS, m_systemAccessRights);
      response->setField(VID_USER_ID, m_userId);
      response->setField(VID_USER_NAME, m_loginName);
      response->setField(VID_SESSION_ID, (uint32_t)m_id);
      response->setField(VID_CHANGE_PASSWD_FLAG, m_loginInfo->changePassword);
      response->setField(VID_DBCONN_STATUS, (g_flags & AF_DB_CONNECTION_LOST) != 0);
      response->setField(VID_ZONING_ENABLED, (g_flags & AF_ENABLE_ZONING) != 0);
      response->setField(VID_POLLING_INTERVAL, (int32_t)DCObject::m_defaultPollingInterval);
      response->setField(VID_TEMPLATE_REMOVAL_GP, ConfigReadInt(L"DataCollection.TemplateRemovalGracePeriod", 0));
      response->setField(VID_ALARM_STATUS_FLOW_STATE, ConfigReadBoolean(L"Alarms.StrictStatusFlow", false));
      response->setField(VID_TIMED_ALARM_ACK_ENABLED, ConfigReadBoolean(L"Alarms.EnableTimedAck", true));
      response->setField(VID_DCI_AGGREGATION_ENABLED, ConfigReadBoolean(L"DataCollection.Aggregation.Enabled", false));
      response->setField(VID_VIEW_REFRESH_INTERVAL, (uint16_t)ConfigReadInt(L"Client.MinViewRefreshInterval", 300));
      response->setField(VID_HELPDESK_LINK_ACTIVE, (g_flags & AF_HELPDESK_LINK_ACTIVE) != 0);
      response->setField(VID_ALARM_LIST_DISP_LIMIT, ConfigReadULong(_T("Client.AlarmList.DisplayLimit"), 4096));
      response->setField(VID_GRACE_LOGINS, m_loginInfo->graceLogins);
      response->setField(VID_TCP_PROXY_CLIENT_CID, true);   // Client can assign channel ID
      response->setField(VID_UI_ACCESS_RULES, GetEffectiveUIAccessRules(m_userId));

      TCHAR buffer[1024];
      ConfigReadStr(_T("Objects.Maintenance.PredefinedPeriods"), buffer, 1024, _T("1h,8h,1d"));
      response->setField(VID_OBJ_MAINT_PREDEF_TIMES, buffer);

      ConfigReadStr(_T("Objects.ResponsibleUsers.AllowedTags"), buffer, 1024, _T(""));
      response->setField(VID_RESPONSIBLE_USER_TAGS, buffer);

      response->setField(VID_NETMAP_DEFAULT_WIDTH, ConfigReadULong(_T("Objects.NetworkMaps.DefaultWidth"), 1920));
      response->setField(VID_NETMAP_DEFAULT_HEIGHT, ConfigReadULong(_T("Objects.NetworkMaps.DefaultHeight"), 1080));

      GetClientConfigurationHints(response, m_userId);
      FillLicenseProblemsMessage(response);

      if (request.getFieldAsBoolean(VID_ENABLE_COMPRESSION))
      {
         debugPrintf(3, _T("Protocol level compression is supported by client"));
         InterlockedOr(&m_flags, CSF_COMPRESSION_ENABLED);
         response->setField(VID_ENABLE_COMPRESSION, true);
      }
      else
      {
         debugPrintf(3, _T("Protocol level compression is not supported by client"));
      }

      ConfigReadStr(_T("Server.Name"), buffer, 1024, _T(""));
      response->setField(VID_SERVER_NAME, buffer);

      ConfigReadStr(_T("Server.Color"), buffer, 1024, _T(""));
      response->setField(VID_SERVER_COLOR, buffer);

      ConfigReadStr(_T("Server.MessageOfTheDay"), buffer, 1024, _T(""));
      response->setField(VID_MESSAGE_OF_THE_DAY, buffer);

      response->setField(VID_AI_ASSISTANT_AVAILABLE, IsComponentRegistered(AI_ASSISTANT_COMPONENT));

      debugPrintf(3, _T("User %s authenticated (language=%s clientInfo=\"%s\")"), m_sessionName, m_language, m_clientInfo);
      writeAuditLog(AUDIT_SECURITY, true, 0, _T("User \"%s\" logged in (language: %s; client info: %s)"), m_loginInfo->loginName, m_language, getClientInfoForAudit().cstr());
      ResetAuthenticationFailures(m_userId);

      // Issue authentication token that client can use for re-login without re-authentication.
      // Absence of the token is not fatal for the session - client will have to re-authenticate.
      if (m_loginInfo->keepOtherSessions)
         InterlockedOr(&m_flags, CSF_KEEP_OTHER_SESSIONS);
      shared_ptr<AuthenticationTokenDescriptor> td = IssueAuthenticationToken(m_userId, 300,
            keepsOtherSessions() ? AuthenticationTokenType::SERVICE : AuthenticationTokenType::EPHEMERAL);
      if (td != nullptr)
      {
         response->setField(VID_AUTH_TOKEN, td->token.toString());
         td->wipeValue();
      }
      else
         debugPrintf(4, _T("Cannot issue reconnect authentication token for user [%u]"), m_userId);

      if (m_loginInfo->closeOtherSessions)
      {
         debugPrintf(5, _T("Closing other sessions for user %s"), m_loginName);
         CloseOtherSessions(m_userId, m_id);
      }
   }
   else
   {
      writeAuditLog(AUDIT_SECURITY, false, 0, _T("User \"%s\" login failed with error code %u (client info: %s)"), m_loginInfo->loginName, rcc, getClientInfoForAudit().cstr());
      if (m_loginInfo->intruderLockout)
      {
         writeAuditLog(AUDIT_SECURITY, false, 0, _T("User account \"%s\" temporary disabled due to excess count of failed authentication attempts"), m_loginInfo->loginName);
      }
      m_userId = INVALID_INDEX;   // reset user ID to avoid incorrect count of logged in sessions for that user
   }

   return rcc;
}

/**
 * Issue new authentication token
 */
void ClientSession::issueAuthToken(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   uint32_t userId = request.getFieldAsUInt32(VID_USER_ID);
   if (userId == 0)
      userId = m_userId;
   if ((userId == m_userId) || checkSystemAccessRights(SYSTEM_ACCESS_MANAGE_USERS))
   {
      bool persistent = request.getFieldAsBoolean(VID_PERSISTENT);
      bool singleUse = request.getFieldAsBoolean(VID_SINGLE_USE);
      uint32_t validityTime = request.getFieldAsUInt32(VID_VALIDITY_TIME);
      wchar_t *description = request.getFieldAsString(VID_DESCRIPTION);
      char scope[MAX_TOKEN_SCOPE_LENGTH];
      request.getFieldAsUtf8String(VID_AUTH_TOKEN_SCOPE, scope, sizeof(scope));

      uint32_t rcc;
      if (persistent && singleUse)
      {
         // Single-use tokens are kept in memory only and cannot be persistent
         debugPrintf(4, L"issueAuthToken: rejected request for user [%u] (single-use token cannot be persistent)", userId);
         rcc = RCC_INVALID_ARGUMENT;
      }
      else if (validityTime == 0)
      {
         // Token with zero validity time expires at the moment it is issued and can never authenticate
         debugPrintf(4, L"issueAuthToken: rejected request for user [%u] (validity time is zero)", userId);
         rcc = RCC_INVALID_ARGUMENT;
      }
      else if (persistent && (static_cast<int64_t>(time(nullptr)) + validityTime > MAX_PERSISTENT_TOKEN_EXPIRATION_TIME))
      {
         // Such token would be stored with truncated expiration time and become unusable after server restart
         debugPrintf(4, L"issueAuthToken: rejected request for user [%u] (persistent token expiration time is beyond 2038-01-19T03:14:07Z)", userId);
         rcc = RCC_INVALID_ARGUMENT;
      }
      else if ((description != nullptr) && (wcslen(description) >= MAX_TOKEN_DESCRIPTION_LENGTH))
      {
         // Description of a persistent token is stored in a fixed size database column, and an
         // oversized value would fail the INSERT, leaving a token that disappears on server restart.
         // Memory-only tokens hold the description in the descriptor until they expire, so the same
         // limit keeps a client from parking arbitrary amounts of data on the server.
         debugPrintf(4, L"issueAuthToken: rejected request for user [%u] (description is longer than %d characters)", userId, MAX_TOKEN_DESCRIPTION_LENGTH - 1);
         rcc = RCC_INVALID_ARGUMENT;
      }
      else if ((scope[0] != 0) && singleUse)
      {
         // Single-use token is spent by client login, which does not accept tokens restricted to a scope
         debugPrintf(4, L"issueAuthToken: rejected request for user [%u] (single-use token cannot be restricted to a scope)", userId);
         rcc = RCC_INVALID_ARGUMENT;
      }
      else if ((scope[0] != 0) && !IsAuthenticationTokenScopeRegistered(scope))
      {
         debugPrintf(4, L"issueAuthToken: rejected request for user [%u] (unknown scope \"%hs\")", userId, scope);
         rcc = RCC_INVALID_ARGUMENT;
      }
      else
      {
         AuthenticationTokenType type = persistent ? AuthenticationTokenType::PERSISTENT :
            (singleUse ? AuthenticationTokenType::SINGLE_USE :
               (((userId == m_userId) && keepsOtherSessions()) ? AuthenticationTokenType::SERVICE : AuthenticationTokenType::EPHEMERAL));
         shared_ptr<AuthenticationTokenDescriptor> token = IssueAuthenticationToken(userId, validityTime, type, CHECK_NULL_EX(description), 0, scope);
         if (token != nullptr)
         {
            // Clear-text value is returned here and nowhere else, and is dropped from the
            // descriptor as soon as it is copied into the response
            token->fillIssueResponse(&response, VID_ELEMENT_LIST_BASE);
            token->wipeValue();
            rcc = RCC_SUCCESS;

            const wchar_t *tokenTypeName = AuthenticationTokenTypeName(type);

            // Do not write audit log for ordinary tokens for current user (ephemeral, or service
            // if session was started with persistent or service token), because management
            // console request them often to implement reconnects.
            // Single-use tokens are handoff credentials and are always audited.
            if (userId != m_userId)
            {
               TCHAR buffer[MAX_USER_NAME];
               writeAuditLog(AUDIT_SECURITY, true, 0, L"Issued %s authentication token for user %s [%u] (description: %s, scope: %hs)",
                  tokenTypeName, ResolveUserId(userId, buffer, true), userId, CHECK_NULL_EX(description), (scope[0] != 0) ? scope : "none");
            }
            else if (persistent || singleUse || (scope[0] != 0))
            {
               writeAuditLog(AUDIT_SECURITY, true, 0, L"Issued %s authentication token for itself (description: %s, scope: %hs)",
                  tokenTypeName, CHECK_NULL_EX(description), (scope[0] != 0) ? scope : "none");
            }
         }
         else
         {
            // Token cannot be issued for a group or for an unknown user
            rcc = RCC_INVALID_USER_ID;
         }
      }
      MemFree(description);
      response.setField(VID_RCC, rcc);
   }
   else
   {
      TCHAR buffer[MAX_USER_NAME];
      writeAuditLog(AUDIT_SECURITY, false, 0, _T("Access denied on issuing authentication token for user %s [%u]"), ResolveUserId(userId, buffer, true), userId);
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }
   sendMessage(response);
}

/**
 * Revoke authentication token
 */
void ClientSession::revokeAuthToken(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   uint32_t tokenId = request.getFieldAsUInt32(VID_TOKEN_ID);
   // Pass user ID 0 if user has access to manage tokens for other users to avoid user access lookup inside RevokeAuthenticationToken
   uint32_t rcc = RevokeAuthenticationToken(tokenId, checkSystemAccessRights(SYSTEM_ACCESS_MANAGE_USERS) ? 0 : m_userId);
   if (rcc == RCC_SUCCESS)
   {
      writeAuditLog(AUDIT_SECURITY, true, 0, _T("Revoked authentication token [%u]"), tokenId);
   }
   else if (rcc == RCC_ACCESS_DENIED)
   {
      writeAuditLog(AUDIT_SECURITY, false, 0, _T("Access denied on revoking authentication token [%u]"), tokenId);
   }
   response.setField(VID_RCC, rcc);
   sendMessage(response);
}

/**
 * Get authentication tokens for user
 */
void ClientSession::getAuthTokens(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   uint32_t userId = request.getFieldAsUInt32(VID_USER_ID);
   if (userId == 0)
      userId = m_userId;
   if ((userId == m_userId) || checkSystemAccessRights(SYSTEM_ACCESS_MANAGE_USERS))
   {
      AuthenticationTokensToMessage(userId, &response);
      response.setField(VID_RCC, RCC_SUCCESS);
   }
   else
   {
      TCHAR buffer[MAX_USER_NAME];
      writeAuditLog(AUDIT_SECURITY, false, 0, _T("Access denied on reading list of authentication tokens for user %s [%u]"), ResolveUserId(userId, buffer, true), userId);
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }
   sendMessage(response);
}

/**
 * Get list of scopes authentication token can be restricted to
 */
void ClientSession::getAuthTokenScopes(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   GetAuthenticationTokenScopes().fillMessage(&response, VID_ELEMENT_LIST_BASE, VID_NUM_ELEMENTS);
   response.setField(VID_RCC, RCC_SUCCESS);
   sendMessage(response);
}

/**
 * Update system access rights for logged in user
 */
void ClientSession::updateSystemAccessRights()
{
   if (!isAuthenticated())
      return;

   uint64_t systemAccessRights = GetEffectiveSystemRights(m_userId);
   if (systemAccessRights != m_systemAccessRights)
   {
      debugPrintf(3, _T("System access rights updated (") UINT64X_FMT(_T("016")) _T(" -> ")  UINT64X_FMT(_T("016")) _T(")"), m_systemAccessRights, systemAccessRights);
      m_systemAccessRights = systemAccessRights;

      NXCPMessage msg(CMD_UPDATE_SYSTEM_ACCESS_RIGHTS, 0);
      msg.setField(VID_USER_SYS_RIGHTS, systemAccessRights);
      postMessage(msg);
   }
}

/**
 * Send alarm categories to client
*/
void ClientSession::getAlarmCategories(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   if (checkSystemAccessRights(SYSTEM_ACCESS_EPP))
   {
      GetAlarmCategories(&response);
      response.setField(VID_RCC, RCC_SUCCESS);
   }
   else
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }
   sendMessage(response);
}

/**
* Update alarm category
*/
void ClientSession::modifyAlarmCategory(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   if (checkSystemAccessRights(SYSTEM_ACCESS_EPP))
   {
      uint32_t id = 0;
      response.setField(VID_RCC, UpdateAlarmCategory(request, &id));
      response.setField(VID_CATEGORY_ID, id);
   }
   else
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }
   sendMessage(response);
}

/**
* Delete alarm category
*/
void ClientSession::deleteAlarmCategory(const NXCPMessage& request)
{
   NXCPMessage msg(CMD_REQUEST_COMPLETED, request.getId());
   if (checkSystemAccessRights(SYSTEM_ACCESS_EPP))
   {
      uint32_t categoryId = request.getFieldAsInt32(VID_CATEGORY_ID);
      if (!GetEventProcessingPolicy()->isCategoryInUse(categoryId))
      {
         msg.setField(VID_RCC, DeleteAlarmCategory(categoryId));
      }
      else
      {
         msg.setField(VID_RCC, RCC_CATEGORY_IN_USE);
      }
   }
   else
   {
      msg.setField(VID_RCC, RCC_ACCESS_DENIED);
   }
   sendMessage(&msg);
}

/**
 * Get configured event templates
 */
void ClientSession::getEventTemplates(const NXCPMessage& request)
{
   NXCPMessage msg(CMD_REQUEST_COMPLETED, request.getId());
   if (checkSystemAccessRights(SYSTEM_ACCESS_VIEW_EVENT_DB) || checkSystemAccessRights(SYSTEM_ACCESS_EDIT_EVENT_DB) || checkSystemAccessRights(SYSTEM_ACCESS_EPP))
   {
      if (!(g_flags & AF_DB_CONNECTION_LOST))
      {
         msg.setField(VID_RCC, RCC_SUCCESS);
         GetEventConfiguration(&msg);
      }
   }
   else
   {
      msg.setField(VID_RCC, RCC_ACCESS_DENIED);
   }
   sendMessage(msg);
}

/**
 * Update event template
 */
void ClientSession::modifyEventTemplate(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   // Check access rights
   if (checkSystemAccessRights(SYSTEM_ACCESS_EDIT_EVENT_DB))
   {
      json_t *oldValue, *newValue;
      uint32_t rcc = UpdateEventTemplate(request, &response, &oldValue, &newValue);
      if (rcc == RCC_SUCCESS)
      {
         TCHAR name[MAX_EVENT_NAME];
         request.getFieldAsString(VID_NAME, name, MAX_EVENT_NAME);
         writeAuditLogWithValues(AUDIT_SYSCFG, true, 0, oldValue, newValue, _T("Event template %s [%d] modified"), name, request.getFieldAsUInt32(VID_EVENT_CODE));
         json_decref(oldValue);
         json_decref(newValue);
      }
      response.setField(VID_RCC, rcc);
   }
   else
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
      TCHAR name[MAX_EVENT_NAME];
      request.getFieldAsString(VID_NAME, name, MAX_EVENT_NAME);
      writeAuditLog(AUDIT_SYSCFG, false, 0, _T("Access denied on modify event template %s [%u]"), name, request.getFieldAsUInt32(VID_EVENT_CODE));
   }

   sendMessage(response);
}

/**
 * Delete event template
 */
void ClientSession::deleteEventTemplate(const NXCPMessage& request)
{
   NXCPMessage msg(CMD_REQUEST_COMPLETED, request.getId());

   uint32_t eventCode = request.getFieldAsUInt32(VID_EVENT_CODE);

   // Check access rights
   if (checkSystemAccessRights(SYSTEM_ACCESS_EDIT_EVENT_DB) && (eventCode >= FIRST_USER_EVENT_ID))
   {
      uint32_t rcc = DeleteEventTemplate(eventCode);
      if (rcc == RCC_SUCCESS)
			writeAuditLog(AUDIT_SYSCFG, true, 0, _T("Event template [%u] deleted"), eventCode);

      msg.setField(VID_RCC, rcc);
   }
   else
   {
      msg.setField(VID_RCC, RCC_ACCESS_DENIED);
      writeAuditLog(AUDIT_SYSCFG, false, 0, _T("Access denied on delete event template [%u]"), eventCode);
   }

   sendMessage(msg);
}

/**
 * Mask credential fields in object message for users that may not see them.
 * Node credentials are visible only to users holding MODIFY or READ_CREDENTIALS access.
 */
static void MaskNodeCredentials(NXCPMessage *msg, const NetObj& object, uint64_t rights)
{
   if ((object.getObjectClass() != OBJECT_NODE) || (rights & (OBJECT_ACCESS_MODIFY | OBJECT_ACCESS_READ_CREDENTIALS)))
      return;

   static const wchar_t *mask = L"********";
   msg->setField(VID_SHARED_SECRET, mask);
   msg->setField(VID_SNMP_AUTH_OBJECT, mask);
   msg->setField(VID_SNMP_AUTH_PASSWORD, mask);
   msg->setField(VID_SNMP_PRIV_PASSWORD, mask);
   msg->setField(VID_SSH_PASSWORD, mask);
   msg->setField(VID_VNC_PASSWORD, mask);
   msg->setField(VID_SNMP_TRAP_AUTH_OBJECT, mask);
   msg->setField(VID_SNMP_TRAP_AUTH_PASSWORD, mask);
   msg->setField(VID_SNMP_TRAP_PRIV_PASSWORD, mask);

   int agentCount = msg->getFieldAsInt32(VID_SNMP_AGENT_COUNT);
   uint32_t fieldId = VID_SNMP_AGENT_LIST_BASE;
   for(int i = 0; i < agentCount; i++, fieldId += 10)
   {
      msg->setField(fieldId + 4, mask);
      msg->setField(fieldId + 5, mask);
      msg->setField(fieldId + 6, mask);
   }
}

/**
 * Send all objects to client
 */
void ClientSession::getObjects(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   response.setField(VID_RCC, RCC_SUCCESS);
   sendMessage(response);    // Send confirmation message
   response.deleteAllFields();

   // Set sync components flag
   bool syncNodeComponents = false;
   if (request.getFieldAsBoolean(VID_SYNC_NODE_COMPONENTS))
      syncNodeComponents = true;

   // Prepare message
   response.setCode(CMD_OBJECT);

   // Overlapping synchronizations share one handoff based on earliest outstanding start
   m_pendingObjectNotificationsLock.lock();
   m_activeObjectSyncs++;
   if (!m_objectSyncHandoffPending)
   {
      m_objectSyncAccessSequence = GetAccessChangeSequence();
      m_objectSyncHandoffPending = true;
   }
   m_pendingObjectNotificationsLock.unlock();

   // Send objects, one per message
   time_t baseTimeStamp = request.getFieldAsTime(VID_TIMESTAMP);
	unique_ptr<SharedObjectArray<NetObj>> objects = g_idxObjectById.getObjects(
	   [baseTimeStamp, this] (NetObj *object) -> bool
	   {
         return !object->isUnpublished() && !object->isDeleted() &&
                (object->getTimeStamp() >= baseTimeStamp) &&
                (object->checkAccessRights(m_userId, OBJECT_ACCESS_READ) || (object->getObjectClass() == OBJECT_ZONE));
	   });
	for(int i = 0; i < objects->size(); i++)
	{
      NetObj *object = objects->get(i);
	   if (!syncNodeComponents && (object->getObjectClass() == OBJECT_INTERFACE ||
	         object->getObjectClass() == OBJECT_VPNCONNECTOR || object->getObjectClass() == OBJECT_NETWORKSERVICE))
	   {
         continue;
	   }

      // Access may have been revoked after filtering
      NetObj::AccessSnapshot access = object->getAccessSnapshot(m_userId);
      bool readable = (access.rights & OBJECT_ACCESS_READ) != 0;
      if (!readable && (object->getObjectClass() != OBJECT_ZONE))
         continue;

      object->fillMessage(&response, m_userId, readable, access);
      MaskNodeCredentials(&response, *object, access.rights);
      sendMessage(response);
      response.deleteAllFields();
	}

   // Send end of list notification
   response.setCode(CMD_OBJECT_LIST_END);
   sendMessage(&response);

   InterlockedOr(&m_flags, CSF_OBJECT_SYNC_FINISHED);
   m_pendingObjectNotificationsLock.lock();
   m_activeObjectSyncs--;
   m_pendingObjectNotificationsLock.unlock();
   completeObjectSyncHandoff();
}

/**
 * Send selected objects to client
 */
void ClientSession::getSelectedObjects(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   uint32_t options = request.getFieldAsUInt16(VID_FLAGS);

   shared_ptr<NetObj> delegateObject;
   uint32_t delegateObjectId = request.getFieldAsUInt32(VID_MAP_ID);
   if ((delegateObjectId != 0) && (options & OBJECT_SYNC_ALLOW_PARTIAL))
   {
      delegateObject = FindObjectById(delegateObjectId);
      if (delegateObject == nullptr || !delegateObject->isDelegate())
      {
         response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
         sendMessage(response);
         return;
      }
      if (!delegateObject->checkAccessRights(m_userId, OBJECT_ACCESS_READ))
      {
         writeAuditLog(AUDIT_OBJECTS, false, delegateObjectId, _T("Access denied on reading map related objects"));
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
         sendMessage(response);
         return;
      }
   }

   response.setField(VID_RCC, RCC_SUCCESS);
   sendMessage(response);    // Send confirmation message
   response.deleteAllFields();

   time_t timestamp = request.getFieldAsTime(VID_TIMESTAMP);
	IntegerArray<uint32_t> objects;
	request.getFieldAsInt32Array(VID_OBJECT_LIST, &objects);

   // Prepare message
	response.setCode((options & OBJECT_SYNC_SEND_UPDATES) ? CMD_OBJECT_UPDATE : CMD_OBJECT);

   // Send objects, one per message
   for(int i = 0; i < objects.size(); i++)
	{
		shared_ptr<NetObj> object = FindObjectById(objects.get(i));
      if ((object != nullptr) && (object->getTimeStamp() >= timestamp) && !object->isUnpublished())
      {
         NetObj::AccessSnapshot access = object->getAccessSnapshot(m_userId);
         if (access.rights & OBJECT_ACCESS_READ)
         {
            object->fillMessage(&response, m_userId, true, access);
            MaskNodeCredentials(&response, *object, access.rights);
            sendMessage(response);
            response.deleteAllFields();
         }
         else if ((delegateObject != nullptr) && delegateObject->getAsDelegate()->containsObject(object) && (access.rights & OBJECT_ACCESS_DELEGATED_READ))
         {
            object->fillMessage(&response, m_userId, false, access);
            sendMessage(response);
            response.deleteAllFields();
         }
      }
	}

   InterlockedOr(&m_flags, CSF_OBJECT_SYNC_FINISHED);

	if (options & OBJECT_SYNC_DUAL_CONFIRM)
	{
		response.setCode(CMD_REQUEST_COMPLETED);
		response.setField(VID_RCC, RCC_SUCCESS);
      sendMessage(response);
	}
}

/**
 * Query object details
 */
void ClientSession::queryObjectDetails(const NXCPMessage& request)
{
   uint32_t requestId = request.getId();
   NXCPMessage response(CMD_REQUEST_COMPLETED, requestId);

   std::function<void(int)> progressCallback = request.getFieldAsBoolean(VID_REPORT_PROGRESS) ?
      [requestId, this] (int progress) -> void
      {
         NXCPMessage msg(CMD_PROGRESS_REPORT, requestId);
         msg.setField(VID_PROGRESS, progress);
         sendMessage(msg);
      } : std::function<void(int)>();

   NXCPMessage outputMsg(CMD_EXECUTE_SCRIPT_UPDATE, requestId);
   std::function<void(const TCHAR*)> outputCallback =
      [&outputMsg, this] (const TCHAR *text) -> void
      {
         outputMsg.setField(VID_MESSAGE, text);
         sendMessage(outputMsg);
      };

   // Context object is available to query script, so user should have read access to it
   uint32_t contextObjectId = request.getFieldAsUInt32(VID_CONTEXT_OBJECT_ID);
   if (contextObjectId != 0)
   {
      shared_ptr<NetObj> contextObject = FindObjectById(contextObjectId);
      if ((contextObject == nullptr) || !contextObject->checkAccessRights(m_userId, OBJECT_ACCESS_READ))
      {
         response.setField(VID_RCC, (contextObject == nullptr) ? RCC_INVALID_OBJECT_ID : RCC_ACCESS_DENIED);
         sendMessage(response);
         return;
      }
   }

   wchar_t *query = request.getFieldAsString(VID_QUERY);
   StringList fields(request, VID_FIELD_LIST_BASE, VID_FIELDS);
   StringList orderBy(request, VID_ORDER_FIELD_LIST_BASE, VID_ORDER_FIELDS);
   StringMap inputFields(request, VID_INPUT_FIELD_BASE, VID_INPUT_FIELD_COUNT);
   wchar_t errorMessage[1024];
   StringMap metadata;
   unique_ptr<ObjectArray<ObjectQueryResult>> objects = QueryObjects(query, request.getFieldAsUInt32(VID_ROOT), m_userId,
      errorMessage, 1024, progressCallback, request.getFieldAsBoolean(VID_READ_ALL_FIELDS), &fields, &orderBy, &inputFields,
      contextObjectId, request.getFieldAsUInt32(VID_RECORD_LIMIT), &metadata, outputCallback);

   outputMsg.setEndOfSequence();
   sendMessage(outputMsg);

   if (objects != nullptr)
   {
      Buffer<uint32_t, 1024> idList(objects->size());
      uint32_t fieldId = VID_ELEMENT_LIST_BASE;
      for(int i = 0; i < objects->size(); i++)
      {
         ObjectQueryResult *curr = objects->get(i);
         idList[i] = curr->object->getId();
         curr->values->fillMessage(&response, fieldId + 1, fieldId);
         fieldId += curr->values->size() * 2 + 1;
      }
      response.setFieldFromInt32Array(VID_OBJECT_LIST, objects->size(), idList);
      metadata.fillMessage(&response, VID_METADATA_BASE, VID_METADATA_SIZE);
   }
   else
   {
      response.setField(VID_RCC, RCC_NXSL_EXECUTION_ERROR);
      response.setField(VID_ERROR_TEXT, errorMessage);
   }
   MemFree(query);

   sendMessage(response);
}

/**
 * Get object queries
 */
void ClientSession::getObjectQueries(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   response.setField(VID_RCC, GetObjectQueries(&response));
   sendMessage(response);
}

/**
 * Create or modify object query
 */
void ClientSession::modifyObjectQuery(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   if (m_systemAccessRights & SYSTEM_ACCESS_MANAGE_OBJECT_QUERIES)
   {
      uint32_t queryId;
      uint32_t rcc = ModifyObjectQuery(request, &queryId);
      response.setField(VID_RCC, rcc);
      if (rcc == RCC_SUCCESS)
      {
         response.setField(VID_QUERY_ID, queryId);
         writeAuditLog(AUDIT_SYSCFG, true, 0, _T("Object query [%u] modified"), queryId);
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
      writeAuditLog(AUDIT_SYSCFG, false, 0, _T("Access denied on modify object query"));
   }
   sendMessage(response);
}

/**
 * Delete object query
 */
void ClientSession::deleteObjectQuery(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   if (m_systemAccessRights & SYSTEM_ACCESS_MANAGE_OBJECT_QUERIES)
   {
      uint32_t queryId = request.getFieldAsUInt32(VID_QUERY_ID);
      uint32_t rcc = DeleteObjectQuery(queryId);
      response.setField(VID_RCC, rcc);
      if (rcc == RCC_SUCCESS)
         writeAuditLog(AUDIT_SYSCFG, true, 0, _T("Object query [%u] deleted"), queryId);
   }
   else
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
      writeAuditLog(AUDIT_SYSCFG, false, 0, _T("Access denied on delete object query"));
   }
   sendMessage(response);
}

/**
 * Send all configuration variables to client
 */
void ClientSession::getConfigurationVariables(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   // Check user rights
   if (checkSystemAccessRights(SYSTEM_ACCESS_SERVER_CONFIG))
   {
      DB_HANDLE hdb = DBConnectionPoolAcquireConnection();

      // Retrieve configuration variables from database
      DB_RESULT hResult = DBSelect(hdb, _T("SELECT var_name,var_value,need_server_restart,data_type,description,default_value,units FROM config WHERE is_visible=1"));
      if (hResult != nullptr)
      {
         // Send events, one per message
         int count = DBGetNumRows(hResult);
         response.setField(VID_NUM_VARIABLES, static_cast<uint32_t>(count));
         uint32_t fieldId = VID_VARLIST_BASE;
         TCHAR buffer[MAX_CONFIG_VALUE_LENGTH];
         for(int i = 0; i < count; i++, fieldId += 10)
         {
            response.setField(fieldId, DBGetField(hResult, i, 0, buffer, MAX_DB_STRING));
            wchar_t dataType[2];
            DBGetField(hResult, i, 3, dataType, 2);
            DBGetField(hResult, i, 1, buffer, MAX_CONFIG_VALUE_LENGTH);
            if (dataType[0] == L'P')
               response.setField(fieldId + 1, (buffer[0] != 0) ? CONFIG_SECRET_PLACEHOLDER : L"");
            else
               response.setField(fieldId + 1, buffer);
            response.setField(fieldId + 2, static_cast<uint16_t>(DBGetFieldLong(hResult, i, 2)));
            response.setField(fieldId + 3, dataType);
            response.setField(fieldId + 4, DBGetField(hResult, i, 4, buffer, MAX_CONFIG_VALUE_LENGTH));
            response.setField(fieldId + 5, DBGetField(hResult, i, 5, buffer, MAX_CONFIG_VALUE_LENGTH));
            response.setField(fieldId + 6, DBGetField(hResult, i, 6, buffer, MAX_CONFIG_VALUE_LENGTH));
         }
         DBFreeResult(hResult);

         hResult = DBSelect(hdb, _T("SELECT var_name,var_value,var_description FROM config_values"));
         if (hResult != nullptr)
         {
            count = DBGetNumRows(hResult);
            response.setField(VID_NUM_VALUES, count);
            for(int i = 0; i < count; i++)
            {
               response.setField(fieldId++, DBGetField(hResult, i, 0, buffer, MAX_DB_STRING));
               response.setField(fieldId++, DBGetField(hResult, i, 1, buffer, MAX_CONFIG_VALUE_LENGTH));
               response.setField(fieldId++, DBGetField(hResult, i, 2, buffer, MAX_DB_STRING));
            }
            DBFreeResult(hResult);

            response.setField(VID_RCC, RCC_SUCCESS);
         }
         else
         {
            response.setField(VID_RCC, RCC_DB_FAILURE);
         }
      }
      else
      {
         response.setField(VID_RCC, RCC_DB_FAILURE);
      }
      DBConnectionPoolReleaseConnection(hdb);
   }
   else
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }

   sendMessage(response);
}

/**
 * Get public configuration variable by name
 */
void ClientSession::getPublicConfigurationVariable(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();

   DB_STATEMENT hStmt = DBPrepare(hdb, L"SELECT var_value FROM config WHERE var_name=? AND is_public='Y' AND data_type<>'P'");
   if (hStmt != nullptr)
   {
      wchar_t name[64];
      request.getFieldAsString(VID_NAME, name, 64);
      DBBind(hStmt, 1, DB_SQLTYPE_VARCHAR, name, DB_BIND_STATIC);

      DB_RESULT hResult = DBSelectPrepared(hStmt);
      if (hResult != nullptr)
      {
         if (DBGetNumRows(hResult) > 0)
         {
            wchar_t value[MAX_CONFIG_VALUE_LENGTH];
            response.setField(VID_VALUE, DBGetField(hResult, 0, 0, value, MAX_CONFIG_VALUE_LENGTH));
            response.setField(VID_RCC, RCC_SUCCESS);
         }
         else
         {
            response.setField(VID_RCC, RCC_UNKNOWN_CONFIG_VARIABLE);
         }
         DBFreeResult(hResult);
      }
      else
      {
         response.setField(VID_RCC, RCC_DB_FAILURE);
      }
      DBFreeStatement(hStmt);
   }
   else
   {
      response.setField(VID_RCC, RCC_DB_FAILURE);
   }

   DBConnectionPoolReleaseConnection(hdb);

   sendMessage(response);
}

/**
 * Set configuration variable's value
 */
void ClientSession::setConfigurationVariable(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   wchar_t name[MAX_OBJECT_NAME];
   request.getFieldAsString(VID_NAME, name, MAX_OBJECT_NAME);

   if (checkSystemAccessRights(SYSTEM_ACCESS_SERVER_CONFIG))
   {
      wchar_t oldValue[MAX_CONFIG_VALUE_LENGTH], newValue[MAX_CONFIG_VALUE_LENGTH];
      request.getFieldAsString(VID_VALUE, newValue, MAX_CONFIG_VALUE_LENGTH);
      uint32_t rcc = ValidateConfigVariableValue(name, newValue);
      if ((rcc == RCC_SUCCESS) && IsSecretConfigVariable(name))
      {
         // Placeholder sent back by client means that secret was not changed
         if (wcscmp(newValue, CONFIG_SECRET_PLACEHOLDER))
         {
            if (ConfigWriteStr(name, newValue, true))
               writeAuditLog(AUDIT_SYSCFG, true, 0, L"Secret server configuration variable \"%s\" changed", name);
            else
               rcc = RCC_DB_FAILURE;
         }
      }
      else if (rcc == RCC_SUCCESS)
      {
         ConfigReadStr(name, oldValue, MAX_CONFIG_VALUE_LENGTH, L"");
         if (ConfigWriteStr(name, newValue, true))
         {
            writeAuditLogWithValues(AUDIT_SYSCFG, true, 0, oldValue, newValue, 'T',
               L"Server configuration variable \"%s\" changed from \"%s\" to \"%s\"", name, oldValue, newValue);
         }
         else
         {
            rcc = RCC_DB_FAILURE;
         }
      }
      response.setField(VID_RCC, rcc);
   }
   else
   {
      writeAuditLog(AUDIT_SYSCFG, false, 0, L"Access denied on setting server configuration variable \"%s\"", name);
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }

   sendMessage(response);
}

/**
 * Set configuration variable's values to default
 */
void ClientSession::setDefaultConfigurationVariableValues(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   if (checkSystemAccessRights(SYSTEM_ACCESS_SERVER_CONFIG))
   {
      DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
      DB_STATEMENT stmt = DBPrepare(hdb, _T("SELECT default_value FROM config WHERE var_name=?"));
      if (stmt != nullptr)
      {
         int numVars = request.getFieldAsInt32(VID_NUM_VARIABLES);
         uint32_t fieldId = VID_VARLIST_BASE;
         wchar_t varName[64], defValue[MAX_CONFIG_VALUE_LENGTH];
         for(int i = 0; i < numVars; i++)
         {
            request.getFieldAsString(fieldId++, varName, 64);
            DBBind(stmt, 1, DB_SQLTYPE_VARCHAR, varName, DB_BIND_STATIC);

            DB_RESULT hResult = DBSelectPrepared(stmt);
            if (hResult == nullptr)
            {
               response.setField(VID_RCC, RCC_DB_FAILURE);
               break;
            }

            if (DBGetNumRows(hResult) == 0)
            {
               DBFreeResult(hResult);
               response.setField(VID_RCC, RCC_UNKNOWN_CONFIG_VARIABLE);
               break;
            }

            DBGetField(hResult, 0, 0, defValue, MAX_CONFIG_VALUE_LENGTH);
            DBFreeResult(hResult);

            if (ConfigWriteStr(varName, defValue, false))
            {
               response.setField(VID_RCC, RCC_SUCCESS);
               writeAuditLog(AUDIT_SYSCFG, true, 0, L"Server configuration variable %s reset to default value", varName);
            }
            else
            {
               response.setField(VID_RCC, RCC_DB_FAILURE);
               break;
            }
         }
         DBFreeStatement(stmt);
      }
      else
      {
         response.setField(VID_RCC, RCC_DB_FAILURE);
      }
      DBConnectionPoolReleaseConnection(hdb);
   }
   else
   {
      writeAuditLog(AUDIT_SYSCFG, false, 0, L"Access denied for setting server configuration variables to default");
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }
   sendMessage(response);
}

/**
 * Delete configuration variable
 */
void ClientSession::deleteConfigurationVariable(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   TCHAR name[MAX_OBJECT_NAME];
   request.getFieldAsString(VID_NAME, name, MAX_OBJECT_NAME);

   if (checkSystemAccessRights(SYSTEM_ACCESS_SERVER_CONFIG))
   {
      if (ConfigDelete(name))
		{
         response.setField(VID_RCC, RCC_SUCCESS);
			writeAuditLog(AUDIT_SYSCFG, true, 0, _T("Server configuration variable \"%s\" deleted"), name);
		}
      else
		{
         response.setField(VID_RCC, RCC_DB_FAILURE);
		}
   }
   else
   {
      writeAuditLog(AUDIT_SYSCFG, false, 0, _T("Access denied on delete server configuration variable \"%s\""), name);
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }

   sendMessage(response);
}

/**
 * Set configuration clob
 */
void ClientSession::setConfigCLOB(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   TCHAR name[MAX_OBJECT_NAME];
   request.getFieldAsString(VID_NAME, name, MAX_OBJECT_NAME);
	if (m_systemAccessRights & SYSTEM_ACCESS_SERVER_CONFIG)
	{
		TCHAR *newValue = request.getFieldAsString(VID_VALUE);
		if (newValue != nullptr)
		{
		   TCHAR *oldValue = ConfigReadCLOB(name, _T(""));
			if (ConfigWriteCLOB(name, newValue, TRUE))
			{
				response.setField(VID_RCC, RCC_SUCCESS);
				writeAuditLogWithValues(AUDIT_SYSCFG, true, 0, oldValue, newValue, 'T',
								            _T("Server configuration variable (long) \"%s\" changed"), name);
			}
			else
			{
				response.setField(VID_RCC, RCC_DB_FAILURE);
			}
			MemFree(oldValue);
			MemFree(newValue);
		}
		else
		{
			response.setField(VID_RCC, RCC_INVALID_REQUEST);
		}
	}
	else
	{
	   writeAuditLog(AUDIT_SYSCFG, false, 0, _T("Access denied on setting server configuration variable \"%s\""), name);
		response.setField(VID_RCC, RCC_ACCESS_DENIED);
	}

	sendMessage(response);
}

/**
 * Get value of configuration clob
 */
void ClientSession::getConfigCLOB(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

	if (m_systemAccessRights & SYSTEM_ACCESS_SERVER_CONFIG)
	{
	   TCHAR name[MAX_OBJECT_NAME];
      request.getFieldAsString(VID_NAME, name, MAX_OBJECT_NAME);
		TCHAR *value = ConfigReadCLOB(name, nullptr);
		if (value != nullptr)
		{
			response.setField(VID_VALUE, value);
			response.setField(VID_RCC, RCC_SUCCESS);
			MemFree(value);
		}
		else
		{
			response.setField(VID_RCC, RCC_UNKNOWN_VARIABLE);
		}
	}
	else
	{
		response.setField(VID_RCC, RCC_ACCESS_DENIED);
	}

	sendMessage(response);
}

/**
 * Force terminate session
 */
void ClientSession::terminate()
{
   NXCPMessage msg(CMD_NOTIFY, 0);
   msg.setField(VID_NOTIFICATION_CODE, NX_NOTIFY_SESSION_KILLED);
   if (sendMessage(msg))
   {
      InterlockedOr(&m_flags, CSF_TERMINATE_REQUESTED);
      m_socketPoller->poller.cancel(m_socket);
   }
}

/**
 * Handler for new events
 */
void ClientSession::onNewEvent(Event *pEvent)
{
   if (isAuthenticated() && isSubscribedTo(NXC_CHANNEL_EVENTS) && (m_systemAccessRights & SYSTEM_ACCESS_VIEW_EVENT_LOG))
   {
      shared_ptr<NetObj> object = FindObjectById(pEvent->getSourceId());
      // If can't find object - just send to all events, if object found send to thous who have rights
      if ((object == nullptr) || object->checkAccessRights(m_userId, OBJECT_ACCESS_READ))
      {
         NXCPMessage msg(CMD_EVENTLOG_RECORDS, 0);
         pEvent->prepareMessage(&msg);
         postMessage(&msg);
      }
   }
}

/**
 * Send pending object updates
 */
void ClientSession::sendObjectUpdates()
{
   if (isTerminated())
   {
      decRefCount();
      return;
   }

   uint32_t *idList = reinterpret_cast<uint32_t*>(alloca(m_objectNotificationBatchSize * sizeof(uint32_t)));
   bool *unverified = reinterpret_cast<bool*>(alloca(m_objectNotificationBatchSize * sizeof(bool)));
   size_t count = 0;

   m_pendingObjectNotificationsLock.lock();
   auto it = m_pendingObjectNotifications.begin();
   while(it.hasNext() && (count < m_objectNotificationBatchSize))
   {
      uint32_t id = *it.next();
      it.remove();
      unverified[count] = m_unverifiedObjectNotifications.contains(id);
      if (unverified[count])
         m_unverifiedObjectNotifications.remove(id);
      idList[count++] = id;
   }
   m_pendingObjectNotificationsLock.unlock();

   int64_t startTime = GetCurrentTimeMs();

   NXCPMessage response(CMD_OBJECT_UPDATE, 0);
   for(size_t i = 0; i < count; i++)
   {
      response.deleteAllFields();
      shared_ptr<NetObj> object = FindObjectById(idList[i]);
      NetObj::AccessSnapshot access{};
      if (object != nullptr)
         access = object->getAccessSnapshot(m_userId);
      // Zone objects are always visible (essential info sent even without read access).
      // Any other object the session can no longer read (e.g. after an ACL change) is
      // reported as removed so the client drops it from its cache. Objects queued without
      // known read access are not reported, as session's user may never have seen them.
      if ((object != nullptr) && !object->isDeleted() &&
          ((access.rights & OBJECT_ACCESS_READ) || (object->getObjectClass() == OBJECT_ZONE)))
      {
         // Zone objects might be scheduled for update without read access - in that case send essential info only
         object->fillMessage(&response, m_userId, (access.rights & OBJECT_ACCESS_READ) != 0, access);
         MaskNodeCredentials(&response, *object, access.rights);
      }
      else if (unverified[i])
      {
         continue;
      }
      else
      {
         response.setField(VID_OBJECT_ID, idList[i]);
         response.setField(VID_IS_DELETED, true);
      }
      sendMessage(response);
   }

   uint32_t elapsedTime = static_cast<uint32_t>(GetCurrentTimeMs() - startTime);
   if ((elapsedTime > 500) && ((m_objectNotificationBatchSize > 100) || (m_objectNotificationDelay < 1000)))
   {
      if (m_objectNotificationBatchSize > 100)
         m_objectNotificationBatchSize -= 100;
      if (m_objectNotificationDelay < 1000)
         m_objectNotificationDelay += 100;
      debugPrintf(4, _T("Object notification settings changed: batchSize=%u delay=%u"), static_cast<uint32_t>(m_objectNotificationBatchSize), m_objectNotificationDelay);
   }
   else if ((elapsedTime < 500) && ((m_objectNotificationBatchSize < 1000) || (m_objectNotificationDelay > 200)))
   {
      if (m_objectNotificationBatchSize < 1000)
         m_objectNotificationBatchSize += 1000;
      if (m_objectNotificationDelay > 200)
         m_objectNotificationDelay -= 100;
      debugPrintf(4, _T("Object notification settings changed: batchSize=%u delay=%u"), static_cast<uint32_t>(m_objectNotificationBatchSize), m_objectNotificationDelay);
   }

   if (count == m_objectNotificationBatchSize)
   {
      if ((getFlags() & CSF_OBJECTS_OUT_OF_SYNC) == 0)
      {
         InterlockedOr(&m_flags, CSF_OBJECTS_OUT_OF_SYNC);
         notify(NX_NOTIFY_OBJECTS_OUT_OF_SYNC);
         debugPrintf(4, _T("Objects out of sync flag set"));
      }
   }
   else
   {
      if ((getFlags() & CSF_OBJECTS_OUT_OF_SYNC) != 0)
      {
         InterlockedAnd(&m_flags, ~CSF_OBJECTS_OUT_OF_SYNC);
         notify(NX_NOTIFY_OBJECTS_IN_SYNC);
         debugPrintf(4, _T("Objects out of sync flag cleared"));
      }
   }

   m_pendingObjectNotificationsLock.lock();
   if ((m_pendingObjectNotifications.size() > 0) && !isTerminated())
   {
      ThreadPoolScheduleRelative(g_clientThreadPool, m_objectNotificationDelay, this, &ClientSession::sendObjectUpdates);
   }
   else
   {
      m_objectNotificationScheduled = false;
      decRefCount();
   }
   m_pendingObjectNotificationsLock.unlock();
}

/**
 * Schedule sending of pending object updates. Pending notifications lock must be held by caller.
 */
void ClientSession::scheduleObjectUpdatesLocked()
{
   if (!m_objectNotificationScheduled)
   {
      m_objectNotificationScheduled = true;
      incRefCount();
      ThreadPoolScheduleRelative(g_clientThreadPool, m_objectNotificationDelay, this, &ClientSession::sendObjectUpdates);
   }
}

/**
 * After full object synchronization has finished and client has subscribed to object changes, queue objects
 * with access changes made since synchronization start. Rights sent with synchronized copies of these objects may be
 * outdated, and changes made before subscription or during synchronization were not delivered or could be overtaken.
 */
void ClientSession::completeObjectSyncHandoff()
{
   m_pendingObjectNotificationsLock.lock();
   bool ready = m_objectSyncHandoffPending && (m_activeObjectSyncs == 0) && isSubscribedTo(NXC_CHANNEL_OBJECTS);
   if (ready)
      m_objectSyncHandoffPending = false;
   uint64_t sequence = m_objectSyncAccessSequence;
   m_pendingObjectNotificationsLock.unlock();
   if (!ready || (GetAccessChangeSequence() == sequence))
      return;

   SharedObjectArray<NetObj> objects(0, 64);
   g_idxObjectById.getObjects(&objects,
      [sequence] (NetObj *object) -> bool
      {
         return object->getAccessChangeSequence() > sequence;
      });
   if (objects.isEmpty())
      return;

   debugPrintf(5, L"%d object(s) with access changes during object synchronization queued for update", objects.size());
   m_pendingObjectNotificationsLock.lock();
   for(int i = 0; i < objects.size(); i++)
   {
      uint32_t id = objects.get(i)->getId();
      m_pendingObjectNotifications.put(id);
      m_unverifiedObjectNotifications.remove(id);
   }
   scheduleObjectUpdatesLocked();
   m_pendingObjectNotificationsLock.unlock();
}

/**
 * Handler for object changes
 */
void ClientSession::onObjectChange(const shared_ptr<NetObj>& object, bool accessChange)
{
   if (((getFlags() & (CSF_AUTHENTICATED | CSF_OBJECT_SYNC_FINISHED | CSF_TERMINATED | CSF_TERMINATE_REQUESTED)) != (CSF_AUTHENTICATED | CSF_OBJECT_SYNC_FINISHED)) ||
       !isSubscribedTo(NXC_CHANNEL_OBJECTS))
      return;

   // For access rights changes the object is queued unconditionally so that a session
   // losing read access can be notified to remove the object from its cache. The actual
   // full-object-vs-removal decision is made at send time in sendObjectUpdates().
   // This is called with object locks held, so read access is checked here only if it is known
   // without reading the parent list; objects with unknown access are queued as unverified.
   bool verified = true;
   if (!accessChange && !object->isDeleted() && (object->getObjectClass() != OBJECT_ZONE))
   {
      uint64_t rights;
      if (object->getKnownUserRights(m_userId, &rights))
      {
         if ((rights & OBJECT_ACCESS_READ) == 0)
            return;
      }
      else
      {
         verified = false;
      }
   }

   uint32_t id = object->getId();
   m_pendingObjectNotificationsLock.lock();
   if (verified)
   {
      m_pendingObjectNotifications.put(id);
      m_unverifiedObjectNotifications.remove(id);
   }
   else if (!m_pendingObjectNotifications.contains(id))
   {
      m_pendingObjectNotifications.put(id);
      m_unverifiedObjectNotifications.put(id);
   }
   scheduleObjectUpdatesLocked();
   m_pendingObjectNotificationsLock.unlock();
}

/**
 * Send notification message to server
 */
void ClientSession::notify(uint32_t code, uint32_t data)
{
   NXCPMessage msg(CMD_NOTIFY, 0);
   msg.setField(VID_NOTIFICATION_CODE, code);
   msg.setField(VID_NOTIFICATION_DATA, data);
   postMessage(msg);
}

/**
 * Set information about conflicting nodes to VID_VALUE field
 */
static void SetNodesConflictString(NXCPMessage *msg, int32_t zoneUIN, const InetAddress& ipAddr)
{
   if (!ipAddr.isValid())
      return;

   shared_ptr<NetObj> conflictingObject = FindNodeByIP(zoneUIN, ipAddr);
   if (conflictingObject == nullptr)
      conflictingObject = FindSubnetByIP(zoneUIN, ipAddr);
   if (conflictingObject == nullptr)
      conflictingObject = FindAccessPointByIP(zoneUIN, ipAddr);
   msg->setField(VID_VALUE, (conflictingObject != nullptr) ? conflictingObject->getName() : L"");
}

/**
 * Modify object
 */
void ClientSession::modifyObject(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   uint32_t rcc = RCC_SUCCESS;
   uint32_t objectId = request.getFieldAsUInt32(VID_OBJECT_ID);
   shared_ptr<NetObj> object = FindObjectById(objectId);
   if (object != nullptr)
   {
      if (object->checkAccessRights(m_userId, OBJECT_ACCESS_MODIFY))
      {
         json_t *oldValue = object->toJson(OBJECT_JSON_SERVER_SIDE_ATTRIBUTES);

         // If user attempts to change object's ACL, check
         // if he has OBJECT_ACCESS_ACL permission
         if (request.isFieldExist(VID_ACL_SIZE))
            if (!object->checkAccessRights(m_userId, OBJECT_ACCESS_ACL))
            {
               debugPrintf(6, L"User %u does not have access control rights on object \"%s\" [%u]", m_userId, object->getName(), object->getId());
               rcc = RCC_ACCESS_DENIED;
            }

         // If allowed, change object and set completion code
         if (rcc == RCC_SUCCESS)
			{
            rcc = object->modifyFromMessage(request, this);
	         if (rcc == RCC_SUCCESS)
				{
					object->postModify();
				}
				else if (rcc == RCC_IP_ADDRESS_CONFLICT)
				{
               // Add information about conflicting nodes
               wchar_t primaryName[MAX_DNS_NAME];
               request.getFieldAsString(VID_PRIMARY_NAME, primaryName, MAX_DNS_NAME);
               int32_t zoneUIN = static_cast<Node&>(*object).getZoneUIN();
               SetNodesConflictString(&response, zoneUIN, ResolveHostName(zoneUIN, primaryName));
            }
			}
         response.setField(VID_RCC, rcc);

			if (rcc == RCC_SUCCESS)
			{
			   json_t *newValue = object->toJson(OBJECT_JSON_SERVER_SIDE_ATTRIBUTES);
			   writeAuditLogWithValues(AUDIT_OBJECTS, true, objectId, oldValue, newValue, _T("Object %s modified from client"), object->getName());
	         json_decref(newValue);
			}
			json_decref(oldValue);
      }
      else
      {
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
			writeAuditLog(AUDIT_OBJECTS, false, objectId, _T("Access denied on object modification"));
         debugPrintf(6, L"User %u does not have modification rights on object \"%s\" [%u]", m_userId, object->getName(), object->getId());
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   sendMessage(response);
}

/**
 * Enable anonymous access to object
 */
void ClientSession::enableAnonymousObjectAccess(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   uint32_t objectId = request.getFieldAsUInt32(VID_OBJECT_ID);
   shared_ptr<NetObj> object = FindObjectById(objectId);
   if (object != nullptr)
   {
      if (object->checkAccessRights(m_userId, OBJECT_ACCESS_ACL))
      {
         uint32_t uid = ResolveUserName(_T("anonymous"));
         if (uid != INVALID_UID)
         {
            bool validToken = false;

            TCHAR tokenText[64];
            if (object->getCustomAttribute(_T("$anonymousAccessToken"), tokenText, 64) != nullptr)
            {
               uint32_t tokenUserId;
               UserAuthenticationToken token = UserAuthenticationToken::parse(tokenText);
               validToken = ValidateAuthenticationToken(token, &tokenUserId);
               if (validToken && (tokenUserId != uid))
               {
                  debugPrintf(4, _T("Anonymous access token for object \"%s\" [%u] is valid but issued for incorrect user ID"), object->getName(), object->getId());
                  RevokeAuthenticationToken(token);
                  validToken = false;
               }
            }

            if (!validToken)
            {
               StringBuffer description(L"Anonymous access token for object \"");
               description.append(object->getName());
               description.append(L"\"");
               shared_ptr<AuthenticationTokenDescriptor> token = IssueAuthenticationToken(uid, 3650 * 86400, AuthenticationTokenType::PERSISTENT, description);
               if (token == nullptr)
               {
                  debugPrintf(4, L"Cannot enable anonymous access for object \"%s\" [%u] (access token cannot be issued)", object->getName(), object->getId());
                  response.setField(VID_RCC, RCC_RESOURCE_NOT_AVAILABLE);
                  sendMessage(response);
                  return;
               }
               token->token.toString(tokenText);
               token->wipeValue();
               object->setCustomAttribute(L"$anonymousAccessToken", tokenText, StateChange::CLEAR);
            }

            // Access rights are granted only after a usable token is available, so that a failed
            // request does not leave the object readable by anonymous user
            object->setUserAccess(uid, OBJECT_ACCESS_READ);

            debugPrintf(4, L"Enabled anonymous access for object \"%s\" [%u]", object->getName(), object->getId());
            writeAuditLog(AUDIT_OBJECTS, true, objectId, L"Enabled anonymous access");
            response.setField(VID_RCC, RCC_SUCCESS);
            response.setField(VID_TOKEN, tokenText);
         }
         else
         {
            debugPrintf(4, _T("Cannot enable anonymous access for object \"%s\" [%u] (user \"anonymous\" not found)"), object->getName(), object->getId());
            response.setField(VID_RCC, RCC_RESOURCE_NOT_AVAILABLE);
         }
      }
      else
      {
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
         writeAuditLog(AUDIT_OBJECTS, false, objectId, _T("Access denied on enabling anonymous access"));
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   sendMessage(response);
}

/**
 * Send users database to client
 */
void ClientSession::sendUserDB(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   response.setField(VID_RCC, RCC_SUCCESS);
   sendMessage(response);
	response.deleteAllFields();

   // Send user database (sessions without user management rights get only directory fields, except for own record)
   bool fullAccess = (m_systemAccessRights & SYSTEM_ACCESS_MANAGE_USERS) != 0;
	Iterator<UserDatabaseObject> users = OpenUserDatabase();
	while(users.hasNext())
   {
	   UserDatabaseObject *object = users.next();
	   response.setCode(object->isGroup() ? CMD_GROUP_DATA : CMD_USER_DATA);
      if (fullAccess || (object->getId() == m_userId))
         object->fillMessage(&response);
      else
         object->fillDirectoryMessage(&response);
      sendMessage(response);
      response.deleteAllFields();
   }
	CloseUserDatabase();

   // Send end-of-database notification
   response.setCode(CMD_USER_DB_EOF);
   sendMessage(response);
}

/**
 * Get users from given set
 */
void ClientSession::getSelectedUsers(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   response.setField(VID_RCC, RCC_SUCCESS);
   sendMessage(response);
   response.deleteAllFields();

   IntegerArray<uint32_t> userIds;
   request.getFieldAsInt32Array(VID_OBJECT_LIST, &userIds);

   // Prepare message
   response.setCode(CMD_USER_DATA);

   // Send requested users (sessions without user management rights get only directory fields, except for own record)
   bool fullAccess = (m_systemAccessRights & SYSTEM_ACCESS_MANAGE_USERS) != 0;
   unique_ptr<ObjectArray<UserDatabaseObject>> users = FindUserDBObjects(userIds);
   for (int i = 0; i < users->size(); i++)
   {
      UserDatabaseObject *object = users->get(i);
      response.setCode(object->isGroup() ? CMD_GROUP_DATA : CMD_USER_DATA);
      if (fullAccess || (object->getId() == m_userId))
         object->fillMessage(&response);
      else
         object->fillDirectoryMessage(&response);
      sendMessage(response);
      response.deleteAllFields();
   }

   response.setCode(CMD_REQUEST_COMPLETED);
   response.setField(VID_RCC, RCC_SUCCESS);
   sendMessage(response);
}

/**
 * Create new user
 */
void ClientSession::createUser(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   // Check user rights
   if (m_systemAccessRights & SYSTEM_ACCESS_MANAGE_USERS)
   {
      TCHAR userName[MAX_USER_NAME];
      request.getFieldAsString(VID_USER_NAME, userName, MAX_USER_NAME);
      if (IsValidObjectName(userName))
      {
         bool isGroup = request.getFieldAsBoolean(VID_IS_GROUP);
         uint32_t userId;
         uint32_t rcc = CreateNewUser(userName, isGroup, &userId);
         response.setField(VID_RCC, rcc);
         if (rcc == RCC_SUCCESS)
         {
            response.setField(VID_USER_ID, userId);   // Send id of new user to client
            writeAuditLog(AUDIT_SECURITY, true, 0, _T("%s %s created"), isGroup ? _T("Group") : _T("User"), userName);
         }
      }
      else
      {
         response.setField(VID_RCC, RCC_INVALID_OBJECT_NAME);
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }

   sendMessage(response);
}

/**
 * Update existing user's data
 */
void ClientSession::updateUser(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   if (m_systemAccessRights & SYSTEM_ACCESS_MANAGE_USERS)
   {
      json_t *oldData = nullptr, *newData = nullptr;
      uint32_t result = ModifyUserDatabaseObject(request, &oldData, &newData);
      if (result == RCC_SUCCESS)
      {
         TCHAR name[MAX_USER_NAME];
         uint32_t id = request.getFieldAsUInt32(VID_USER_ID);
         writeAuditLogWithValues(AUDIT_SECURITY, true, 0, oldData, newData,
               _T("%s %s modified"), (id & GROUP_FLAG) ? _T("Group") : _T("User"), ResolveUserId(id, name, true));
      }
      response.setField(VID_RCC, result);
      json_decref(oldData);
      json_decref(newData);
   }
   else
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }

   sendMessage(response);
}

/**
 * Detach LDAP user
 */
void ClientSession::detachLdapUser(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   uint32_t id = request.getFieldAsUInt32(VID_USER_ID);

   if (m_systemAccessRights & SYSTEM_ACCESS_MANAGE_USERS)
   {
      uint32_t rcc = DetachLDAPUser(id);
      if (rcc == RCC_SUCCESS)
      {
         TCHAR name[MAX_DB_STRING];
         writeAuditLog(AUDIT_SECURITY, true, 0,
               _T("%s %s detached from LDAP account"), (id & GROUP_FLAG) ? _T("Group") : _T("User"), ResolveUserId(id, name, true));
      }
      response.setField(VID_RCC, rcc);
   }
   else
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }

   sendMessage(response);
}

/**
 * Delete user
 */
void ClientSession::deleteUser(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   // Check user rights
   if (m_systemAccessRights & SYSTEM_ACCESS_MANAGE_USERS)
   {
      uint32_t userId = request.getFieldAsUInt32(VID_USER_ID);
      if ((userId != 0) && (userId != GROUP_EVERYONE))
      {
         if (!IsLoggedIn(userId))
         {
            TCHAR name[MAX_USER_NAME];
            ResolveUserId(userId, name, true);
            UINT32 rcc =  DeleteUserDatabaseObject(userId);
            response.setField(VID_RCC, rcc);
            if (rcc == RCC_SUCCESS)
            {
               writeAuditLog(AUDIT_SECURITY, true, 0, _T("%s %s [%d] deleted"), (userId & GROUP_FLAG) ? _T("Group") : _T("User"), name, userId);
            }
         }
         else
         {
            // logger in users cannot be deleted
            response.setField(VID_RCC, RCC_USER_LOGGED_IN);
         }
      }
      else
      {
         // System administrator account and everyone group cannot be deleted
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);

      uint32_t userId = request.getFieldAsUInt32(VID_USER_ID);
      TCHAR name[MAX_USER_NAME];
      ResolveUserId(userId, name, true);
      writeAuditLog(AUDIT_SECURITY, false, 0, _T("Access denied on delete %s %s [%d]"), (userId & GROUP_FLAG) ? _T("group") : _T("user"), name, userId);
   }

   sendMessage(response);
}

/**
 * Change management status for the object
 */
void ClientSession::changeObjectMgmtStatus(const NXCPMessage& request)
{
   NXCPMessage msg(CMD_REQUEST_COMPLETED, request.getId());

   // Get object id and check access rights
   uint32_t dwObjectId = request.getFieldAsUInt32(VID_OBJECT_ID);
   shared_ptr<NetObj> object = FindObjectById(dwObjectId);
   if (object != nullptr)
   {
      if (object->checkAccessRights(m_userId, OBJECT_ACCESS_MODIFY))
      {
			if ((object->getObjectClass() != OBJECT_TEMPLATE) &&
				 (object->getObjectClass() != OBJECT_TEMPLATEGROUP) &&
				 (object->getObjectClass() != OBJECT_TEMPLATEROOT))
			{
				bool managed = request.getFieldAsBoolean(VID_MGMT_STATUS);
				if (object->isManagementStatusChangeAllowed(managed))
				{
               object->setMgmtStatus(managed);
               msg.setField(VID_RCC, RCC_SUCCESS);
               writeAuditLog(AUDIT_OBJECTS, true, object->getId(), _T("Object %s set to %s state"), object->getName(), managed ? _T("managed") : _T("unmanaged"));
				}
				else
            {
				   debugPrintf(4, L"Attempted to change management status of object \"%s\" [%u] to %s state, but operation is not allowed", object->getName(), object->getId(), managed ? _T("managed") : _T("unmanaged"));
               msg.setField(VID_RCC, RCC_INCOMPATIBLE_OPERATION);
            }
			}
			else
			{
	         msg.setField(VID_RCC, RCC_INCOMPATIBLE_OPERATION);
			}
      }
      else
      {
         msg.setField(VID_RCC, RCC_ACCESS_DENIED);
      }
   }
   else
   {
      msg.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   // Send response
   sendMessage(msg);
}

/**
 * Enter maintenance mode for object
 */
void ClientSession::enterMaintenanceMode(const NXCPMessage& request)
{
   NXCPMessage msg(CMD_REQUEST_COMPLETED, request.getId());

   // Get object id and check access rights
   shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID));
   if (object != nullptr)
   {
      if (object->checkAccessRights(m_userId, OBJECT_ACCESS_MAINTENANCE))
      {
         if (object->isMaintenanceApplicable())
         {
            TCHAR *comments = request.getFieldAsString(VID_COMMENTS);
            object->enterMaintenanceMode(m_userId, comments);
            MemFree(comments);
            msg.setField(VID_RCC, RCC_SUCCESS);
            WriteAuditLog(AUDIT_OBJECTS, TRUE, m_userId, m_workstation, m_id, object->getId(),
               _T("Requested maintenance mode enter for object %s [%d]"), object->getName(), object->getId());
         }
         else
         {
            msg.setField(VID_RCC, RCC_INCOMPATIBLE_OPERATION);
         }
      }
      else
      {
         msg.setField(VID_RCC, RCC_ACCESS_DENIED);
         WriteAuditLog(AUDIT_OBJECTS, FALSE, m_userId, m_workstation, m_id, object->getId(),
            _T("Access denied on maintenance mode enter request for object %s [%d]"), object->getName(), object->getId());
      }
   }
   else
   {
      msg.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   sendMessage(msg);
}

/**
 * Leave maintenance mode for object
 */
void ClientSession::leaveMaintenanceMode(const NXCPMessage& request)
{
   NXCPMessage msg(CMD_REQUEST_COMPLETED, request.getId());

   // Get object id and check access rights
   shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID));
   if (object != nullptr)
   {
      if (object->checkAccessRights(m_userId, OBJECT_ACCESS_MAINTENANCE))
      {
         if (object->isMaintenanceApplicable())
         {
            object->leaveMaintenanceMode(m_userId);
            msg.setField(VID_RCC, RCC_SUCCESS);
            WriteAuditLog(AUDIT_OBJECTS, TRUE, m_userId, m_workstation, m_id, object->getId(),
               _T("Requested maintenance mode exit for object %s [%d]"), object->getName(), object->getId());
         }
         else
         {
            msg.setField(VID_RCC, RCC_INCOMPATIBLE_OPERATION);
         }
      }
      else
      {
         msg.setField(VID_RCC, RCC_ACCESS_DENIED);
         WriteAuditLog(AUDIT_OBJECTS, FALSE, m_userId, m_workstation, m_id, object->getId(),
            _T("Access denied on maintenance mode exit request for object %s [%d]"), object->getName(), object->getId());
      }
   }
   else
   {
      msg.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   sendMessage(msg);
}

/**
 * Validate password for currently logged in user
 */
void ClientSession::validatePassword(const NXCPMessage& request)
{
   NXCPMessage msg(CMD_REQUEST_COMPLETED, request.getId());

   char password[256];
   request.getFieldAsUtf8String(VID_PASSWORD, password, 256);

   bool isValid = false;
   msg.setField(VID_RCC, ValidateUserPassword(m_userId, m_loginName, password, &isValid));
   msg.setField(VID_PASSWORD_IS_VALID, isValid);

   SecureZeroMemory(password, sizeof(password));

   sendMessage(msg);
}

/**
 * Set user's password
 */
void ClientSession::setPassword(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   uint32_t userId = request.getFieldAsUInt32(VID_USER_ID);
   if ((m_systemAccessRights & SYSTEM_ACCESS_MANAGE_USERS) || (userId == m_userId))     // User can change password for itself
   {
      char newPassword[1024], oldPassword[1024];
      request.getFieldAsUtf8String(VID_PASSWORD, newPassword, 256);
		if (request.isFieldExist(VID_OLD_PASSWORD))
			request.getFieldAsUtf8String(VID_OLD_PASSWORD, oldPassword, 256);
		else
			oldPassword[0] = 0;

      uint32_t rcc = SetUserPassword(userId, newPassword, oldPassword, userId == m_userId);
      response.setField(VID_RCC, rcc);

      SecureZeroMemory(newPassword, sizeof(newPassword));
      SecureZeroMemory(oldPassword, sizeof(oldPassword));

      if (rcc == RCC_SUCCESS)
      {
         TCHAR userName[MAX_USER_NAME];
         writeAuditLog(AUDIT_SECURITY, true, 0, L"Changed password for user %s", ResolveUserId(userId, userName, true));
      }
   }
   else
   {
      // Current user has no rights to change password for specific user
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }

   sendMessage(response);
}

/**
 * Send node's DCIs to client and lock data collection settings
 */
void ClientSession::openNodeDCIList(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   bool success = false;

   // Get node id and check object class and access rights
   uint32_t objectId = request.getFieldAsUInt32(VID_OBJECT_ID);
   shared_ptr<NetObj> object = FindObjectById(objectId);
   if (object != nullptr)
   {
      if (object->isDataCollectionTarget() || (object->getObjectClass() == OBJECT_TEMPLATE))
      {
         if (object->checkAccessRights(m_userId, OBJECT_ACCESS_READ | OBJECT_ACCESS_READ_DC_CONFIG))
         {
            success = true;
            response.setField(VID_RCC, RCC_SUCCESS);
            if (!request.getFieldAsBoolean(VID_IS_REFRESH))
            {
               m_openDataCollectionConfigurations.put(objectId);
            }
         }
         else
         {
            writeAuditLog(AUDIT_OBJECTS, false, objectId, L"Access denied on reading data collection configuration for object %s", object->getName());
            response.setField(VID_RCC, RCC_ACCESS_DENIED);
         }
      }
      else
      {
         response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   sendMessage(response);

   // If DCI list was successfully locked, send it to client
   if (success)
      static_cast<DataCollectionOwner&>(*object).sendItemsToClient(this, request.getId());
}

/**
 * Unlock node's data collection settings
 */
void ClientSession::closeNodeDCIList(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   // Get node id and check object class and access rights
   uint32_t objectId = request.getFieldAsUInt32(VID_OBJECT_ID);
   shared_ptr<NetObj> object = FindObjectById(objectId);
   if (object != nullptr)
   {
      if (object->isDataCollectionTarget() || (object->getObjectClass() == OBJECT_TEMPLATE))
      {
         if (object->checkAccessRights(m_userId, OBJECT_ACCESS_READ | OBJECT_ACCESS_READ_DC_CONFIG))
         {
            static_cast<DataCollectionOwner&>(*object).applyDCIChanges(false);
            if (!request.getFieldAsBoolean(VID_COMMIT_ONLY))
               m_openDataCollectionConfigurations.remove(objectId);
            response.setField(VID_RCC, RCC_SUCCESS);
         }
         else
         {
            response.setField(VID_RCC, RCC_ACCESS_DENIED);
         }
      }
      else
      {
         response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   sendMessage(response);
}

/**
 * Get information about single data collection item (do not lock DCI list)
 */
void ClientSession::getDCObject(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   uint32_t objectId = request.getFieldAsUInt32(VID_OBJECT_ID);
   shared_ptr<NetObj> object = FindObjectById(objectId);
   if (object != nullptr)
   {
      if (object->isDataCollectionTarget() || (object->getObjectClass() == OBJECT_TEMPLATE))
      {
         if (object->checkAccessRights(m_userId, OBJECT_ACCESS_READ | OBJECT_ACCESS_READ_DC_CONFIG))
         {
            uint32_t itemId = request.getFieldAsUInt32(VID_DCI_ID);
            shared_ptr<DCObject> dcObject = static_cast<DataCollectionOwner&>(*object).getDCObjectById(itemId, m_userId);
            if (dcObject != nullptr)
            {
               response.setField(VID_RCC, RCC_SUCCESS);
               dcObject->createMessage(&response);
            }
            else
            {
               response.setField(VID_RCC, RCC_INVALID_DCI_ID);
            }
         }
         else
         {
            writeAuditLog(AUDIT_OBJECTS, false, objectId, _T("Access denied on getting data collection item for object %s"), object->getName());
            response.setField(VID_RCC, RCC_ACCESS_DENIED);
         }
      }
      else
      {
         response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   sendMessage(response);
}

/**
 * Create, modify, or delete data collection item for node
 */
void ClientSession::modifyNodeDCI(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   // Get node id and check object class and access rights
   uint32_t dwObjectId = request.getFieldAsUInt32(VID_OBJECT_ID);
   shared_ptr<NetObj> object = FindObjectById(dwObjectId);
   if (object != nullptr)
   {
      if (object->isDataCollectionTarget() || (object->getObjectClass() == OBJECT_TEMPLATE))
      {
         if (object->checkAccessRights(m_userId, OBJECT_ACCESS_MODIFY))
         {
            bool success = false;

            json_t *oldValue = nullptr;
            json_t *newValue = nullptr;

            uint32_t itemId;
            int dcObjectType = request.getFieldAsInt16(VID_DCOBJECT_TYPE);
            switch(request.getCode())
            {
               case CMD_MODIFY_NODE_DCI:
                  if ((request.getFieldAsUInt16(VID_RETENTION_TYPE) == DC_RETENTION_POLICY) && !IsRetentionPolicyExist(request.getFieldAsUInt32(VID_RETENTION_POLICY_ID)))
                  {
                     response.setField(VID_RCC, RCC_INVALID_RETENTION_POLICY_ID);
                     break;
                  }
                  itemId = request.getFieldAsUInt32(VID_DCI_ID);

                  // User should have read access to new source node
                  if (request.isFieldExist(VID_AGENT_PROXY))
                  {
                     uint32_t sourceNodeId = request.getFieldAsUInt32(VID_AGENT_PROXY);
                     uint32_t currentSourceNodeId = 0;
                     if (itemId != 0)
                     {
                        shared_ptr<DCObject> dcObject = static_cast<DataCollectionOwner&>(*object).getDCObjectById(itemId, m_userId);
                        if (dcObject != nullptr)
                           currentSourceNodeId = dcObject->getSourceNode();
                     }
                     if ((sourceNodeId != 0) && (sourceNodeId != currentSourceNodeId))
                     {
                        uint32_t rcc = CheckSourceNodeAccess(sourceNodeId, m_userId);
                        if (rcc != RCC_SUCCESS)
                        {
                           response.setField(VID_RCC, rcc);
                           if (rcc == RCC_ACCESS_DENIED)
                              writeAuditLog(AUDIT_OBJECTS, false, dwObjectId, L"Access denied on setting node [%u] as source node for data collection configuration item [%u] on object %s", sourceNodeId, itemId, object->getName());
                           break;
                        }
                     }
                  }

                  if (itemId == 0) // create new if id is 0
                  {
                     int dcObjectType = request.getFieldAsInt16(VID_DCOBJECT_TYPE);
                     // Create dummy DCI. It gets retention settings from request, so that applying request to it
                     // does not change its storage class and does not start migration of (non-existing) collected data.
                     BYTE retentionType = static_cast<BYTE>(request.getFieldAsUInt16(VID_RETENTION_TYPE));
                     SharedString retentionTime = (retentionType == DC_RETENTION_CUSTOM) ? request.getFieldAsSharedString(VID_RETENTION_TIME, MAX_DB_STRING) : SharedString();
                     uint32_t retentionPolicyId = (retentionType == DC_RETENTION_POLICY) ? request.getFieldAsUInt32(VID_RETENTION_POLICY_ID) : DEFAULT_RETENTION_POLICY_ID;
                     DCObject *dcObject;
                     switch(dcObjectType)
                     {
                        case DCO_TYPE_ITEM:
                           dcObject = new DCItem(CreateUniqueId(IDG_ITEM), L"no name", DS_INTERNAL, DCI_DT_INT,
                                 DC_POLLING_SCHEDULE_DEFAULT, nullptr, retentionType, retentionTime,
                                 static_pointer_cast<DataCollectionOwner>(object), nullptr, nullptr, retentionPolicyId);
                           break;
                        case DCO_TYPE_TABLE:
                           dcObject = new DCTable(CreateUniqueId(IDG_ITEM), L"no name", DS_INTERNAL,
                                 DC_POLLING_SCHEDULE_DEFAULT, nullptr, retentionType, retentionTime,
                                 static_pointer_cast<DataCollectionOwner>(object), nullptr, nullptr, retentionPolicyId);
                           break;
                        default:
                           dcObject = nullptr;
                           break;
                     }
                     if (dcObject != nullptr)
                     {
                        dcObject->setStatus(ITEM_STATUS_DISABLED, false);
                        if (static_cast<DataCollectionOwner&>(*object).addDCObject(dcObject, false, false))
                        {
                           itemId = dcObject->getId();
                           response.setField(VID_RCC, RCC_SUCCESS);
                           success = true;
                           // Return new item id to client
                           response.setField(VID_DCI_ID, dcObject->getId());
                        }
                        else  // Unable to add item to node
                        {
                           delete dcObject;
                           response.setField(VID_RCC, RCC_DUPLICATE_DCI);
                        }
                     }
                     else
                     {
                        response.setField(VID_RCC, RCC_INVALID_ARGUMENT);
                     }
                  }
                  else
                  {
                     shared_ptr<DCObject> dcObject = static_cast<DataCollectionOwner&>(*object).getDCObjectById(itemId, m_userId);
                     if ((dcObject != nullptr) && (dcObjectType == dcObject->getType()))
                     {
                        oldValue = dcObject->toJson();
                        success = true;
                     }
                     else
                     {
                        response.setField(VID_RCC, RCC_INVALID_DCI_ID);
                     }
                  }

                  // Update existing
                  if (success)
                  {
                     uint32_t mapCount = 0, *mapId = nullptr, *mapIndex = nullptr;
                     uint32_t result = static_cast<DataCollectionOwner&>(*object).updateDCObject(itemId, request, &mapCount, &mapIndex, &mapId, m_userId);
                     success = result == RCC_SUCCESS;
                     if (success)
                     {
                        response.setField(VID_RCC, RCC_SUCCESS);
                        shared_ptr<DCObject> dcObject = static_cast<DataCollectionOwner&>(*object).getDCObjectById(itemId, 0, true);
                        if (dcObject != nullptr)
                        {
                           NotifyClientsOnDCIUpdate(static_cast<DataCollectionOwner&>(*object), dcObject.get());
                           newValue = dcObject->toJson();
                        }

                        // Send index to id mapping for newly created thresholds to client
                        if (dcObjectType == DCO_TYPE_ITEM)
                        {
                           response.setField(VID_DCI_NUM_MAPS, mapCount);
                           for(uint32_t i = 0; i < mapCount; i++)
                           {
                              mapId[i] = htonl(mapId[i]);
                              mapIndex[i] = htonl(mapIndex[i]);
                           }
                           response.setField(VID_DCI_MAP_IDS, reinterpret_cast<BYTE*>(mapId), sizeof(uint32_t) * mapCount);
                           response.setField(VID_DCI_MAP_INDEXES, reinterpret_cast<BYTE*>(mapIndex), sizeof(uint32_t) * mapCount);
                           MemFree(mapId);
                           MemFree(mapIndex);
                        }
                     }
                     else
                     {
                        response.setField(VID_RCC, result);
                        if (result == RCC_ACCESS_DENIED)
                           writeAuditLog(AUDIT_OBJECTS, false, dwObjectId, _T("Access denied on change data collection configuration item [%u] for object %s"), itemId, object->getName());
                     }
                  }
                  break;
               case CMD_DELETE_NODE_DCI:
                  itemId = request.getFieldAsUInt32(VID_DCI_ID);
                  uint32_t rcc;
                  success = static_cast<DataCollectionOwner&>(*object).deleteDCObject(itemId, true, m_userId, &rcc, &oldValue);
                  if (rcc == RCC_ACCESS_DENIED)
                     writeAuditLog(AUDIT_OBJECTS, false, dwObjectId, _T("Access denied on delete data collection configuration item [%u] for object %s"), itemId, object->getName());
                  response.setField(VID_RCC, rcc);
                  break;
            }
            if (success)
            {
               if (!static_cast<DataCollectionOwner&>(*object).isDCIChangeProcessingDeferred() ||
                   !m_openDataCollectionConfigurations.contains(dwObjectId))
                  static_cast<DataCollectionOwner&>(*object).applyDCIChanges(false);
               writeAuditLogWithValues(AUDIT_OBJECTS, true, dwObjectId, oldValue, newValue, _T("Data collection configuration item [%u] on object %s %s"),
                     itemId, object->getName(), (newValue == nullptr) ? _T("deleted") : ((oldValue == nullptr) ? _T("created") : _T("updated")));
            }
            json_decref(oldValue);
            json_decref(newValue);
         }
         else  // User doesn't have MODIFY rights on object
         {
            response.setField(VID_RCC, RCC_ACCESS_DENIED);
            writeAuditLog(AUDIT_OBJECTS, false, dwObjectId, _T("Access denied on changing data collection configuration for object %s"), object->getName());
         }
      }
      else     // Object is not a node
      {
         response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
      }
   }
   else  // No object with given ID
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   sendMessage(response);
}

/**
 * Change status for one or more DCIs
 */
void ClientSession::changeDCIStatus(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   // Get node id and check object class and access rights
   shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID));
   if (object != nullptr)
   {
      if (object->isDataCollectionTarget() || (object->getObjectClass() == OBJECT_TEMPLATE))
      {
         if (object->checkAccessRights(m_userId, OBJECT_ACCESS_MODIFY))
         {
            int status = request.getFieldAsInt16(VID_DCI_STATUS);
            IntegerArray<uint32_t> dciList(request.getFieldAsUInt32(VID_NUM_ITEMS));
            request.getFieldAsInt32Array(VID_ITEM_LIST, &dciList);
            uint32_t successCount = 0;
            uint32_t failReason = RCC_SUCCESS;
            unique_ptr<IntegerArray<uint32_t>> result = static_cast<DataCollectionOwner&>(*object).setItemStatus(dciList, status, m_userId, true);
            for (int j = 0; j < result->size(); j++)
            {
               if (result->get(j) == RCC_SUCCESS)
               {
                  writeAuditLog(AUDIT_OBJECTS, true, object->getId(), _T("Data collection configuration item [%u] on object %s changed status to  %s"),
                     dciList.get(j), object->getName(), status == 0 ? _T("activated") : _T("disabled"));
                  successCount++;

               }
               else if (result->get(j) == RCC_ACCESS_DENIED)
               {
                  writeAuditLog(AUDIT_OBJECTS, false, object->getId(), _T("Access denied on changing data collection item [%u] state for object %s "),
                     dciList.get(j), object->getName(), status == 0 ? _T("activated") : _T("disabled"));
                  failReason |= RCC_ACCESS_DENIED;
               }
               else
               {
                  failReason |= RCC_INVALID_DCI_ID;
               }
            }
            if (result->size() == 1)
            {
               response.setField(VID_RCC, failReason);
               response.setFieldFromInt32Array(VID_ITEM_LIST, result.get());
            }
            else
            {
               if (successCount == result->size())
               {
                  response.setField(VID_RCC, RCC_SUCCESS);
               }
               else if (successCount == 0 && (failReason == RCC_ACCESS_DENIED || failReason == RCC_INVALID_DCI_ID))
               {
                  response.setField(VID_RCC, RCC_ACCESS_DENIED);
               }
               else
               {
                  response.setField(VID_RCC, RCC_PARTIAL_FAILURE);
               }
               response.setFieldFromInt32Array(VID_ITEM_LIST, result.get());
            }

            if (successCount > 0)
            {
               if (!static_cast<DataCollectionOwner&>(*object).isDCIChangeProcessingDeferred() ||
                   !m_openDataCollectionConfigurations.contains(object->getId()))
                  static_cast<DataCollectionOwner&>(*object).applyDCIChanges(false);
            }
         }
         else  // User doesn't have MODIFY rights on object
         {
            response.setField(VID_RCC, RCC_ACCESS_DENIED);
            writeAuditLog(AUDIT_OBJECTS, false, object->getId(), _T("Access denied on changing data collection configuration state for object %s"), object->getName());
         }
      }
      else     // Object is not a node
      {
         response.setField(VID_RCC, RCC_INCOMPATIBLE_OPERATION);
      }
   }
   else  // No object with given ID
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   sendMessage(response);
}

/**
 * Recalculate values for DCI
 */
void ClientSession::recalculateDCIValues(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID));
   if (object != nullptr)
   {
      if (object->isDataCollectionTarget())
      {
         if (object->checkAccessRights(m_userId, OBJECT_ACCESS_MODIFY))
         {
            uint32_t dciId = request.getFieldAsUInt32(VID_DCI_ID);
            debugPrintf(4, _T("recalculateDCIValues: request for DCI %d at target %s [%u]"), dciId, object->getName(), object->getId());
            shared_ptr<DCObject> dci = static_cast<DataCollectionTarget&>(*object).getDCObjectById(dciId, m_userId);
            if (dci != nullptr)
            {
               if (dci->getType() == DCO_TYPE_ITEM)
               {
                  debugPrintf(4, _T("recalculateDCIValues: DCI \"%s\" [%u] at target %s [%u]"), dci->getDescription().cstr(), dciId, object->getName(), object->getId());

                  TCHAR description[1024];
                  _sntprintf(description, 1024, _T("Recalculate values for DCI \"%s\" on %s"), dci->getDescription().cstr(), object->getName());

                  DCItem *dciWorkCopy = new DCItem(static_cast<DCItem*>(dci.get()), true);
                  CreateBackgroundTask(g_dataCollectorThreadPool,
                     [object, dciWorkCopy] (BackgroundTask *task) -> bool
                     {
                        bool success = RecalculateDCIValues(static_cast<DataCollectionTarget*>(object.get()), dciWorkCopy, task);
                        delete dciWorkCopy;
                        return success;
                     }, description, 0, m_userId, object->getId());

                  writeAuditLog(AUDIT_OBJECTS, true, object->getId(), _T("Data recalculation for DCI \"%s\" [%u] on object \"%s\" [%u] started"),
                           dci->getDescription().cstr(), dci->getId(), object->getName(), object->getId());
                  response.setField(VID_RCC, RCC_SUCCESS);
               }
               else
               {
                  response.setField(VID_RCC, RCC_INCOMPATIBLE_OPERATION);
               }
            }
            else
            {
               response.setField(VID_RCC, RCC_INVALID_DCI_ID);
               debugPrintf(4, _T("recalculateDCIValues: DCI [%u] at target %s [%u] not found"), dciId, object->getName(), object->getId());
            }
         }
         else  // User doesn't have MODIFY rights on object
         {
            response.setField(VID_RCC, RCC_ACCESS_DENIED);
            writeAuditLog(AUDIT_OBJECTS, false, object->getId(), _T("Access denied on recalculating DCI data"));
         }
      }
      else     // Object is not a node
      {
         response.setField(VID_RCC, RCC_INCOMPATIBLE_OPERATION);
      }
   }
   else  // No object with given ID
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   sendMessage(response);
}

/**
 * Start new baseline for anomaly detection on given DCI and regenerate its anomaly profile in background
 */
void ClientSession::regenerateAnomalyProfile(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID));
   if (object == nullptr)
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }
   else if (!object->isDataCollectionTarget())
   {
      response.setField(VID_RCC, RCC_INCOMPATIBLE_OPERATION);
   }
   else if (!object->checkAccessRights(m_userId, OBJECT_ACCESS_MODIFY))
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
      writeAuditLog(AUDIT_OBJECTS, false, object->getId(), L"Access denied on regenerating anomaly profile");
   }
   else
   {
      uint32_t dciId = request.getFieldAsUInt32(VID_DCI_ID);
      shared_ptr<DCObject> dci = static_cast<DataCollectionTarget&>(*object).getDCObjectById(dciId, m_userId);
      if (dci == nullptr)
      {
         response.setField(VID_RCC, RCC_INVALID_DCI_ID);
      }
      else if ((dci->getType() != DCO_TYPE_ITEM) || !static_cast<DCItem&>(*dci).isAnomalyDetectionEnabled())
      {
         response.setField(VID_RCC, RCC_INCOMPATIBLE_OPERATION);
      }
      else
      {
         RegenerateAnomalyProfileAsync(dciId, object->getId());
         writeAuditLog(AUDIT_OBJECTS, true, object->getId(), L"Anomaly profile regeneration for DCI \"%s\" [%u] on object \"%s\" [%u] started",
                  dci->getDescription().cstr(), dciId, object->getName(), object->getId());
         response.setField(VID_RCC, RCC_SUCCESS);
      }
   }

   sendMessage(response);
}

/**
 * Clear all collected data for DCI
 */
void ClientSession::clearDCIData(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   // Get node id and check object class and access rights
   shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID));
   if (object != nullptr)
   {
      if (object->isDataCollectionTarget())
      {
         if (object->checkAccessRights(m_userId, OBJECT_ACCESS_MODIFY))
         {
				uint32_t dciId = request.getFieldAsUInt32(VID_DCI_ID);
				debugPrintf(4, _T("ClearDCIData: request for DCI %d at node %d"), dciId, object->getId());
            shared_ptr<DCObject> dci = static_cast<DataCollectionOwner&>(*object).getDCObjectById(dciId, m_userId);
				if (dci != nullptr)
				{
					response.setField(VID_RCC, dci->deleteAllData() ? RCC_SUCCESS : RCC_DB_FAILURE);
					debugPrintf(4, _T("ClearDCIData: DCI %d at node %d"), dciId, object->getId());
	            writeAuditLog(AUDIT_OBJECTS, true, object->getId(), _T("Collected data for DCI \"%s\" [%d] on object \"%s\" [%d] cleared"),
	                     dci->getDescription().cstr(), dci->getId(), object->getName(), object->getId());
               notify(NX_NOTIFY_FORCE_DCI_POLL, object->getId());
				}
				else
				{
					response.setField(VID_RCC, RCC_INVALID_DCI_ID);
					debugPrintf(4, _T("ClearDCIData: DCI %d at node %d not found"), dciId, object->getId());
				}
         }
         else  // User doesn't have DELETE rights on object
         {
            writeAuditLog(AUDIT_OBJECTS, false, object->getId(), _T("Access denied on clear DCI data"));
            response.setField(VID_RCC, RCC_ACCESS_DENIED);
         }
      }
      else     // Object is not a node
      {
         response.setField(VID_RCC, RCC_INCOMPATIBLE_OPERATION);
      }
   }
   else  // No object with given ID
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   // Send response
   sendMessage(response);
}

/**
 * Delete single entry from collected DCI data
 */
void ClientSession::deleteDCIEntry(const NXCPMessage& request)
{
   NXCPMessage msg(CMD_REQUEST_COMPLETED, request.getId());

   // Get node id and check object class and access rights
   shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID));
   if (object != nullptr)
   {
      if (object->isDataCollectionTarget())
      {
         if (object->checkAccessRights(m_userId, OBJECT_ACCESS_MODIFY))
         {
            uint32_t dciId = request.getFieldAsUInt32(VID_DCI_ID);
            debugPrintf(4, _T("DeleteDCIEntry: request for DCI %d at node %d"), dciId, object->getId());
            shared_ptr<DCObject> dci = static_cast<DataCollectionOwner&>(*object).getDCObjectById(dciId, m_userId);
            if (dci != nullptr)
            {
               msg.setField(VID_RCC, dci->deleteEntry(request.getFieldAsTimestamp(VID_TIMESTAMP_MS)) ? RCC_SUCCESS : RCC_DB_FAILURE);
               debugPrintf(4, _T("DeleteDCIEntry: DCI %d at node %d"), dciId, object->getId());
               writeAuditLog(AUDIT_OBJECTS, true, object->getId(), _T("Collected data entry for DCI \"%s\" [%d] on object \"%s\" [%d] was deleted"),
                        dci->getDescription().cstr(), dci->getId(), object->getName(), object->getId());
            }
            else
            {
               msg.setField(VID_RCC, RCC_INVALID_DCI_ID);
               debugPrintf(4, _T("DeleteDCIEntry: DCI %d at node %d not found"), dciId, object->getId());
            }
         }
         else  // User doesn't have DELETE rights on object
         {
            writeAuditLog(AUDIT_OBJECTS, false, object->getId(), _T("Access denied on clear DCI data"));
            msg.setField(VID_RCC, RCC_ACCESS_DENIED);
         }
      }
      else     // Object is not a node
      {
         msg.setField(VID_RCC, RCC_INCOMPATIBLE_OPERATION);
      }
   }
   else  // No object with given ID
   {
      msg.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   // Send response
   sendMessage(&msg);
}

/**
 * Force DCI data poll for given DCI
 */
void ClientSession::forceDCIPoll(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   // Get node id and check object class and access rights
   shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID));
   if (object != nullptr)
   {
      if (object->isDataCollectionTarget())
      {
         if (object->checkAccessRights(m_userId, OBJECT_ACCESS_READ))
         {
				uint32_t dciId = request.getFieldAsUInt32(VID_DCI_ID);
				debugPrintf(4, _T("ForceDCIPoll: request for DCI %d at node %d"), dciId, object->getId());
            shared_ptr<DCObject> dci = static_cast<DataCollectionOwner&>(*object).getDCObjectById(dciId, m_userId);
				if (dci != nullptr)
				{
				   if (dci->hasAccess(m_userId))
				   {
                  dci->requestForcePoll(m_id);
                  response.setField(VID_RCC, RCC_SUCCESS);
                  debugPrintf(4, _T("ForceDCIPoll: DCI %d at node %d"), dciId, object->getId());
                  writeAuditLog(AUDIT_OBJECTS, true, object->getId(), _T("Forced DCI poll initiated for DCI \"%s\" [%u]"), dci->getDescription().cstr(), dci->getId());
				   }
				   else  // User doesn't have access to this DCI
				   {
		            response.setField(VID_RCC, RCC_ACCESS_DENIED);
		            writeAuditLog(AUDIT_OBJECTS, false, object->getId(), _T("Access denied on forced poll for DCI \"%s\" [%u]"), dci->getDescription().cstr(), dci->getId());
				   }
				}
				else
				{
					response.setField(VID_RCC, RCC_INVALID_DCI_ID);
					debugPrintf(4, _T("ForceDCIPoll: DCI %d at node %d not found"), dciId, object->getId());
				}
         }
         else  // User doesn't have READ rights on object
         {
            response.setField(VID_RCC, RCC_ACCESS_DENIED);
            writeAuditLog(AUDIT_OBJECTS, false, object->getId(), _T("Access denied on forced DCI poll"));
         }
      }
      else     // Object is not a node
      {
         response.setField(VID_RCC, RCC_INCOMPATIBLE_OPERATION);
      }
   }
   else  // No object with given ID
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   sendMessage(response);
}

/**
 * Copy or move DCI from one node or template to another
 */
void ClientSession::copyDCI(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   // Get source and destination
   shared_ptr<NetObj> sourceObject = FindObjectById(request.getFieldAsUInt32(VID_SOURCE_OBJECT_ID));
   shared_ptr<NetObj> destinationObject = FindObjectById(request.getFieldAsUInt32(VID_DESTINATION_OBJECT_ID));
   if ((sourceObject != nullptr) && (destinationObject != nullptr))
   {
      // Check object types
      if ((sourceObject->isDataCollectionTarget() || (sourceObject->getObjectClass() == OBJECT_TEMPLATE)) &&
		    (destinationObject->isDataCollectionTarget() || (destinationObject->getObjectClass() == OBJECT_TEMPLATE)))
      {
         bool doMove = request.getFieldAsBoolean(VID_MOVE_FLAG);
         // Check access rights
         uint32_t sourceAccess = OBJECT_ACCESS_READ | OBJECT_ACCESS_READ_DC_CONFIG;
         if (doMove)
            sourceAccess |= OBJECT_ACCESS_MODIFY;
         if (request.getFieldAsUInt32(VID_NUM_ITEMS) > MAX_DCI_LIST_REQUEST_SIZE)
         {
            response.setField(VID_RCC, RCC_INVALID_ARGUMENT);
         }
         else if (sourceObject->checkAccessRights(m_userId, sourceAccess) && destinationObject->checkAccessRights(m_userId, OBJECT_ACCESS_MODIFY))
         {
            UINT32 i, *pdwItemList, dwNumItems;
            int iErrors = 0;

            // Get list of items to be copied/moved
            dwNumItems = request.getFieldAsUInt32(VID_NUM_ITEMS);
            pdwItemList = MemAllocArray<UINT32>(dwNumItems);
            request.getFieldAsInt32Array(VID_ITEM_LIST, dwNumItems, pdwItemList);

            // Copy items
            for(i = 0; i < dwNumItems; i++)
            {
               shared_ptr<DCObject> srcItem = static_cast<DataCollectionOwner&>(*sourceObject).getDCObjectById(pdwItemList[i], m_userId);
               if ((srcItem != nullptr) && srcItem->hasAccess(m_userId))
               {
                  DCObject *dstItem = srcItem->clone();
                  dstItem->setTemplateId(0, 0);
                  dstItem->changeBinding(CreateUniqueId(IDG_ITEM), static_pointer_cast<DataCollectionOwner>(destinationObject), false);
                  if (static_cast<DataCollectionOwner&>(*destinationObject).addDCObject(dstItem))
                  {
                     json_t *json = dstItem->toJson();
                     writeAuditLogWithValues(AUDIT_OBJECTS, true, destinationObject->getId(), nullptr, json, _T("Data collection configuration item [%u] on object %s copied from %s [%u]"),
                           dstItem->getId(), destinationObject->getName(), sourceObject->getName(), sourceObject->getId());
                     json_decref(json);
                     if (doMove)
                     {
                        // Delete original item
                        json = nullptr;
                        if (static_cast<DataCollectionOwner&>(*sourceObject).deleteDCObject(pdwItemList[i], true, m_userId, nullptr, &json))
                        {
                           writeAuditLogWithValues(AUDIT_OBJECTS, true, sourceObject->getId(), json, nullptr, _T("Data collection configuration item [%u] on object %s deleted (moved to %s [%u])"),
                                 pdwItemList[i], sourceObject->getName(), destinationObject->getName(), destinationObject->getId());
                        }
                        else
                        {
                           iErrors++;
                        }
                        json_decref(json);
                     }
                  }
                  else
                  {
                     delete dstItem;
                     iErrors++;
                  }
               }
               else
               {
                  iErrors++;
               }
            }

            // Cleanup
            MemFree(pdwItemList);
            if (!static_cast<DataCollectionOwner&>(*destinationObject).isDCIChangeProcessingDeferred() ||
                !m_openDataCollectionConfigurations.contains(destinationObject->getId()))
               static_cast<DataCollectionOwner&>(*destinationObject).applyDCIChanges(false);
            if (doMove &&
                (!static_cast<DataCollectionOwner&>(*sourceObject).isDCIChangeProcessingDeferred() ||
                 !m_openDataCollectionConfigurations.contains(sourceObject->getId())))
               static_cast<DataCollectionOwner&>(*sourceObject).applyDCIChanges(false);
            response.setField(VID_RCC, (iErrors == 0) ? RCC_SUCCESS : RCC_DCI_COPY_ERRORS);

            // Queue template/cluster update
            if ((destinationObject->getObjectClass() == OBJECT_TEMPLATE) || (destinationObject->getObjectClass() == OBJECT_CLUSTER))
               static_cast<DataCollectionOwner&>(*destinationObject).queueUpdate();
         }
         else  // User doesn't have enough rights on object(s)
         {
            response.setField(VID_RCC, RCC_ACCESS_DENIED);
         }
      }
      else     // Object(s) is not a node
      {
         response.setField(VID_RCC, RCC_INCOMPATIBLE_OPERATION);
      }
   }
   else  // No object(s) with given ID
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   sendMessage(response);
}

/**
 * Perform bulk update of DCI set
 */
void ClientSession::bulkDCIUpdate(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   // Get node id and check object class and access rights
   shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID));
   if (object != nullptr)
   {
      if (object->isDataCollectionTarget() || (object->getObjectClass() == OBJECT_TEMPLATE))
      {
         if (request.isFieldExist(VID_RETENTION_POLICY_ID) && !IsRetentionPolicyExist(request.getFieldAsUInt32(VID_RETENTION_POLICY_ID)))
         {
            response.setField(VID_RCC, RCC_INVALID_RETENTION_POLICY_ID);
         }
         else if (object->checkAccessRights(m_userId, OBJECT_ACCESS_MODIFY))
         {
            response.setField(VID_NUM_ITEMS, static_cast<DataCollectionOwner&>(*object).updateMultipleDCObjects(request, m_userId));
            if (!static_cast<DataCollectionOwner&>(*object).isDCIChangeProcessingDeferred() ||
                !m_openDataCollectionConfigurations.contains(object->getId()))
               static_cast<DataCollectionOwner&>(*object).applyDCIChanges(false);
            response.setField(VID_RCC, RCC_SUCCESS);
            writeAuditLog(AUDIT_OBJECTS, true, object->getId(), _T("Successful bulk DCI update"));
         }
         else  // User doesn't have MODIFY rights on object
         {
            response.setField(VID_RCC, RCC_ACCESS_DENIED);
            writeAuditLog(AUDIT_OBJECTS, false, object->getId(), _T("Access denied on DCI bulk update"));
         }
      }
      else     // Object is not a node
      {
         response.setField(VID_RCC, RCC_INCOMPATIBLE_OPERATION);
      }
   }
   else  // No object with given ID
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   sendMessage(response);
}

/**
 * Check if user has access to given DCI of given object through delegate object (object that displays
 * DCIs of other objects, like dashboard or network map). Delegate object must contain that DCI.
 */
bool ClientSession::checkDelegatedDciAccess(const NetObj& object, uint32_t delegateObjectId, uint32_t dciId, uint64_t additionalRights)
{
   shared_ptr<NetObj> delegateObject = FindObjectById(delegateObjectId);
   return (delegateObject != nullptr) && delegateObject->isDelegate() &&
          delegateObject->checkAccessRights(m_userId, OBJECT_ACCESS_READ) &&
          object.checkAccessRights(m_userId, OBJECT_ACCESS_DELEGATED_READ | additionalRights) &&
          delegateObject->getAsDelegate()->containsDci(dciId);
}

/**
 * Send list of thresholds for DCI
 */
void ClientSession::sendDCIThresholds(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   // Get node id and check object class and access rights
   shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID));
   if (object != nullptr)
   {
      if (object->checkAccessRights(m_userId, OBJECT_ACCESS_READ | OBJECT_ACCESS_READ_DC_CONFIG) ||
          checkDelegatedDciAccess(*object, request.getFieldAsUInt32(VID_DELEGATE_OBJECT_ID), request.getFieldAsUInt32(VID_DCI_ID), OBJECT_ACCESS_READ_DC_CONFIG))
      {
			if (object->isDataCollectionTarget())
			{
				shared_ptr<DCObject> dci = static_cast<DataCollectionTarget&>(*object).getDCObjectById(request.getFieldAsUInt32(VID_DCI_ID), m_userId);
				if ((dci != nullptr) && (dci->getType() == DCO_TYPE_ITEM))
				{
				   if (dci->hasAccess(m_userId))
				   {
                  static_cast<DCItem&>(*dci).fillMessageWithThresholds(&response);
                  response.setField(VID_RCC, RCC_SUCCESS);
				   }
				   else
				   {
			         response.setField(VID_RCC, RCC_ACCESS_DENIED);
				   }
				}
				else
				{
					response.setField(VID_RCC, RCC_INVALID_DCI_ID);
				}
         }
         else
         {
            response.setField(VID_RCC, RCC_INCOMPATIBLE_OPERATION);
         }
      }
      else
      {
         writeAuditLog(AUDIT_OBJECTS, false, object->getId(), L"Access denied on reading data collection configuration for object %s", object->getName());
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
      }
   }
   else  // No object with given ID
   {
		response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   sendMessage(response);
}

/**
 * Process results from aggregated SELECT statement for DCI data
 */
static void ProcessAggregatedDataSelectResults(DB_UNBUFFERED_RESULT hResult, ClientSession *session, uint32_t requestId)
{
   ByteStream data(32768);
   data.writeB(static_cast<int32_t>(0));  // Placeholder for number of rows
   data.writeB(static_cast<int16_t>(DCI_DT_FLOAT));  // Aggregated data is always double
   data.writeB(static_cast<uint16_t>(0x0002));  // Options: aggregated flag

   int32_t rows = 0;
   while(DBFetch(hResult))
   {
      rows++;
      data.writeB(DBGetFieldInt64(hResult, 0));   // Bucket timestamp
      data.writeB(DBGetFieldDouble(hResult, 1));  // Average
      data.writeB(DBGetFieldDouble(hResult, 2));  // Min
      data.writeB(DBGetFieldDouble(hResult, 3));  // Max
   }
   data.seek(0, SEEK_SET);
   data.writeB(rows);

   NXCP_MESSAGE *msg = CreateRawNXCPMessage(CMD_DCI_DATA, requestId, 0, data.buffer(), data.size(), nullptr, session->isCompressionEnabled());
   session->sendRawMessage(msg);
   MemFree(msg);
}

/**
 * Process results from a tier read against the hourly or daily aggregate table.
 *
 * For AVG/MIN/MAX the wire shape matches the raw single-value path: bucket_start_ms + double.
 * For MINMAX the row carries three doubles (avg, min, max) — the same shape as on-the-fly
 * bucketing — signaled by option bit 0x0002. Option bit 0x0008 indicates a trailing int32
 * sample_count is appended to every row (always set by tier reads — the client uses it for
 * hover tooltips and sample-weighted averages).
 */
static void ProcessTieredDataSelectResults(DB_UNBUFFERED_RESULT hResult, ClientSession *session, uint32_t requestId,
         DciAggregationFunction function)
{
   bool minmax = (function == DCI_HAGG_MINMAX);
   uint16_t options = (minmax ? 0x0002 : 0x0000) | 0x0008;

   ByteStream data(32768);
   data.writeB(static_cast<int32_t>(0));   // Placeholder for number of rows
   data.writeB(static_cast<int16_t>(DCI_DT_FLOAT));   // Tier values are always double
   data.writeB(options);

   int32_t rows = 0;
   while(DBFetch(hResult))
   {
      rows++;
      data.writeB(DBGetFieldInt64(hResult, 0));     // bucket_start (ms)
      data.writeB(DBGetFieldDouble(hResult, 1));    // single value (avg/min/max), or avg when minmax
      int sampleCountColumn;
      if (minmax)
      {
         data.writeB(DBGetFieldDouble(hResult, 2)); // min
         data.writeB(DBGetFieldDouble(hResult, 3)); // max
         sampleCountColumn = 4;
      }
      else
      {
         sampleCountColumn = 2;
      }
      data.writeB(static_cast<int32_t>(DBGetFieldLong(hResult, sampleCountColumn)));
   }
   data.seek(0, SEEK_SET);
   data.writeB(rows);

   NXCP_MESSAGE *msg = CreateRawNXCPMessage(CMD_DCI_DATA, requestId, 0, data.buffer(), data.size(), nullptr, session->isCompressionEnabled());
   session->sendRawMessage(msg);
   MemFree(msg);
}

/**
 * Process results from SELECT statement for DCI data
 */
static void ProcessDataSelectResults(DB_UNBUFFERED_RESULT hResult, ClientSession *session, uint32_t requestId,
         const shared_ptr<DCObject>& dci, HistoricalDataType historicalDataType, const TCHAR *dataColumn, const TCHAR *instance)
{
   int16_t dataType;
   switch(dci->getType())
   {
      case DCO_TYPE_ITEM:
         dataType = (historicalDataType == HDT_RAW) ? static_cast<DCItem&>(*dci).getDataType() : static_cast<DCItem&>(*dci).getTransformedDataType();
         break;
      case DCO_TYPE_TABLE:
         dataType = static_cast<DCTable&>(*dci).getColumnDataType(dataColumn);
         break;
      default:
         dataType = DCI_DT_STRING;
         break;
   }

   ByteStream data(32768);
   data.writeB(static_cast<int32_t>(0));  // Placeholder for number of rows
   data.writeB(dataType);
   data.writeB(static_cast<uint16_t>((historicalDataType == HDT_RAW_AND_PROCESSED) ? 1 : 0));   // Options

   // Fill memory block with records
   int32_t rows = 0;
   wchar_t textBuffer[MAX_DCI_STRING_VALUE];
   while(DBFetch(hResult))
   {
      rows++;
      data.writeB(DBGetFieldInt64(hResult, 0));
      if (dci->getType() == DCO_TYPE_ITEM)
      {
         switch(dataType)
         {
            case DCI_DT_INT:
               data.writeB(DBGetFieldLong(hResult, 1));
               break;
            case DCI_DT_UINT:
            case DCI_DT_COUNTER32:
               data.writeB(DBGetFieldULong(hResult, 1));
               break;
            case DCI_DT_INT64:
               data.writeB(DBGetFieldInt64(hResult, 1));
               break;
            case DCI_DT_UINT64:
            case DCI_DT_COUNTER64:
               data.writeB(DBGetFieldUInt64(hResult, 1));
               break;
            case DCI_DT_FLOAT:
               data.writeB(DBGetFieldDouble(hResult, 1));
               break;
            case DCI_DT_STRING:
               DBGetField(hResult, 1, textBuffer, MAX_DCI_STRING_VALUE);
               data.writeNXCPString(textBuffer);
               break;
         }

         if (historicalDataType == HDT_RAW_AND_PROCESSED)
         {
            DBGetField(hResult, 2, textBuffer, MAX_DCI_STRING_VALUE);
            data.writeNXCPString(textBuffer);
         }
      }
      else
      {
         char *encodedTable = DBGetFieldUTF8(hResult, 1, nullptr, 0);
         if (encodedTable != nullptr)
         {
            Table *table = Table::createFromPackedXML(encodedTable);
            if (table != nullptr)
            {
               int row = table->findRowByInstance(instance);
               int col = table->getColumnIndex(dataColumn);
               switch(dataType)
               {
                  case DCI_DT_INT:
                     data.writeB(table->getAsInt(row, col));
                     break;
                  case DCI_DT_UINT:
                  case DCI_DT_COUNTER32:
                     data.writeB(table->getAsUInt(row, col));
                     break;
                  case DCI_DT_INT64:
                     data.writeB(table->getAsInt64(row, col));
                     break;
                  case DCI_DT_UINT64:
                  case DCI_DT_COUNTER64:
                     data.writeB(table->getAsUInt64(row, col));
                     break;
                  case DCI_DT_FLOAT:
                     data.writeB(table->getAsDouble(row, col));
                     break;
                  case DCI_DT_STRING:
                     data.writeNXCPString(CHECK_NULL_EX(table->getAsString(row, col)));
                     break;
               }
               delete table;
            }
            MemFree(encodedTable);
         }
      }
   }
   data.seek(0, SEEK_SET);
   data.writeB(rows);

   // Prepare and send raw message with fetched data
   NXCP_MESSAGE *msg = CreateRawNXCPMessage(CMD_DCI_DATA, requestId, 0, data.buffer(), data.size(), nullptr, session->isCompressionEnabled());
   session->sendRawMessage(msg);
   MemFree(msg);
}

/**
 * Process results from SELECT statement for table DCI data with full tables as result
 */
static void ProcessTableDataSelectResults(DB_UNBUFFERED_RESULT hResult, ClientSession *session, uint32_t requestId)
{
   NXCPMessage msg(CMD_DCI_DATA, requestId);
   while(DBFetch(hResult))
   {
      char *encodedTable = DBGetFieldUTF8(hResult, 1, nullptr, 0);
      if (encodedTable != nullptr)
      {
         Table *table = Table::createFromPackedXML(encodedTable);
         if (table != nullptr)
         {
            msg.setField(VID_TIMESTAMP_MS, DBGetFieldInt64(hResult, 0));
            table->fillMessage(&msg, 0, -1);
            delete table;
            session->sendMessage(msg);
            msg.deleteAllFields();
         }
         MemFree(encodedTable);
      }
   }

   msg.setField(VID_TIMESTAMP_MS, static_cast<int64_t>(0));   // End of data indicator
   session->sendMessage(msg);
}

/**
 * Get collected data for table or simple DCI
 */
bool ClientSession::getCollectedDataFromDB(const NXCPMessage& request, NXCPMessage *response, const DataCollectionTarget& dcTarget, int dciType, HistoricalDataType historicalDataType)
{
	// Find DCI object
	shared_ptr<DCObject> dci = dcTarget.getDCObjectById(request.getFieldAsUInt32(VID_DCI_ID), 0);
	if (dci == nullptr)
	{
		response->setField(VID_RCC, RCC_INVALID_DCI_ID);
		return false;
	}

	if (!dci->hasAccess(m_userId))
	{
      response->setField(VID_RCC, RCC_ACCESS_DENIED);
      return false;
	}

	// DCI type in request should match actual DCI type
	// "full table" request type is only available for table DCIs
	// "raw" request type is only available for single value DCI
	if ((dci->getType() != dciType) || ((historicalDataType == HDT_FULL_TABLE) && (dciType != DCO_TYPE_TABLE)) ||
	    (((historicalDataType == HDT_RAW) || (historicalDataType == HDT_RAW_AND_PROCESSED)) && (dciType != DCO_TYPE_ITEM)))
	{
		response->setField(VID_RCC, RCC_INCOMPATIBLE_OPERATION);
		return false;
	}

	// Check that all required data present in message
	if ((dciType == DCO_TYPE_TABLE) && (historicalDataType != HDT_FULL_TABLE) && (!request.isFieldExist(VID_DATA_COLUMN) || !request.isFieldExist(VID_INSTANCE)))
	{
		response->setField(VID_RCC, RCC_INVALID_ARGUMENT);
		return false;
	}

	// Get request parameters
	uint32_t maxRows = request.getFieldAsUInt32(VID_MAX_ROWS);
	uint32_t maxDataPoints = request.getFieldAsUInt32(VID_MAX_DATA_POINTS);
	int64_t timeFrom = request.getFieldAsInt64(VID_TIME_FROM);
	int64_t timeTo = request.getFieldAsInt64(VID_TIME_TO);

	// Phase 4 tier dispatch: explicit tier + function selection (defaults: AUTO + AVG).
	// VID_TIME_FROM / VID_TIME_TO are already in milliseconds (matches Date.getTime() on Java side).
	DciTier requestedTier = static_cast<DciTier>(request.getFieldAsInt16(VID_DCI_TIER));
	DciAggregationFunction aggFunction = static_cast<DciAggregationFunction>(request.getFieldAsInt16(VID_DCI_AGG_FUNCTION));
	int autoSelectThreshold = ConfigReadInt(L"DataCollection.Aggregation.MaxAutoSelectPoints", 5000);
	// Hourly and daily tiers hold aggregates of processed values only, so requests for raw values are served from the raw tier
	DciTier resolvedTier = ResolveDciTier((historicalDataType == HDT_PROCESSED) ? requestedTier : DCI_TIER_RAW, *dci, dciType, timeFrom, timeTo,
	         dcTarget.getRuntimeFlags(), autoSelectThreshold);

	// Check if aggregation is applicable (only for numeric single-value DCIs, raw values are checked by their own
	// data type, raw and processed values together are not aggregated)
	bool useAggregation = (maxDataPoints > 0) && (dciType == DCO_TYPE_ITEM) &&
	   (((historicalDataType == HDT_PROCESSED) && (static_cast<DCItem&>(*dci).getTransformedDataType() != DCI_DT_STRING)) ||
	    ((historicalDataType == HDT_RAW) && (static_cast<DCItem&>(*dci).getDataType() != DCI_DT_STRING))) &&
	   (timeFrom != 0) && (timeTo != 0) && (timeTo > timeFrom) &&
	   (resolvedTier == DCI_TIER_RAW);

	if ((maxRows == 0) || (maxRows > MAX_DCI_DATA_RECORDS))
		maxRows = MAX_DCI_DATA_RECORDS;

	// If only last value requested, try to get it from cache first
	if ((maxRows == 1) && (timeTo == 0) && (historicalDataType == HDT_PROCESSED))
	{
	   debugPrintf(7, _T("getCollectedDataFromDB: maxRows set to 1, will try to read cached value"));

      TCHAR dataColumn[MAX_COLUMN_NAME] = _T("");
      ItemValue value;

	   if (dciType == DCO_TYPE_ITEM)
	   {
	      ItemValue *v = static_cast<DCItem&>(*dci).getInternalLastValue();
	      if (v == nullptr)
	         goto read_from_db;
	      value = *v;
	      delete v;
	   }
	   else
	   {
         request.getFieldAsString(VID_DATA_COLUMN, dataColumn, MAX_COLUMN_NAME);
         shared_ptr<Table> t = static_cast<DCTable&>(*dci).getLastValue();
         if (t == nullptr)
            goto read_from_db;

         int column = t->getColumnIndex(dataColumn);
         if (column == -1)
            goto read_from_db;

         wchar_t instance[256];
         request.getFieldAsString(VID_INSTANCE, instance, 256);
         int row = t->findRowByInstance(instance);

         switch(static_cast<DCTable*>(dci.get())->getColumnDataType(dataColumn))
         {
            case DCI_DT_INT:
               value = (row != -1) ? t->getAsInt(row, column) : (int32_t)0;
               break;
            case DCI_DT_UINT:
            case DCI_DT_COUNTER32:
               value = (row != -1) ? t->getAsUInt(row, column) : (uint32_t)0;
               break;
            case DCI_DT_INT64:
               value = (row != -1) ? t->getAsInt64(row, column) : (int64_t)0;
               break;
            case DCI_DT_UINT64:
            case DCI_DT_COUNTER64:
               value = (row != -1) ? t->getAsUInt64(row, column) : (uint64_t)0;
               break;
            case DCI_DT_FLOAT:
               value = (row != -1) ? t->getAsDouble(row, column) : (double)0;
               break;
            case DCI_DT_STRING:
               value = (row != -1) ? t->getAsString(row, column) : _T("");
               break;
         }
	   }

      // Send CMD_REQUEST_COMPLETED message
      response->setField(VID_RCC, RCC_SUCCESS);
      if (dciType == DCO_TYPE_ITEM)
      {
         DCItem* dciItem = static_cast<DCItem*>(dci.get());
         dciItem->fillMessageWithThresholds(response);
         response->setField(VID_CURRENT_SEVERITY, dciItem->getThresholdSeverity());
         response->setField(VID_UNITS_NAME, dciItem->getUnitName());
         response->setField(VID_MULTIPLIER, dciItem->getMultiplier());
         response->setField(VID_USE_MULTIPLIER, dciItem->getUseMultiplier());
         response->setField(VID_MAPPING_TABLE_ID, dciItem->getMappingTableId());
      }
      response->setField(VID_DCI_NAME, dci->getName());
      response->setField(VID_DESCRIPTION, dci->getDescription());
      int dataSource = dci->getDataSource();
      response->setField(VID_POLLING_INTERVAL, ((dataSource != DS_PUSH_AGENT) && (dataSource != DS_OTLP) && (dataSource != DS_COMPUTED)) ? dci->getEffectivePollingInterval() : 0);
      response->setField(VID_STORE_CHANGES_ONLY, dci->isStoreChangesOnly());
      response->setField(VID_DCI_STATUS, static_cast<uint16_t>(dci->getStatus()));
      response->setField(VID_ERROR_COUNT, dci->getErrorCount());
      response->setField(VID_LAST_COLLECTION_ERROR, static_cast<uint16_t>(dci->getLastCollectionError()));
      response->setField(VID_DCI_TIER_USED, static_cast<int16_t>(DCI_TIER_RAW));
      sendMessage(response);

      int16_t dataType;
      switch(dciType)
      {
         case DCO_TYPE_ITEM:
            dataType = static_cast<DCItem*>(dci.get())->getTransformedDataType();
            break;
         case DCO_TYPE_TABLE:
            dataType = static_cast<DCTable*>(dci.get())->getColumnDataType(dataColumn);
            break;
         default:
            dataType = DCI_DT_STRING;
            break;
      }

      ByteStream data(4096);
      data.writeB(static_cast<int32_t>(1));  // Number of rows
      data.writeB(dataType);
      data.writeB(static_cast<uint16_t>(0));   // Options

      data.writeB(dci->getLastPollTime().asMilliseconds());
      switch(dataType)
      {
         case DCI_DT_INT:
            data.writeB(value.getInt32());
            break;
         case DCI_DT_UINT:
         case DCI_DT_COUNTER32:
            data.writeB(value.getUInt32());
            break;
         case DCI_DT_INT64:
            data.writeB(value.getInt64());
            break;
         case DCI_DT_UINT64:
         case DCI_DT_COUNTER64:
            data.writeB(value.getUInt64());
            break;
         case DCI_DT_FLOAT:
            data.writeB(value.getDouble());
            break;
         case DCI_DT_STRING:
            data.writeNXCPString(value.getString());
            break;
      }

      // Prepare and send raw message with fetched data
      NXCP_MESSAGE *msg = CreateRawNXCPMessage(CMD_DCI_DATA, request.getId(), 0, data.buffer(), data.size(), nullptr, isCompressionEnabled());
      sendRawMessage(msg);
      MemFree(msg);

      return true;
	}

read_from_db:
   debugPrintf(7, _T("getCollectedDataFromDB: will read from database (maxRows = %u, tier = %d)"), maxRows, static_cast<int>(resolvedTier));

   TCHAR condition[256] = _T("");
	if (resolvedTier != DCI_TIER_RAW)
	{
      // Tier reads use bucket_start. On TSDB the unified views expose it as timestamptz;
      // on other backends the per-object aggregate tables store it as BIGINT (ms).
      if (g_dbSyntax == DB_SYNTAX_TSDB)
      {
         if (timeFrom != 0)
            _tcscpy(condition, _T(" AND bucket_start>=ms_to_timestamptz(?)"));
         if (timeTo != 0)
            _tcscat(condition, _T(" AND bucket_start<=ms_to_timestamptz(?)"));
      }
      else
      {
         if (timeFrom != 0)
            _tcscpy(condition, _T(" AND bucket_start>=?"));
         if (timeTo != 0)
            _tcscat(condition, _T(" AND bucket_start<=?"));
      }
	}
	else if ((g_dbSyntax == DB_SYNTAX_TSDB) && (g_flags & AF_SINGLE_TABLE_PERF_DATA))
	{
      if (timeFrom != 0)
         _tcscpy(condition, (dciType == DCO_TYPE_TABLE) ? _T(" AND tdata_timestamp>=ms_to_timestamptz(?)") : _T(" AND idata_timestamp>=ms_to_timestamptz(?)"));
      if (timeTo != 0)
         _tcscat(condition, (dciType == DCO_TYPE_TABLE) ? _T(" AND tdata_timestamp<=ms_to_timestamptz(?)") : _T(" AND idata_timestamp<=ms_to_timestamptz(?)"));
	}
	else
	{
      if (timeFrom != 0)
         _tcscpy(condition, (dciType == DCO_TYPE_TABLE) ? _T(" AND tdata_timestamp>=?") : _T(" AND idata_timestamp>=?"));
      if (timeTo != 0)
         _tcscat(condition, (dciType == DCO_TYPE_TABLE) ? _T(" AND tdata_timestamp<=?") : _T(" AND idata_timestamp<=?"));
	}

	bool success = false;
	DB_HANDLE hdb = DBConnectionPoolAcquireConnection();

	DB_STATEMENT hStmt;
	if (resolvedTier != DCI_TIER_RAW)
	{
	   hStmt = PrepareTieredDataSelect(hdb, dcTarget.getId(), resolvedTier, aggFunction, maxRows, condition);
	}
	else if (useAggregation)
	{
	   hStmt = PrepareAggregatedDataSelect(hdb, *dci, CalculateAggregationBucketSize(timeFrom, timeTo, maxDataPoints), historicalDataType, condition);
	}
	else
	{
	   hStmt = PrepareDataSelect(hdb, *dci, maxRows, historicalDataType, condition);
	}

	if (hStmt != nullptr)
	{
		TCHAR dataColumn[MAX_COLUMN_NAME] = _T("");
      TCHAR instance[256];

		int pos = 1;
		DBBind(hStmt, pos++, DB_SQLTYPE_INTEGER, dci->getId());
		if (dciType == DCO_TYPE_TABLE)
		{
			request.getFieldAsString(VID_DATA_COLUMN, dataColumn, MAX_COLUMN_NAME);
         request.getFieldAsString(VID_INSTANCE, instance, 256);
		}
		if (timeFrom != 0)
			DBBind(hStmt, pos++, DB_SQLTYPE_BIGINT, timeFrom);
		if (timeTo != 0)
			DBBind(hStmt, pos++, DB_SQLTYPE_BIGINT, timeTo);

		DB_UNBUFFERED_RESULT hResult = DBSelectPreparedUnbuffered(hStmt);
		if (hResult != nullptr)
		{
			// Send CMD_REQUEST_COMPLETED message
			response->setField(VID_RCC, RCC_SUCCESS);
	      if (dciType == DCO_TYPE_ITEM)
	      {
	         DCItem* dciItem = static_cast<DCItem*>(dci.get());
	         dciItem->fillMessageWithThresholds(response);
	         response->setField(VID_CURRENT_SEVERITY, dciItem->getThresholdSeverity());
	         response->setField(VID_UNITS_NAME, dciItem->getUnitName());
	         response->setField(VID_MULTIPLIER, dciItem->getMultiplier());
	         response->setField(VID_USE_MULTIPLIER, dciItem->getUseMultiplier());
	         response->setField(VID_MAPPING_TABLE_ID, dciItem->getMappingTableId());
	      }
	      response->setField(VID_DCI_NAME, dci->getName());
	      response->setField(VID_DESCRIPTION, dci->getDescription());
	      int dataSource = dci->getDataSource();
	      response->setField(VID_POLLING_INTERVAL, ((dataSource != DS_PUSH_AGENT) && (dataSource != DS_OTLP) && (dataSource != DS_COMPUTED)) ? dci->getEffectivePollingInterval() : 0);
	      response->setField(VID_STORE_CHANGES_ONLY, dci->isStoreChangesOnly());
	      response->setField(VID_DCI_STATUS, static_cast<uint16_t>(dci->getStatus()));
	      response->setField(VID_ERROR_COUNT, dci->getErrorCount());
	      response->setField(VID_LAST_COLLECTION_ERROR, static_cast<uint16_t>(dci->getLastCollectionError()));
	      response->setField(VID_DCI_TIER_USED, static_cast<int16_t>(resolvedTier));
	      sendMessage(response);

			if (resolvedTier != DCI_TIER_RAW)
			   ProcessTieredDataSelectResults(hResult, this, request.getId(), aggFunction);
			else if (useAggregation)
			   ProcessAggregatedDataSelectResults(hResult, this, request.getId());
			else if (historicalDataType == HDT_FULL_TABLE)
            ProcessTableDataSelectResults(hResult, this, request.getId());
			else
			   ProcessDataSelectResults(hResult, this, request.getId(), dci, historicalDataType, dataColumn, instance);

		   DBFreeResult(hResult);
		}
		else
		{
			response->setField(VID_RCC, RCC_DB_FAILURE);
		}
		DBFreeStatement(hStmt);
	}
	else
	{
		response->setField(VID_RCC, RCC_DB_FAILURE);
	}
	DBConnectionPoolReleaseConnection(hdb);
	return success;
}

/**
 * Get attributes of samples of a DCI that have non-default attributes (quality, bounds, completeness, method) within
 * time range given in milliseconds. Samples are sent as JSON array in field VID_JSON_DOCUMENT.
 */
void ClientSession::getDciSampleAttributes(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   uint32_t dciId = request.getFieldAsUInt32(VID_DCI_ID);
   shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID));
   if (object == nullptr)
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }
   else if (!object->checkAccessRights(m_userId, OBJECT_ACCESS_READ) && !checkDelegatedDciAccess(*object, request.getFieldAsUInt32(VID_DELEGATE_OBJECT_ID), dciId))
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }
   else if (!object->isDataCollectionTarget() || (static_cast<DataCollectionTarget&>(*object).getDCObjectById(dciId, m_userId) == nullptr))
   {
      response.setField(VID_RCC, RCC_INVALID_DCI_ID);
   }
   else
   {
      json_t *samples = ReadSampleAttributesAsJson(dciId, request.getFieldAsInt64(VID_TIME_FROM), request.getFieldAsInt64(VID_TIME_TO), 100000);
      if (samples != nullptr)
      {
         response.setField(VID_RCC, RCC_SUCCESS);
         response.setField(VID_JSON_DOCUMENT, samples);
         json_decref(samples);
      }
      else
      {
         response.setField(VID_RCC, RCC_DB_FAILURE);
      }
   }
   sendMessage(response);
}

/**
 * Get collected data
 */
void ClientSession::getCollectedData(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
	bool success = false;

   shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID));
   if (object != nullptr)
   {
		if (object->checkAccessRights(m_userId, OBJECT_ACCESS_READ) ||
		    checkDelegatedDciAccess(*object, request.getFieldAsUInt32(VID_DELEGATE_OBJECT_ID), request.getFieldAsUInt32(VID_DCI_ID)))
		{
			if (object->isDataCollectionTarget())
			{
				if (!(g_flags & AF_DB_CONNECTION_LOST))
				{
					success = getCollectedDataFromDB(request, &response, static_cast<DataCollectionTarget&>(*object),
					         DCO_TYPE_ITEM, static_cast<HistoricalDataType>(request.getFieldAsInt16(VID_HISTORICAL_DATA_TYPE)));
				}
				else
				{
					response.setField(VID_RCC, RCC_DB_CONNECTION_LOST);
				}
			}
			else
			{
				response.setField(VID_RCC, RCC_INCOMPATIBLE_OPERATION);
			}
		}
		else
		{
			response.setField(VID_RCC, RCC_ACCESS_DENIED);
		}
   }
   else  // No object with given ID
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   // Send response
   if (!success)
      sendMessage(response);
}

/**
 * Get collected data for table DCI
 */
void ClientSession::getTableCollectedData(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
	bool success = false;

   shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID));
   if (object != nullptr)
   {
		if (object->checkAccessRights(m_userId, OBJECT_ACCESS_READ) ||
		    checkDelegatedDciAccess(*object, request.getFieldAsUInt32(VID_DELEGATE_OBJECT_ID), request.getFieldAsUInt32(VID_DCI_ID)))
		{
			if (object->isDataCollectionTarget())
			{
				if (!(g_flags & AF_DB_CONNECTION_LOST))
				{
					success = getCollectedDataFromDB(request, &response, static_cast<DataCollectionTarget&>(*object),
					         DCO_TYPE_TABLE, static_cast<HistoricalDataType>(request.getFieldAsInt16(VID_HISTORICAL_DATA_TYPE)));
				}
				else
				{
					response.setField(VID_RCC, RCC_DB_CONNECTION_LOST);
				}
			}
			else
			{
				response.setField(VID_RCC, RCC_INCOMPATIBLE_OPERATION);
			}
		}
		else
		{
			response.setField(VID_RCC, RCC_ACCESS_DENIED);
		}
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

	if (!success)
      sendMessage(response);
}

/**
 * Send latest collected values for all DCIs of given node
 */
void ClientSession::getDataCollectionSummary(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   shared_ptr<NetObj> delegateObject = FindObjectById(request.getFieldAsUInt32(VID_MAP_ID), OBJECT_NETWORKMAP);

   // Get node id and check object class and access rights
   shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID));
   if (object != nullptr)
   {
      if (object->checkAccessRights(m_userId, OBJECT_ACCESS_READ) ||
               (delegateObject != nullptr && object->checkAccessRights(m_userId, OBJECT_ACCESS_DELEGATED_READ) &&
               delegateObject->checkAccessRights(m_userId, OBJECT_ACCESS_READ) &&
               request.getFieldAsBoolean(VID_OBJECT_TOOLTIP_ONLY) &&
               delegateObject->getAsDelegate()->containsObject(object)))
      {
         if (object->isDataCollectionTarget() || (object->getObjectClass() == OBJECT_TEMPLATE))
         {
            response.setField(VID_RCC,
               static_cast<DataCollectionTarget&>(*object).getDataCollectionSummary(&response,
                  request.getFieldAsBoolean(VID_OBJECT_TOOLTIP_ONLY),
                  request.getFieldAsBoolean(VID_OVERVIEW_ONLY),
                  request.getFieldAsBoolean(VID_INCLUDE_NOVALUE_OBJECTS),
                  m_userId));
         }
         else
         {
            response.setField(VID_RCC, RCC_INCOMPATIBLE_OPERATION);
         }
      }
      else
      {
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
      }
   }
   else  // No object with given ID
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   sendMessage(response);
}

/**
 * Send latest collected values for all DCIs from given list.
 * Inaccessible or missing DCIs are skipped; error is returned only for invalid list size.
 */
void ClientSession::getLastValuesByDciId(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   int size = request.getFieldAsInt32(VID_NUM_ITEMS);
   if ((size < 0) || (size > MAX_DCI_LIST_REQUEST_SIZE))
   {
      response.setField(VID_RCC, RCC_INVALID_ARGUMENT);
      sendMessage(response);
      return;
   }

   uint32_t incomingIndex = VID_DCI_VALUES_BASE;
   uint32_t outgoingIndex = VID_DCI_VALUES_BASE;
   for(int i = 0; i < size; i++, incomingIndex += 10)
   {
      shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(incomingIndex));
      if (object != nullptr)
      {
         if (object->checkAccessRights(m_userId, OBJECT_ACCESS_READ) ||
             checkDelegatedDciAccess(*object, request.getFieldAsUInt32(incomingIndex + 2), request.getFieldAsUInt32(incomingIndex + 1)))
         {
            if (object->isDataCollectionTarget())
            {
               uint32_t dciID = request.getFieldAsUInt32(incomingIndex + 1);
               shared_ptr<DCObject> dcoObj = static_cast<DataCollectionTarget&>(*object).getDCObjectById(dciID, m_userId);
               if (dcoObj == nullptr)
                  continue;

               SharedString column = request.getFieldAsSharedString(incomingIndex + 3);
               SharedString instance = request.getFieldAsSharedString(incomingIndex + 4);
               dcoObj->fillLastValueSummaryMessage(&response, outgoingIndex, column, instance);
               outgoingIndex += 50;
            }
         }
      }
   }

   response.setField(VID_NUM_ITEMS, (outgoingIndex - VID_DCI_VALUES_BASE) / 50);
   response.setField(VID_RCC, RCC_SUCCESS);

   sendMessage(response);
}

/**
 * Send tooltip visible latest collected values for all nodes
 * Error message will never be returned. Will be returned only
 * possible DCI values.
 */
void ClientSession::getTooltipLastValues(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   IntegerArray<uint32_t> nodes;
   request.getFieldAsInt32Array(VID_OBJECT_LIST, &nodes);
   uint32_t index = VID_DCI_VALUES_BASE;
   for(int i = 0; i < nodes.size(); i++)
   {
      shared_ptr<NetObj> object = FindObjectById(nodes.get(i));
      if (object != nullptr)
      {
         if (object->checkAccessRights(m_userId, OBJECT_ACCESS_READ))
         {
            if (object->isDataCollectionTarget())
            {
               static_cast<DataCollectionTarget&>(*object).getTooltipLastValues(&response, m_userId, &index);
            }
         }
      }
   }

   response.setField(VID_NUM_ITEMS, (index - VID_DCI_VALUES_BASE) / 50);
   response.setField(VID_RCC, RCC_SUCCESS);

   sendMessage(response);
}

/**
 * Send latest collected value for given table DCI of given node
 */
void ClientSession::getTableLastValue(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   // Get node id and check object class and access rights
   shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID));
   if (object != nullptr)
   {
      if (object->checkAccessRights(m_userId, OBJECT_ACCESS_READ))
      {
         if (object->isDataCollectionTarget())
         {
				response.setField(VID_RCC, static_cast<DataCollectionTarget&>(*object).getTableLastValue(request.getFieldAsUInt32(VID_DCI_ID), m_userId, &response));
         }
         else
         {
            response.setField(VID_RCC, RCC_INCOMPATIBLE_OPERATION);
         }
      }
      else
      {
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
      }
   }
   else  // No object with given ID
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   sendMessage(response);
}

/**
 * Send latest collected value for given DCI (table or single valued) of given node
 */
void ClientSession::getLastValue(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   // Get node id and check object class and access rights
   shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID));
   if (object != nullptr)
   {
      if (object->checkAccessRights(m_userId, OBJECT_ACCESS_READ))
      {
         if (object->isDataCollectionTarget())
         {
            response.setField(VID_RCC, static_cast<DataCollectionTarget&>(*object).getDciLastValue(request.getFieldAsUInt32(VID_DCI_ID), m_userId, &response));
         }
         else
         {
            response.setField(VID_RCC, RCC_INCOMPATIBLE_OPERATION);
         }
      }
      else
      {
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
      }
   }
   else  // No object with given ID
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   sendMessage(response);
}

/**
 * Get agent data reconciliation status for a node
 */
void ClientSession::getReconciliationStatus(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID), OBJECT_NODE);
   if (object != nullptr)
   {
      if (object->checkAccessRights(m_userId, OBJECT_ACCESS_READ))
      {
         if (!static_cast<Node&>(*object).fillReconciliationStatusMessage(&response))
            response.setField(VID_RECONCILIATION_ACTIVE, false);   // node never reported reconciliation status
         response.setField(VID_RCC, RCC_SUCCESS);
      }
      else
      {
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   sendMessage(response);
}

/**
 * Get event processing policy
 */
void ClientSession::getEventProcessingPolicy(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   // Without VID_CHAIN_ID the request loads the chain registry; with it, the rules of one chain
   bool singleChain = request.isFieldExist(VID_CHAIN_ID);
   uint32_t chainId = request.getFieldAsUInt32(VID_CHAIN_ID);

   // A user without the global EPP right may still read chains they have chain-level access to
   bool globalRights = checkSystemAccessRights(SYSTEM_ACCESS_EPP);
   EventProcessingPolicy *epp = GetEventProcessingPolicy();
   uint32_t rcc = singleChain ? epp->fillChainLoadResponse(&response, chainId, m_userId, globalRights) : epp->fillChainRegistry(&response, m_userId, globalRights);
   response.setField(VID_RCC, rcc);
   if (rcc == RCC_SUCCESS)
      writeAuditLog(AUDIT_SYSCFG, true, 0, _T("Open event processing policy"));
   else if (rcc == RCC_ACCESS_DENIED)
      writeAuditLog(AUDIT_SYSCFG, false, 0, _T("Access denied on opening event processing policy"));

   sendMessage(response);

   if ((rcc == RCC_SUCCESS) && singleChain)
      epp->sendChainRules(this, request.getId(), chainId);
}

/**
 * Maximum number of uploaded or deleted rules in a single event processing policy save request
 */
#define MAX_EPP_SAVE_RULE_COUNT  65536

/**
 * Save event processing policy (optimistic concurrency)
 */
void ClientSession::saveEventProcessingPolicy(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   // Request is validated before any upload state is touched, so a rejected request leaves an upload
   // in progress intact. Each save request covers exactly one existing chain; a request without
   // VID_CHAIN_ID is malformed rather than a main chain save, so a stale client cannot overwrite
   // the main chain by accident.
   uint32_t chainId = request.getFieldAsUInt32(VID_CHAIN_ID);
   uint32_t rcc = request.isFieldExist(VID_CHAIN_ID) ? GetEventProcessingPolicy()->checkChainEditAccess(chainId, m_userId) : RCC_INVALID_ARGUMENT;
   if (rcc != RCC_SUCCESS)
   {
      if (rcc == RCC_INVALID_ARGUMENT)
         debugPrintf(4, L"saveEventProcessingPolicy: chain ID %s", request.isFieldExist(VID_CHAIN_ID) ? L"refers to unknown chain" : L"missing");
      else if (rcc == RCC_ACCESS_DENIED)
         writeAuditLog(AUDIT_SYSCFG, false, 0, L"Access denied on event processing policy change");
      response.setField(VID_RCC, rcc);
      sendMessage(response);
      return;
   }

   uint32_t expectedRuleCount = request.getFieldAsUInt32(VID_NUM_RULES);
   uint32_t deletedRuleCount = request.getFieldAsUInt32(VID_DELETED_RULE_COUNT);
   if ((expectedRuleCount > MAX_EPP_SAVE_RULE_COUNT) || (deletedRuleCount > MAX_EPP_SAVE_RULE_COUNT))
   {
      debugPrintf(4, L"saveEventProcessingPolicy: rule count %u or deleted rule count %u exceeds limit", expectedRuleCount, deletedRuleCount);
      response.setField(VID_RCC, RCC_INVALID_ARGUMENT);
      sendMessage(response);
      return;
   }

   // Accepted request replaces any upload in progress
   InterlockedAnd(&m_flags, ~CSF_EPP_UPLOAD);
   m_eppChainId = chainId;
   m_eppBaseVersion = request.getFieldAsUInt32(VID_BASE_VERSION);
   m_eppExpectedRuleCount = expectedRuleCount;
   m_eppRuleList.clear();

   MemFree(m_eppDeletedRules);
   m_eppDeletedRuleCount = deletedRuleCount;
   if (m_eppDeletedRuleCount > 0)
   {
      m_eppDeletedRules = MemAllocArray<DeletedRuleInfo>(m_eppDeletedRuleCount);
      for (uint32_t i = 0; i < m_eppDeletedRuleCount; i++)
      {
         m_eppDeletedRules[i].guid = request.getFieldAsGUID(VID_DELETED_RULE_LIST_BASE + i * 2);
         m_eppDeletedRules[i].version = request.getFieldAsUInt32(VID_DELETED_RULE_LIST_BASE + i * 2 + 1);
      }
   }
   else
   {
      m_eppDeletedRules = nullptr;
   }

   if (m_eppExpectedRuleCount == 0)
   {
      // Special case: clearing policy or just deleting rules
      finishEPPSave(request.getId());
   }
   else
   {
      m_eppRequestId = request.getId();
      InterlockedOr(&m_flags, CSF_EPP_UPLOAD);
      response.setField(VID_RCC, RCC_SUCCESS);
      debugPrintf(5, _T("Accepted EPP upload request for %u rules in chain %u (base version %u)"), m_eppExpectedRuleCount, m_eppChainId, m_eppBaseVersion);
      sendMessage(response);
   }
}

/**
 * Process EPP rule received from client. Records carry the request ID of the CMD_SAVE_EPP message
 * that started the upload; records belonging to any other save request are rejected.
 */
void ClientSession::processEventProcessingPolicyRecord(const NXCPMessage& request)
{
   if ((getFlags() & CSF_EPP_UPLOAD) && (request.getId() == m_eppRequestId))
   {
      if (m_eppRuleList.size() < m_eppExpectedRuleCount)
      {
         m_eppRuleList.add(make_shared<EPRule>(request, GetEventProcessingPolicy()->getChainName(m_eppChainId).cstr()));
         if (m_eppRuleList.size() == m_eppExpectedRuleCount)
         {
            InterlockedAnd(&m_flags, ~CSF_EPP_UPLOAD);
            finishEPPSave(request.getId());
         }
      }
   }
   else
   {
      if (getFlags() & CSF_EPP_UPLOAD)
         debugPrintf(4, L"processEventProcessingPolicyRecord: record with request ID %u does not belong to current upload (request ID %u)", request.getId(), m_eppRequestId);
      NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
      response.setField(VID_RCC, RCC_OUT_OF_STATE_REQUEST);
      sendMessage(response);
   }
}

/**
 * Finish EPP save of one chain with optimistic concurrency merge. Other chains are not touched.
 */
void ClientSession::finishEPPSave(uint32_t requestId)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, requestId);

   EventProcessingPolicy *epp = GetEventProcessingPolicy();
   json_t *oldVersion = epp->toJson();

   // Every uploaded rule must belong to the chain being saved
   uint32_t rcc = RCC_SUCCESS;
   for (int i = 0; (i < m_eppRuleList.size()) && (rcc == RCC_SUCCESS); i++)
   {
      uint32_t chainId = m_eppRuleList.get(i)->getChainId();
      if (chainId != m_eppChainId)
      {
         debugPrintf(4, L"finishEPPSave: rule %s belongs to chain %u but chain %u is being saved",
            m_eppRuleList.get(i)->getGuid().toString().cstr(), chainId, m_eppChainId);
         rcc = RCC_INVALID_ARGUMENT;
      }
   }

   // Every chain call must target an existing chain (the target may have been deleted since the client loaded the rules),
   // and without the global EPP right a rule may only call chains the user can read
   if (rcc == RCC_SUCCESS)
   {
      rcc = epp->checkChainCallAccess(m_eppRuleList, m_userId);
      if (rcc == RCC_ACCESS_DENIED)
         writeAuditLog(AUDIT_SYSCFG, false, 0, L"Access denied on adding event processing policy chain call");
   }

   ObjectArray<EPPConflict> conflicts(0, 16, Ownership::True);
   uint32_t newVersion = 0;
   if (rcc == RCC_SUCCESS)
   {
      rcc = epp->saveWithMerge(m_eppChainId, m_eppBaseVersion, m_eppRuleList, false,
         m_eppDeletedRuleCount, m_eppDeletedRules, m_userId, &conflicts, &newVersion, nullptr);
      if (rcc == RCC_ACCESS_DENIED)
         writeAuditLog(AUDIT_SYSCFG, false, 0, L"Access denied on moving event processing policy rule from another chain to chain [%u]", m_eppChainId);
   }

   response.setField(VID_RCC, rcc);
   if ((rcc == RCC_SUCCESS) || (rcc == RCC_EPP_CONFLICT))
      response.setField(VID_EPP_VERSION, newVersion);   // New chain version on success, current server version on conflict

   if (rcc == RCC_SUCCESS)
   {
      epp->fillRuleVersions(&response, m_eppChainId);  // Send updated rule versions for client sync
      json_t *newVersionJson = epp->toJson();
      writeAuditLogWithValues(AUDIT_SYSCFG, true, 0, oldVersion, newVersionJson, _T("Event processing policy updated"));
      json_decref(newVersionJson);
   }
   else if (rcc == RCC_EPP_CONFLICT)
   {
      response.setField(VID_CONFLICT_COUNT, static_cast<uint32_t>(conflicts.size()));
      for (int i = 0; i < conflicts.size(); i++)
      {
         conflicts.get(i)->fillMessage(&response, VID_CONFLICT_LIST_BASE + i * 20);
      }
      writeAuditLog(AUDIT_SYSCFG, false, 0, _T("Event processing policy save conflict"));
   }

   json_decref(oldVersion);

   // Cleanup - shared_ptr handles memory management automatically
   m_eppRuleList.clear();
   MemFreeAndNull(m_eppDeletedRules);
   m_eppDeletedRuleCount = 0;

   sendMessage(response);
}

/**
 * Read chain ACL from request into given array
 */
static void ReadEppChainAcl(const NXCPMessage& request, StructArray<ACL_ELEMENT> *acl)
{
   uint32_t aclSize = request.getFieldAsUInt32(VID_ACL_SIZE);
   for (uint32_t i = 0; i < aclSize; i++)
   {
      ACL_ELEMENT element;
      element.userId = request.getFieldAsUInt32(VID_ACL_USER_BASE + i);
      element.accessRights = request.getFieldAsUInt32(VID_ACL_RIGHTS_BASE + i);
      acl->add(element);
   }
}

/**
 * Create event processing policy chain. Response carries ID and GUID of the new chain.
 */
void ClientSession::createEppChain(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   if (m_systemAccessRights & SYSTEM_ACCESS_EPP)
   {
      wchar_t name[64];
      request.getFieldAsString(VID_NAME, name, 64);
      wchar_t *description = request.getFieldAsString(VID_DESCRIPTION);
      StructArray<ACL_ELEMENT> acl;
      ReadEppChainAcl(request, &acl);

      uint32_t chainId;
      uuid chainGuid;
      uint32_t rcc = GetEventProcessingPolicy()->createChain(name, description, acl, &chainId, &chainGuid);
      if (rcc == RCC_SUCCESS)
      {
         response.setField(VID_CHAIN_ID, chainId);
         response.setField(VID_CHAIN_GUID, chainGuid);
         writeAuditLog(AUDIT_SYSCFG, true, 0, L"Event processing policy chain \"%s\" created", name);
      }
      response.setField(VID_RCC, rcc);
      MemFree(description);
   }
   else
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
      writeAuditLog(AUDIT_SYSCFG, false, 0, L"Access denied on event processing policy chain creation");
   }

   sendMessage(response);
}

/**
 * Modify name and description of event processing policy chain; ACL is replaced when VID_ACL_SIZE is present
 * and kept otherwise. The main chain (ID 0) cannot be modified.
 */
void ClientSession::modifyEppChain(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   if (m_systemAccessRights & SYSTEM_ACCESS_EPP)
   {
      wchar_t name[64];
      request.getFieldAsString(VID_NAME, name, 64);
      wchar_t *description = request.getFieldAsString(VID_DESCRIPTION);
      StructArray<ACL_ELEMENT> acl;
      ReadEppChainAcl(request, &acl);

      uint32_t rcc = GetEventProcessingPolicy()->modifyChain(request.getFieldAsUInt32(VID_CHAIN_ID), name, description,
            request.isFieldExist(VID_ACL_SIZE) ? &acl : nullptr);
      if (rcc == RCC_SUCCESS)
         writeAuditLog(AUDIT_SYSCFG, true, 0, L"Event processing policy chain \"%s\" modified", name);
      response.setField(VID_RCC, rcc);
      MemFree(description);
   }
   else
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
      writeAuditLog(AUDIT_SYSCFG, false, 0, L"Access denied on event processing policy chain change");
   }

   sendMessage(response);
}

/**
 * Delete event processing policy chain with its rules. Calls to the chain are removed from other rules;
 * response lists the new version of every chain that lost a call.
 */
void ClientSession::deleteEppChain(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   if (m_systemAccessRights & SYSTEM_ACCESS_EPP)
   {
      uint32_t chainId = request.getFieldAsUInt32(VID_CHAIN_ID);
      StructArray<EPPChainVersion> updatedChains;
      uint32_t rcc = GetEventProcessingPolicy()->deleteChain(chainId, &updatedChains);
      if (rcc == RCC_SUCCESS)
      {
         writeAuditLog(AUDIT_SYSCFG, true, 0, L"Event processing policy chain [%u] deleted", chainId);
         response.setField(VID_NUM_CHAINS, static_cast<uint32_t>(updatedChains.size()));
         uint32_t fieldId = VID_CHAIN_LIST_BASE;
         for (int i = 0; i < updatedChains.size(); i++)
         {
            response.setField(fieldId++, updatedChains.get(i)->chainId);
            response.setField(fieldId++, updatedChains.get(i)->version);
         }
      }
      response.setField(VID_RCC, rcc);
   }
   else
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
      writeAuditLog(AUDIT_SYSCFG, false, 0, L"Access denied on event processing policy chain deletion");
   }

   sendMessage(response);
}

/**
 * Get rules calling event processing policy chain
 */
void ClientSession::getEppChainCallers(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   if (m_systemAccessRights & SYSTEM_ACCESS_EPP)
   {
      response.setField(VID_RCC, GetEventProcessingPolicy()->fillChainCallers(&response, request.getFieldAsUInt32(VID_CHAIN_ID)));
   }
   else
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
      writeAuditLog(AUDIT_SYSCFG, false, 0, L"Access denied on reading event processing policy chain callers");
   }

   sendMessage(response);
}

/**
 * Explain event processing policy rule
 */
void ClientSession::explainEventProcessingPolicyRule(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   if (m_systemAccessRights & SYSTEM_ACCESS_EPP)
   {
      uuid ruleId = request.getFieldAsGUID(VID_RULE_ID);
      json_t *rule = GetEventProcessingPolicy()->getRuleDetails(ruleId);
      if (rule != nullptr)
      {
         char *jsonString = json_dumps(rule, JSON_INDENT(3) | JSON_PRESERVE_ORDER);
         std::string prompt =
                  "Provide detailed explanation of the following event processing policy rule;"
                  "provide plain language summary first, then detailed breakdown of all components;"
                  "rule data is in JSON format; do not include raw JSON elements into your answer, use only terms understandable by non-programmer;"
                  "only include relevant information from the rule into your explanation;"
                  "always lookup details for objects, events, and actions referenced in the rule;"
                  "you will need event processing skills to do that;"
                  "use additional tools and skills to extract missing information. Rule data:\n";
         prompt.append(jsonString);
         MemFree(jsonString);
         json_decref(rule);
         char *explanation = QueryAIAssistant(prompt.c_str(), nullptr, nullptr, true, m_userId);
         response.setField(VID_RCC, RCC_SUCCESS);
         response.setFieldFromUtf8String(VID_MESSAGE, explanation);
         MemFree(explanation);
      }
      else
      {
         response.setField(VID_RCC, RCC_INVALID_ARGUMENT);
      }
   }
   else
   {
      // Current user has no rights for event policy management
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
      writeAuditLog(AUDIT_SYSCFG, false, 0, _T("Access denied on event processing policy change"));
   }

   sendMessage(response);
}

/**
 * Get compiled MIB file
 */
void ClientSession::getMIBFile(const NXCPMessage& request)
{
   wchar_t mibFile[MAX_PATH];
   wcscpy(mibFile, g_netxmsdDataDir);
   wcslcat(mibFile, DFILE_COMPILED_MIB, MAX_PATH);
	sendFile(mibFile, request.getId(), 0);
}

/**
 * Get timestamp of compiled MIB file
 */
void ClientSession::getMIBTimestamp(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   wchar_t mibFileName[MAX_PATH];
   wcscpy(mibFileName, g_netxmsdDataDir);
   wcslcat(mibFileName, DFILE_COMPILED_MIB, MAX_PATH);

   uint32_t timestamp;
   uint32_t rc = SnmpGetMIBTreeTimestamp(mibFileName, &timestamp);
   if (rc == SNMP_ERR_SUCCESS)
   {
      response.setField(VID_RCC, RCC_SUCCESS);
      response.setField(VID_TIMESTAMP, timestamp);
		response.setField(VID_FILE_SIZE, FileSize(mibFileName));
   }
   else
   {
      switch(rc)
      {
         case SNMP_ERR_FILE_IO:
            response.setField(VID_RCC, RCC_FILE_IO_ERROR);
            break;
         case SNMP_ERR_BAD_FILE_HEADER:
            response.setField(VID_RCC, RCC_CORRUPTED_MIB_FILE);
            break;
         default:
            response.setField(VID_RCC, RCC_INTERNAL_ERROR);
            break;
      }
   }

   sendMessage(response);
}

/**
 * Create new object
 */
void ClientSession::createObject(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   int objectClass = request.getFieldAsUInt16(VID_OBJECT_CLASS);
   int32_t zoneUIN = request.getFieldAsUInt32(VID_ZONE_UIN);

   // Find parent object
   shared_ptr<NetObj> parent = FindObjectById(request.getFieldAsUInt32(VID_PARENT_ID));

   TCHAR nodePrimaryName[MAX_DNS_NAME];
   InetAddress ipAddr;
   bool parentAlwaysValid = false;

   if (objectClass == OBJECT_NODE)
   {
		if (request.isFieldExist(VID_PRIMARY_NAME))
		{
			request.getFieldAsString(VID_PRIMARY_NAME, nodePrimaryName, MAX_DNS_NAME);
         ipAddr = ResolveHostName(zoneUIN, nodePrimaryName);
		}
		else
		{
         ipAddr = request.getFieldAsInetAddress(VID_IP_ADDRESS);
         ipAddr.toString(nodePrimaryName);
		}
      if ((parent == nullptr) && ipAddr.isValidUnicast())
      {
         parent = FindSubnetForNode(zoneUIN, ipAddr);
         parentAlwaysValid = true;
      }
   }

   uint32_t assetId = request.getFieldAsUInt32(VID_ASSET_ID);
   shared_ptr<Asset> asset = static_pointer_cast<Asset>(FindObjectById(assetId, OBJECT_ASSET));

   // Object to link the new asset to (create + link + autofill in one request); if component serial number is given,
   // new asset will be linked to that component of the object instead of the object itself
   uint32_t linkedObjectId = (objectClass == OBJECT_ASSET) ? request.getFieldAsUInt32(VID_LINKED_OBJECT) : 0;
   shared_ptr<NetObj> linkedObject = FindObjectById(linkedObjectId);
   TCHAR componentSerial[64] = _T("");
   if (linkedObject != nullptr)
      request.getFieldAsString(VID_SERIAL_NUMBER, componentSerial, 64);

   if (((parent != nullptr) || (objectClass == OBJECT_NODE)) &&
       ((assetId == 0) || (asset != nullptr)) &&
       ((linkedObjectId == 0) || (linkedObject != nullptr)))
   {
      // User should have create access to parent object
      if ((parent != nullptr) ?
            parent->checkAccessRights(m_userId, OBJECT_ACCESS_CREATE) :
            g_entireNetwork->checkAccessRights(m_userId, OBJECT_ACCESS_CREATE))
      {
         TCHAR objectName[MAX_OBJECT_NAME];
         request.getFieldAsString(VID_OBJECT_NAME, objectName, MAX_OBJECT_NAME);

         // Do additional checks
         uint32_t rcc = RCC_SUCCESS;

         // Parent object should be of valid type
         // If asset ID is set then class should be valid target for linking asset
         if ((!parentAlwaysValid && !IsValidParentClass(objectClass, (parent != nullptr) ? parent->getObjectClass() : -1)) ||
             ((assetId != 0) && !IsValidAssetLinkTargetClass(objectClass)))
         {
            debugPrintf(4, _T("Creation of object \"%s\" of class %d under %s [%u] failed (incompatible operation)"), objectName, objectClass,
                  (parent != nullptr) ? parent->getName() : _T("<no parent>"), (parent != nullptr) ? parent->getId() : 0);
            rcc = RCC_INCOMPATIBLE_OPERATION;
         }

         // Object to be linked to the new asset should be of valid class and user should have modify access to it
         // (as well as to the asset currently linked to that object, because it will be unlinked). For component link
         // object should be a node and component with given serial number should be present in its inventory.
         if ((rcc == RCC_SUCCESS) && (linkedObject != nullptr))
         {
            if (componentSerial[0] != 0)
            {
               if (linkedObject->getObjectClass() != OBJECT_NODE)
               {
                  debugPrintf(4, L"Creation of asset object \"%s\" failed (object %s [%u] is not a node and cannot have component assets)",
                        objectName, linkedObject->getName(), linkedObject->getId());
                  rcc = RCC_INCOMPATIBLE_OPERATION;
               }
               else if (!static_cast<Node&>(*linkedObject).hasComponent(componentSerial))
               {
                  debugPrintf(4, L"Creation of asset object \"%s\" failed (component with serial number %s not found on node %s [%u])",
                        objectName, componentSerial, linkedObject->getName(), linkedObject->getId());
                  response.setField(VID_ERROR_TEXT, StringBuffer(L"Component with serial number ").append(componentSerial).append(L" not found in node inventory"));
                  rcc = RCC_INVALID_ARGUMENT;
               }
               else if (!linkedObject->checkAccessRights(m_userId, OBJECT_ACCESS_MODIFY))
               {
                  writeAuditLog(AUDIT_OBJECTS, false, linkedObject->getId(), L"Access denied on linking component %s of this object to new asset \"%s\"", componentSerial, objectName);
                  rcc = RCC_ACCESS_DENIED;
               }
            }
            else if (IsValidAssetLinkTargetClass(linkedObject->getObjectClass()))
            {
               shared_ptr<NetObj> oldAsset = FindObjectById(linkedObject->getAssetId(), OBJECT_ASSET);
               if (!linkedObject->checkAccessRights(m_userId, OBJECT_ACCESS_MODIFY) ||
                   ((oldAsset != nullptr) && !oldAsset->checkAccessRights(m_userId, OBJECT_ACCESS_MODIFY)))
               {
                  writeAuditLog(AUDIT_OBJECTS, false, linkedObject->getId(), L"Access denied on linking this object to new asset \"%s\"", objectName);
                  rcc = RCC_ACCESS_DENIED;
               }
            }
            else
            {
               debugPrintf(4, L"Creation of asset object \"%s\" failed (object %s [%u] cannot be linked to an asset)",
                     objectName, linkedObject->getName(), linkedObject->getId());
               rcc = RCC_INCOMPATIBLE_OPERATION;
            }
         }

         // Existing asset to be linked to the new object will be moved from object it is currently linked to,
         // so user should have modify access to both asset and that object
         if ((rcc == RCC_SUCCESS) && (asset != nullptr))
         {
            shared_ptr<NetObj> oldTarget = FindObjectById(asset->getLinkedObjectId());
            if (!asset->checkAccessRights(m_userId, OBJECT_ACCESS_MODIFY) ||
                ((oldTarget != nullptr) && !oldTarget->checkAccessRights(m_userId, OBJECT_ACCESS_MODIFY)))
            {
               writeAuditLog(AUDIT_OBJECTS, false, asset->getId(), L"Access denied on linking this asset to new object \"%s\"", objectName);
               rcc = RCC_ACCESS_DENIED;
            }
         }

         // User should have read access to chassis controller node
         if ((rcc == RCC_SUCCESS) && (objectClass == OBJECT_CHASSIS) && (request.getFieldAsUInt32(VID_CONTROLLER_ID) != 0))
         {
            rcc = CheckSourceNodeAccess(request.getFieldAsUInt32(VID_CONTROLLER_ID), m_userId);
            if (rcc == RCC_ACCESS_DENIED)
               writeAuditLog(AUDIT_OBJECTS, false, request.getFieldAsUInt32(VID_CONTROLLER_ID), L"Access denied on using this node as controller for new chassis \"%s\"", objectName);
         }

         // Check zone (-1 on a traffic observer means "match hosts in all zones")
         if ((rcc == RCC_SUCCESS) && IsZoningEnabled() && (zoneUIN != 0) && (objectClass != OBJECT_ZONE) &&
             !((objectClass == OBJECT_TRAFFICOBSERVER) && (zoneUIN == -1)) && (FindZoneByUIN(zoneUIN) == nullptr))
         {
            debugPrintf(4, _T("Creation of object \"%s\" of class %d under %s [%u] failed (invalid zone UIN %d)"), objectName, objectClass,
                  (parent != nullptr) ? parent->getName() : _T("<no parent>"), (parent != nullptr) ? parent->getId() : 0, zoneUIN);
            rcc = RCC_INVALID_ZONE_ID;
         }

         // Check if all mandatory asset properties are set and are valid
         StringMap assetProperties;
         if ((rcc == RCC_SUCCESS) && (objectClass == OBJECT_ASSET))
         {
            assetProperties.addAllFromMessage(request, VID_ASSET_PROPERTIES_BASE, VID_NUM_ASSET_PROPERTIES);
            unique_ptr<StringSet> mandatoryAttributes = GetAssetAttributeNames(true);
            for(const TCHAR *a : *mandatoryAttributes)
            {
               if (!assetProperties.contains(a))
               {
                  debugPrintf(4, _T("Creation of asset object \"%s\" under %s [%u] failed (mandatory attribute \"%s\" missing)"), objectName,
                        (parent != nullptr) ? parent->getName() : _T("<no parent>"), (parent != nullptr) ? parent->getId() : 0, a);
                  rcc = RCC_MANDATORY_ATTRIBUTE_MISSING;
                  break;
               }
            }
            for (KeyValuePair<const TCHAR> *entry : assetProperties)
            {
               std::pair<uint32_t, String> result = ValidateAssetPropertyValue(entry->key, entry->value);
               if (result.first != RCC_SUCCESS)
               {
                  rcc = result.first;
                  response.setField(VID_ERROR_TEXT, result.second);
                  break;
               }
            }
         }

#if WITH_PRIVATE_EXTENSIONS || (defined(_WIN32) && !defined(WIN32_UNRESTRICTED_BUILD))
         if ((rcc == RCC_SUCCESS) && (objectClass == OBJECT_NODE) && !(g_flags & AF_UNLIMITED_NODES) && (g_idxNodeById.size() >= GetMaxAllowedNodeCount()))
         {
            // Re-read license keys from the database in case a new license was added at runtime
            CheckNodeCountRestrictions();

            int maxNodes = GetMaxAllowedNodeCount();
            int count = 0;
            g_idxNodeById.forEach(
               [&count](NetObj *node) -> EnumerationCallbackResult
            {
               if (node->getStatus() != STATUS_UNMANAGED)
                  count++;
               return _CONTINUE;
            });
            if (count >= maxNodes)
            {
               debugPrintf(4, _T("Creation of node \"%s\" blocked by license check"), objectName);
               rcc = RCC_LICENSE_VIOLATION;
            }
         }
#endif

         if ((rcc == RCC_SUCCESS) &&
             (((objectClass == OBJECT_FACILITY) && !Facility::validateAttributes(request)) ||
              ((objectClass == OBJECT_POWERDOMAIN) && !PowerDomain::validateAttributes(request)) ||
              ((objectClass == OBJECT_COOLINGZONE) && !CoolingZone::validateAttributes(request)) ||
              ((objectClass == OBJECT_NETWORKSERVICE) && !NetworkService::validateAttributes(request))))
         {
            debugPrintf(4, _T("Creation of object \"%s\" of class %d failed (invalid class-specific attributes)"), objectName, objectClass);
            rcc = RCC_INVALID_ARGUMENT;
         }

         // Do additional validation by modules
         if (rcc == RCC_SUCCESS)
         {
            ENUMERATE_MODULES(pfValidateObjectCreation)
            {
               rcc = CURRENT_MODULE.pfValidateObjectCreation(objectClass, objectName, ipAddr, zoneUIN, request);
               if (rcc != RCC_SUCCESS)
               {
                  debugPrintf(4, _T("Creation of object \"%s\" of class %d blocked by module %s (RCC=%u)"), objectName, objectClass, CURRENT_MODULE.name, rcc);
                  break;
               }
            }
         }

         if (rcc == RCC_SUCCESS)
         {
            // Create new object
            shared_ptr<NetObj> object;
            uint32_t nodeCreateRCC = RCC_OBJECT_CREATION_FAILED;
            TCHAR deviceId[MAX_OBJECT_NAME];
            switch(objectClass)
            {
               case OBJECT_ASSET:
                  object = make_shared<Asset>(objectName, assetProperties);
                  NetObjInsert(object, true, false);
                  object->calculateCompoundStatus();  // Force status change to NORMAL
                  break;
               case OBJECT_ASSETGROUP:
                  object = make_shared<AssetGroup>(objectName);
                  NetObjInsert(object, true, false);
                  object->calculateCompoundStatus();  // Force status change to NORMAL
                  break;
               case OBJECT_BUSINESSSERVICEPROTO:
                  object = make_shared<BusinessServicePrototype>(objectName, request.getFieldAsUInt32(VID_INSTD_METHOD));
                  NetObjInsert(object, true, false);
                  break;
               case OBJECT_BUSINESSSERVICE:
                  object = make_shared<BusinessService>(objectName);
                  NetObjInsert(object, true, false);
                  break;
               case OBJECT_CHASSIS:
                  object = make_shared<Chassis>(objectName, request.getFieldAsUInt32(VID_CONTROLLER_ID));
                  NetObjInsert(object, true, false);
                  break;
               case OBJECT_CIRCUIT:
                  object = make_shared<Circuit>(objectName);
                  NetObjInsert(object, true, false);
                  break;
               case OBJECT_CLUSTER:
                  object = make_shared<Cluster>(objectName, zoneUIN);
                  NetObjInsert(object, true, false);
                  break;
               case OBJECT_COLLECTOR:
                  object = make_shared<Collector>(objectName);
                  NetObjInsert(object, true, false);
                  object->calculateCompoundStatus();  // Force status change to NORMAL
                  break;
               case OBJECT_COOLINGZONE:
                  object = make_shared<CoolingZone>(objectName, request);
                  NetObjInsert(object, true, false);
                  object->calculateCompoundStatus();  // Force status change to NORMAL
                  break;
               case OBJECT_ROOM:
                  object = make_shared<Room>(objectName, request);
                  NetObjInsert(object, true, false);
                  object->calculateCompoundStatus();  // Force status change to NORMAL
                  break;
               case OBJECT_FACILITY:
                  object = make_shared<Facility>(objectName, request);
                  NetObjInsert(object, true, false);
                  object->calculateCompoundStatus();  // Force status change to NORMAL
                  break;
               case OBJECT_POWERDOMAIN:
                  object = make_shared<PowerDomain>(objectName, request);
                  NetObjInsert(object, true, false);
                  object->calculateCompoundStatus();  // Force status change to NORMAL
                  break;
               case OBJECT_CONDITION:
                  object = make_shared<ConditionObject>(true);
                  object->setName(objectName);
                  NetObjInsert(object, true, false);
                  break;
               case OBJECT_CONTAINER:
                  object = make_shared<Container>(objectName);
                  NetObjInsert(object, true, false);
                  object->calculateCompoundStatus();  // Force status change to NORMAL
                  break;
               case OBJECT_DASHBOARD:
                  object = make_shared<Dashboard>(objectName);
                  NetObjInsert(object, true, false);
                  break;
               case OBJECT_DASHBOARDTEMPLATE:
                  object = make_shared<DashboardTemplate>(objectName);
                  NetObjInsert(object, true, false);
                  break;
               case OBJECT_DASHBOARDGROUP:
                  object = make_shared<DashboardGroup>(objectName);
                  NetObjInsert(object, true, false);
                  object->calculateCompoundStatus();
                  break;
               case OBJECT_INTERFACE:
                  {
                     InterfaceInfo ifInfo(request.getFieldAsUInt32(VID_IF_INDEX));
                     _tcslcpy(ifInfo.name, objectName, MAX_DB_STRING);
                     InetAddress addr = request.getFieldAsInetAddress(VID_IP_ADDRESS);
                     if (addr.isValidUnicast())
                        ifInfo.ipAddrList.add(addr);
                     ifInfo.type = request.getFieldAsUInt32(VID_IF_TYPE);
                     request.getFieldAsBinary(VID_MAC_ADDR, ifInfo.macAddr, MAC_ADDR_LENGTH);
                     if (request.getFieldAsBoolean(VID_IS_PHYS_PORT))
                     {
                        // Lane is optional and should be within 0..127 range; port is considered not split otherwise
                        int32_t lane = request.isFieldExist(VID_PHY_LANE) ? request.getFieldAsInt32(VID_PHY_LANE) : INTERFACE_LANE_NONE;
                        ifInfo.setPhysicalLocation(request.getFieldAsUInt32(VID_PHY_CHASSIS), request.getFieldAsUInt32(VID_PHY_MODULE),
                           request.getFieldAsUInt32(VID_PHY_PIC), request.getFieldAsUInt32(VID_PHY_PORT),
                           ((lane >= 0) && (lane <= 127)) ? static_cast<int8_t>(lane) : INTERFACE_LANE_NONE);
                     }
                     object = static_cast<Node&>(*parent).createNewInterface(&ifInfo, true, false);
                  }
                  break;
               case OBJECT_MOBILEDEVICE:
                  request.getFieldAsString(VID_DEVICE_ID, deviceId, MAX_OBJECT_NAME);
                  object = make_shared<MobileDevice>(objectName, deviceId);
                  NetObjInsert(object, true, false);
                  break;
               case OBJECT_SENSOR:
                  object = make_shared<Sensor>(objectName, request);
                  NetObjInsert(object, true, false);
                  break;
               case OBJECT_CLOUDDOMAIN:
                  object = make_shared<CloudDomain>(objectName, request);
                  NetObjInsert(object, true, false);
                  break;
               case OBJECT_TRAFFICOBSERVER:
                  object = make_shared<TrafficObserver>(objectName, request);
                  NetObjInsert(object, true, false);
                  break;
               case OBJECT_NETWORKMAP:
                  {
                     IntegerArray<uint32_t> seeds;
                     request.getFieldAsInt32Array(VID_SEED_OBJECTS, &seeds);
                     auto netmap = make_shared<NetworkMap>((int)request.getFieldAsUInt16(VID_MAP_TYPE), seeds);
                     netmap->setName(objectName);
                     if (request.isFieldExist(VID_MAP_CANVAS_TYPE))
                        netmap->setCanvasType(static_cast<MapCanvasType>(request.getFieldAsUInt16(VID_MAP_CANVAS_TYPE)));
                     object = netmap;
                     NetObjInsert(object, true, false);
                  }
                  break;
               case OBJECT_NETWORKMAPGROUP:
                  object = make_shared<NetworkMapGroup>(objectName);
                  NetObjInsert(object, true, false);
                  object->calculateCompoundStatus();  // Force status change to NORMAL
                  break;
               case OBJECT_NETWORKSERVICE:
                  object = make_shared<NetworkService>(request.getFieldAsInt16(VID_SERVICE_TYPE),
                                              request.getFieldAsUInt16(VID_IP_PROTO),
                                              request.getFieldAsUInt16(VID_IP_PORT),
                                              request.getFieldAsString(VID_SERVICE_REQUEST),
                                              request.getFieldAsString(VID_SERVICE_RESPONSE),
                                              static_pointer_cast<Node>(parent));
                  object->setName(objectName);
                  NetObjInsert(object, true, false);
                  break;
               case OBJECT_NODE:
               {
                  NewNodeData newNodeData(request, ipAddr);
                  if ((parent != nullptr) && (parent->getObjectClass() == OBJECT_CLUSTER))
                     newNodeData.cluster = static_pointer_cast<Cluster>(parent);
                  object = PollNewNode(&newNodeData, &nodeCreateRCC);
                  if (object != nullptr)
                  {
                     static_cast<Node&>(*object).setPrimaryHostName(nodePrimaryName);
                  }
                  break;
               }
               case OBJECT_RACK:
                  object = make_shared<Rack>(objectName, (int)request.getFieldAsUInt16(VID_HEIGHT), request.getFieldAsInt32(VID_WIDTH), request.getFieldAsInt32(VID_DEPTH));
                  NetObjInsert(object, true, false);
                  break;
               case OBJECT_SUBNET:
               {
                  auto ipAddr = request.getFieldAsInetAddress(VID_IP_ADDRESS);
                  IntegerArray<uint32_t> objects = CheckSubnetOverlap(ipAddr, zoneUIN);
                  if (objects.size() > 0)
                  {
                     response.setFieldFromInt32Array(VID_OBJECT_LIST, objects);
                  }
                  else
                  {
                     object = make_shared<Subnet>(objectName, ipAddr, zoneUIN);
                     NetObjInsert(object, true, false);
                  }
                  break;
               }
               case OBJECT_TEMPLATE:
                  object = make_shared<Template>(objectName);
                  NetObjInsert(object, true, false);
                  object->calculateCompoundStatus();  // Force status change to NORMAL
                  break;
               case OBJECT_TEMPLATEGROUP:
                  object = make_shared<TemplateGroup>(objectName);
                  NetObjInsert(object, true, false);
                  object->calculateCompoundStatus();	// Force status change to NORMAL
                  break;
               case OBJECT_VPNCONNECTOR:
                  object = make_shared<VPNConnector>(true);
                  object->setName(objectName);
                  NetObjInsert(object, true, false);
                  break;
               case OBJECT_WIRELESSDOMAIN:
                  object = make_shared<WirelessDomain>(objectName);
                  NetObjInsert(object, true, false);
                  break;
               case OBJECT_ZONE:
                  if (zoneUIN == 0)
                     zoneUIN = FindUnusedZoneUIN();
                  if ((zoneUIN > 0) && (zoneUIN != ALL_ZONES) && (FindZoneByUIN(zoneUIN) == nullptr))
                  {
                     object = make_shared<Zone>(zoneUIN, objectName);
                     NetObjInsert(object, true, false);
                  }
                  break;
               default:
                  // Try to create unknown classes by modules
                  ENUMERATE_MODULES(pfCreateObject)
                  {
                     object = CURRENT_MODULE.pfCreateObject(objectClass, objectName, parent, request);
                     if (object != nullptr)
                        break;
                  }
                  break;
            }

            // If creation was successful do binding and set comments if needed
            if (object != nullptr)
            {
               if ((parent != nullptr) &&          // parent can be nullptr for nodes
                   (objectClass != OBJECT_INTERFACE)) // interface already linked by Node::createNewInterface
               {
                  NetObj::linkObjects(parent, object);
                  parent->calculateCompoundStatus();
                  if (parent->getObjectClass() == OBJECT_CLUSTER)
                  {
                     static_cast<Cluster&>(*parent).applyToTarget(static_pointer_cast<DataCollectionTarget>(object));
                  }
                  else if ((object->getObjectClass() == OBJECT_NETWORKSERVICE) && request.getFieldAsBoolean(VID_CREATE_STATUS_DCI))
                  {
                     TCHAR dciName[MAX_DB_STRING], dciDescription[MAX_DB_STRING];
                     _sntprintf(dciName, MAX_DB_STRING, _T("ChildStatus(%d)"), object->getId());
                     _sntprintf(dciDescription, MAX_DB_STRING, _T("Status of network service %s"), object->getName());
                     static_cast<Node&>(*parent).addDCObject(new DCItem(CreateUniqueId(IDG_ITEM), dciName, DS_INTERNAL, DCI_DT_INT,
                           DC_POLLING_SCHEDULE_DEFAULT, nullptr, DC_RETENTION_POLICY, nullptr, static_pointer_cast<Node>(parent),
                           dciDescription));
                  }
                  else if (object->getObjectClass() == OBJECT_ASSET)
                  {
                     for (KeyValuePair<const TCHAR> *pair : assetProperties)
                        WriteAssetChangeLog(object->getId(), pair->key, AssetOperation::Create, nullptr, pair->value, m_userId, 0);
                  }
               }

               TCHAR *comments = request.getFieldAsString(VID_COMMENTS);
               if (comments != nullptr)
               {
                  object->setComments(comments);
                  MemFree(comments);
               }

               if (request.isFieldExist(VID_ALIAS))
               {
                  TCHAR alias[MAX_OBJECT_ALIAS_LEN];
                  request.getFieldAsString(VID_ALIAS, alias, MAX_OBJECT_ALIAS_LEN);
                  object->setAlias(alias);
               }

               json_t *objData = object->toJson(OBJECT_JSON_SERVER_SIDE_ATTRIBUTES);
               WriteAuditLogWithJsonValues(AUDIT_OBJECTS, true, m_userId, m_workstation, m_id, object->getId(), nullptr, objData,
                     _T("Object %s created (class %s)"), object->getName(), object->getObjectClassName());
               json_decref(objData);

               if (asset != nullptr)
               {
                  LinkAsset(asset.get(), object.get(), nullptr, this);
               }

               if (linkedObject != nullptr)
               {
                  shared_ptr<Asset> newAsset = static_pointer_cast<Asset>(object);
                  std::pair<uint32_t, String> result = UpdateAssetIdentification(newAsset.get(), linkedObject.get(), componentSerial, m_userId);
                  if (result.first != RCC_SUCCESS)
                  {
                     // Not a fatal error - asset is already created from validated properties, so link it anyway
                     debugPrintf(4, L"Cannot update identification of new asset \"%s\" [%u] from object %s [%u] (%s)",
                           newAsset->getName(), newAsset->getId(), linkedObject->getName(), linkedObject->getId(), result.second.cstr());
                  }
                  LinkAsset(newAsset.get(), linkedObject.get(), componentSerial, this);
                  newAsset->autoFillProperties();
               }

               object->publish();
               response.setField(VID_RCC, RCC_SUCCESS);
               response.setField(VID_OBJECT_ID, object->getId());
            }
            else
            {
               if (objectClass == OBJECT_NODE)
               {
                  response.setField(VID_RCC, nodeCreateRCC);
                  if (nodeCreateRCC == RCC_IP_ADDRESS_CONFLICT)
                     SetNodesConflictString(&response, zoneUIN, ipAddr);
               }
               else if (objectClass == OBJECT_ZONE)
               {
                  response.setField(VID_RCC, RCC_ZONE_ID_ALREADY_IN_USE);
               }
               else if (objectClass == OBJECT_SUBNET)
               {
                  response.setField(VID_RCC, RCC_SUBNET_OVERLAP);
               }
               else
               {
                  response.setField(VID_RCC, RCC_OBJECT_CREATION_FAILED);
               }
            }
         }
         else
         {
            response.setField(VID_RCC, rcc);
         }
      }
      else
      {
         writeAuditLog(AUDIT_OBJECTS, false, (parent != nullptr) ? parent->getId() : 0, _T("Access denied on new object creation"));
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   sendMessage(response);
}

/**
 * Add cluster node
 */
void ClientSession::addClusterNode(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   shared_ptr<NetObj> cluster = FindObjectById(request.getFieldAsUInt32(VID_PARENT_ID));
   shared_ptr<NetObj> node = FindObjectById(request.getFieldAsUInt32(VID_CHILD_ID));
	if ((cluster != nullptr) && (node != nullptr))
	{
		if ((cluster->getObjectClass() == OBJECT_CLUSTER) && (node->getObjectClass() == OBJECT_NODE))
		{
		   shared_ptr<Cluster> currentCluster = static_cast<Node&>(*node).getCluster();
			if (currentCluster == nullptr)
			{
				if (cluster->checkAccessRights(m_userId, OBJECT_ACCESS_MODIFY) &&
					 node->checkAccessRights(m_userId, OBJECT_ACCESS_MODIFY))
				{
				   if (static_cast<Cluster&>(*cluster).addNode(static_pointer_cast<Node>(node)))
				   {
                  response.setField(VID_RCC, RCC_SUCCESS);
                  writeAuditLog(AUDIT_OBJECTS, true, cluster->getId(), _T("Node %s [%u] added to cluster %s [%u]"), node->getName(), node->getId(), cluster->getName(), cluster->getId());
				   }
				   else
				   {
	               response.setField(VID_RCC, RCC_ZONE_MISMATCH);
				   }
				}
				else
				{
					response.setField(VID_RCC, RCC_ACCESS_DENIED);
					writeAuditLog(AUDIT_OBJECTS, false, cluster->getId(), _T("Access denied on adding node %s [%u] to cluster %s [%u]"), node->getName(), node->getId(), cluster->getName(), cluster->getId());
				}
			}
			else
			{
			   if (currentCluster->getId() == cluster->getId())
			   {
               response.setField(VID_RCC, RCC_SUCCESS);
			   }
			   else
			   {
			      response.setField(VID_RCC, RCC_CLUSTER_MEMBER_ALREADY);
			   }
			}
		}
		else
		{
			response.setField(VID_RCC, RCC_INCOMPATIBLE_OPERATION);
		}
	}
	else
	{
		response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
	}

   sendMessage(response);
}

/**
 * Add controller to wireless domain node
 */
void ClientSession::addWirelessDomainController(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   shared_ptr<NetObj> domain = FindObjectById(request.getFieldAsUInt32(VID_DOMAIN_ID));
   shared_ptr<NetObj> node = FindObjectById(request.getFieldAsUInt32(VID_NODE_ID));
   if ((domain != nullptr) && (node != nullptr))
   {
      if ((domain->getObjectClass() == OBJECT_WIRELESSDOMAIN) && (node->getObjectClass() == OBJECT_NODE))
      {
         shared_ptr<WirelessDomain> currentDomain = static_cast<Node&>(*node).getWirelessDomain();
         if (currentDomain == nullptr)
         {
            if (domain->checkAccessRights(m_userId, OBJECT_ACCESS_MODIFY) && node->checkAccessRights(m_userId, OBJECT_ACCESS_MODIFY))
            {
               static_cast<WirelessDomain&>(*domain).addController(static_pointer_cast<Node>(node));
               response.setField(VID_RCC, RCC_SUCCESS);
               writeAuditLog(AUDIT_OBJECTS, true, domain->getId(), _T("Node %s [%u] added to wireless domain %s [%u]"), node->getName(), node->getId(), domain->getName(), domain->getId());
            }
            else
            {
               response.setField(VID_RCC, RCC_ACCESS_DENIED);
               writeAuditLog(AUDIT_OBJECTS, false, domain->getId(), _T("Access denied on adding node %s [%u] to wireless domain %s [%u]"), node->getName(), node->getId(), domain->getName(), domain->getId());
            }
         }
         else
         {
            if (currentDomain->getId() == domain->getId())
            {
               response.setField(VID_RCC, RCC_SUCCESS);
            }
            else
            {
               response.setField(VID_RCC, RCC_DOMAIN_MEMBER_ALREADY);
            }
         }
      }
      else
      {
         response.setField(VID_RCC, RCC_INCOMPATIBLE_OPERATION);
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   sendMessage(response);
}

/**
 * Bind/unbind object
 */
void ClientSession::changeObjectBinding(const NXCPMessage& request, bool bind)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   // Get parent and child objects
   shared_ptr<NetObj> parent = FindObjectById(request.getFieldAsUInt32(VID_PARENT_ID));
   shared_ptr<NetObj> child = FindObjectById(request.getFieldAsUInt32(VID_CHILD_ID));

   // Check access rights and change binding
   if ((parent != nullptr) && (child != nullptr))
   {
      // User should have modify access to both objects
      if ((parent->checkAccessRights(m_userId, OBJECT_ACCESS_MODIFY) ||
            (parent->checkAccessRights(m_userId, OBJECT_ACCESS_READ) && (parent->getObjectClass() == OBJECT_TEMPLATE))) &&
          child->checkAccessRights(m_userId, OBJECT_ACCESS_MODIFY))
      {
         // Parent object should be container or service root,
			// or template group/root for templates and template groups
         // For unbind, it can also be template or cluster
         SharedString conflictingTemplateName;
         uint32_t rcc = ChangeObjectBinding(parent, child, bind,
               request.getFieldAsBoolean(VID_FORCE_APPLY), request.getFieldAsBoolean(VID_REMOVE_DCI),
               this, &conflictingTemplateName);
         response.setField(VID_RCC, rcc);
         if (rcc == RCC_TEMPLATE_EXCLUSION_CONFLICT)
            response.setField(VID_ERROR_TEXT, conflictingTemplateName);
      }
      else
      {
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   sendMessage(response);
}

/**
 * Move object from one parent to another
 */
void ClientSession::moveObject(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID));
   shared_ptr<NetObj> oldParent = FindObjectById(request.getFieldAsUInt32(VID_SOURCE_OBJECT_ID));
   shared_ptr<NetObj> newParent = FindObjectById(request.getFieldAsUInt32(VID_DESTINATION_OBJECT_ID));
   if ((object != nullptr) && (oldParent != nullptr) && (newParent != nullptr))
   {
      // User should have modify access to object and both parents
      if (object->checkAccessRights(m_userId, OBJECT_ACCESS_MODIFY) &&
          oldParent->checkAccessRights(m_userId, OBJECT_ACCESS_MODIFY) &&
          newParent->checkAccessRights(m_userId, OBJECT_ACCESS_MODIFY))
      {
         response.setField(VID_RCC, MoveObject(object, oldParent, newParent, this));
      }
      else
      {
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
         writeAuditLog(AUDIT_OBJECTS, false, object->getId(), L"Access denied on moving object %s [%u] from %s [%u] to %s [%u]",
               object->getName(), object->getId(), oldParent->getName(), oldParent->getId(), newParent->getName(), newParent->getId());
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   sendMessage(response);
}

/**
 * Worker thread for object deletion
 */
static void DeleteObjectWorker(const shared_ptr<NetObj>& object)
{
	object->deleteObject();
}

/**
 * Delete object
 */
void ClientSession::deleteObject(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   // Find object to be deleted
   shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID));
   if (object != nullptr)
   {
      uint32_t rcc = object->checkAccessRights(m_userId, OBJECT_ACCESS_DELETE) ? ValidateObjectDeletion(*object) : RCC_ACCESS_DENIED;
      if (rcc == RCC_SUCCESS)
      {
         // For templates and clusters, set the DCI removal option before deletion
         if (object->getObjectClass() == OBJECT_TEMPLATE)
         {
            bool removeDCI = request.isFieldExist(VID_REMOVE_DCI) ? request.getFieldAsBoolean(VID_REMOVE_DCI) : true;
            static_cast<Template&>(*object).setRemoveDCIOnDelete(removeDCI);
         }
         else if (object->getObjectClass() == OBJECT_CLUSTER)
         {
            bool removeDCI = request.isFieldExist(VID_REMOVE_DCI) ? request.getFieldAsBoolean(VID_REMOVE_DCI) : true;
            static_cast<Cluster&>(*object).setRemoveDCIOnDelete(removeDCI);
         }
         ThreadPoolExecuteSerialized(g_clientThreadPool, L"DeleteObject", DeleteObjectWorker, object);
         WriteAuditLog(AUDIT_OBJECTS, true, m_userId, m_workstation, m_id, object->getId(), L"Object %s deleted", object->getName());
      }
      else if (rcc == RCC_ACCESS_DENIED)
      {
         WriteAuditLog(AUDIT_OBJECTS, false, m_userId, m_workstation, m_id, object->getId(), L"Access denied on delete object %s", object->getName());
      }
      response.setField(VID_RCC, rcc);
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   sendMessage(response);
}

/**
 * Decommission node - mark for deletion by housekeeper
 */
void ClientSession::decommissionNode(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID));
   if (object != nullptr)
   {
      if (object->getId() >= 10)
      {
         // Use same access rights as delete
         if (object->checkAccessRights(m_userId, OBJECT_ACCESS_DELETE))
         {
            if (object->getObjectClass() == OBJECT_NODE)
            {
               time_t expirationTime = static_cast<time_t>(request.getFieldAsInt64(VID_DECOMMISSION_TIME));
               bool clearIpAddresses = request.getFieldAsBoolean(VID_CLEAR_IP_ADDRESSES);
               if (expirationTime > 0)
               {
                  static_cast<Node*>(object.get())->decommission(expirationTime, clearIpAddresses);
                  response.setField(VID_RCC, RCC_SUCCESS);
                  writeAuditLog(AUDIT_OBJECTS, true, object->getId(),
                     _T("Node %s decommissioned, expiration time %u, clear IP addresses: %s"),
                     object->getName(), static_cast<uint32_t>(expirationTime), clearIpAddresses ? _T("yes") : _T("no"));
               }
               else
               {
                  response.setField(VID_RCC, RCC_INVALID_ARGUMENT);
               }
            }
            else
            {
               response.setField(VID_RCC, RCC_INCOMPATIBLE_OPERATION);
            }
         }
         else
         {
            response.setField(VID_RCC, RCC_ACCESS_DENIED);
            WriteAuditLog(AUDIT_OBJECTS, FALSE, m_userId, m_workstation, m_id, object->getId(),
               _T("Access denied on decommission node %s"), object->getName());
         }
      }
      else
      {
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   sendMessage(response);
}

/**
 * Alarm update worker function (executed in thread pool)
 */
void ClientSession::alarmUpdateWorker(Alarm *alarm)
{
   NXCPMessage msg(CMD_ALARM_UPDATE, 0);
   alarm->fillMessage(&msg);
   m_mutexSendAlarms.lock();
   sendMessage(msg);
   m_mutexSendAlarms.unlock();
   delete alarm;
   decRefCount();
}

/**
 * Process changes in alarms
 */
void ClientSession::onAlarmUpdate(UINT32 code, const Alarm *alarm)
{
   if (isAuthenticated() && isSubscribedTo(NXC_CHANNEL_ALARMS))
   {
      shared_ptr<NetObj> object = FindObjectById(alarm->getSourceObject());
      if ((object != nullptr) &&
          object->checkAccessRights(m_userId, OBJECT_ACCESS_READ_ALARMS) &&
          alarm->checkCategoryAccess(this))
      {
         incRefCount();
         TCHAR key[16];
         _sntprintf(key, 16, _T("ALRM-%d"), m_id);
         ThreadPoolExecuteSerialized(g_clientThreadPool, key, this, &ClientSession::alarmUpdateWorker, new Alarm(alarm, false, code));
      }
   }
}

/**
 * Send all alarms to client
 */
void ClientSession::getAlarms(const NXCPMessage& request)
{
   m_mutexSendAlarms.lock();
   SendAlarmsToClient(request.getId(), this);
   m_mutexSendAlarms.unlock();
}

/**
 * Get specific alarm object
 */
void ClientSession::getAlarm(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   // Get alarm id and it's source object
   uint32_t alarmId = request.getFieldAsUInt32(VID_ALARM_ID);
   shared_ptr<NetObj> object = GetAlarmSourceObject(alarmId, false, true);
   if (object != nullptr)
   {
      // User should have "view alarm" right to the object
      if (object->checkAccessRights(m_userId, OBJECT_ACCESS_READ_ALARMS))
      {
         response.setField(VID_RCC, GetAlarm(alarmId, &response, this));
      }
      else
      {
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
			WriteAuditLog(AUDIT_OBJECTS, FALSE, m_userId, m_workstation, m_id, object->getId(), _T("Access denied on get alarm for object %s"), object->getName());
      }
   }
   else
   {
      // Normally, for existing alarms object will not be nullptr,
      // so we assume that alarm id is invalid
      response.setField(VID_RCC, RCC_INVALID_ALARM_ID);
   }

   sendMessage(response);
}

/**
 * Get all related events for specific alarm object
 */
void ClientSession::getAlarmEvents(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   // Get alarm id and it's source object
   uint32_t alarmId = request.getFieldAsUInt32(VID_ALARM_ID);
   shared_ptr<NetObj> object = GetAlarmSourceObject(alarmId, false, true);
   if (object != nullptr)
   {
      // User should have "view alarm" right to the object and
		// system-wide "view event log" access
      if ((m_systemAccessRights & SYSTEM_ACCESS_VIEW_EVENT_LOG) && object->checkAccessRights(m_userId, OBJECT_ACCESS_READ_ALARMS))
      {
         response.setField(VID_RCC, GetAlarmEvents(alarmId, &response, this));
      }
      else
      {
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
			WriteAuditLog(AUDIT_OBJECTS, FALSE, m_userId, m_workstation, m_id, object->getId(), _T("Access denied on get alarm events for object %s"), object->getName());
      }
   }
   else
   {
      // Normally, for existing alarms object will not be nullptr,
      // so we assume that alarm id is invalid
      response.setField(VID_RCC, RCC_INVALID_ALARM_ID);
   }

   sendMessage(&response);
}

/**
 * Acknowledge alarm
 */
void ClientSession::acknowledgeAlarm(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   // Get alarm id and it's source object
   uint32_t alarmId = 0;
   TCHAR hdref[MAX_HELPDESK_REF_LEN];
   shared_ptr<NetObj> object;
   bool byHelpdeskRef;
   if (request.isFieldExist(VID_HELPDESK_REF))
   {
      request.getFieldAsString(VID_HELPDESK_REF, hdref, MAX_HELPDESK_REF_LEN);
      object = GetAlarmSourceObject(hdref);
      byHelpdeskRef = true;
   }
   else
   {
      alarmId = request.getFieldAsUInt32(VID_ALARM_ID);
      object = GetAlarmSourceObject(alarmId);
      byHelpdeskRef = false;
   }
   if (object != nullptr)
   {
      // User should have "acknowledge alarm" right to the object
      if (object->checkAccessRights(m_userId, OBJECT_ACCESS_UPDATE_ALARMS))
      {
			response.setField(VID_RCC,
            byHelpdeskRef ?
            AckAlarmByHDRef(hdref, this, request.getFieldAsUInt16(VID_STICKY_FLAG) != 0, request.getFieldAsUInt32(VID_TIMESTAMP)) :
            AckAlarmById(alarmId, this, request.getFieldAsUInt16(VID_STICKY_FLAG) != 0, request.getFieldAsUInt32(VID_TIMESTAMP), true));
      }
      else
      {
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
			WriteAuditLog(AUDIT_OBJECTS, FALSE, m_userId, m_workstation, m_id, object->getId(), _T("Access denied on acknowledged alarm on object %s"), object->getName());
      }
   }
   else
   {
      // Normally, for existing alarms object will not be nullptr,
      // so we assume that alarm id is invalid
      response.setField(VID_RCC, RCC_INVALID_ALARM_ID);
   }

   sendMessage(response);
}

/**
 * Terminate bulk alarms
 */
void ClientSession::bulkResolveAlarms(const NXCPMessage& request, bool terminate)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   IntegerArray<uint32_t> alarmIds, failIds, failCodes;
   request.getFieldAsInt32Array(VID_ALARM_ID_LIST, &alarmIds);

   ResolveAlarmsById(alarmIds, &failIds, &failCodes, this, terminate, true);
   response.setField(VID_RCC, RCC_SUCCESS);
   if (failIds.size() > 0)
   {
      response.setFieldFromInt32Array(VID_ALARM_ID_LIST, &failIds);
      response.setFieldFromInt32Array(VID_FAIL_CODE_LIST, &failCodes);
   }

   sendMessage(response);
}

/**
 * Resolve/Terminate alarm
 */
void ClientSession::resolveAlarm(const NXCPMessage& request, bool terminate)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   // Get alarm id and its source object
   uint32_t alarmId = 0;
   TCHAR hdref[MAX_HELPDESK_REF_LEN];
   shared_ptr<NetObj> object;
   bool byHelpdeskRef;
   if (request.isFieldExist(VID_HELPDESK_REF))
   {
      request.getFieldAsString(VID_HELPDESK_REF, hdref, MAX_HELPDESK_REF_LEN);
      object = GetAlarmSourceObject(hdref);
      byHelpdeskRef = true;
   }
   else
   {
      alarmId = request.getFieldAsUInt32(VID_ALARM_ID);
      object = GetAlarmSourceObject(alarmId);
      byHelpdeskRef = false;
   }
   if (object != nullptr)
   {
      // User should have "terminate alarms" right to the object for terminate and "update alarms" right for resolve
      if (object->checkAccessRights(m_userId, terminate ? OBJECT_ACCESS_TERM_ALARMS : OBJECT_ACCESS_UPDATE_ALARMS))
      {
         response.setField(VID_RCC,
            byHelpdeskRef ?
            ResolveAlarmByHDRef(hdref, this, terminate) :
            ResolveAlarmById(alarmId, this, terminate, true));
      }
      else
      {
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
			WriteAuditLog(AUDIT_OBJECTS, FALSE, m_userId, m_workstation, m_id, object->getId(),
            _T("Access denied on %s alarm on object %s"), terminate ? _T("terminate") : _T("resolve"), object->getName());
      }
   }
   else
   {
      // Normally, for existing alarms object will not be nullptr,
      // so we assume that alarm id is invalid
      response.setField(VID_RCC, RCC_INVALID_ALARM_ID);
   }

   sendMessage(response);
}

/**
 * Open issue in helpdesk system from given alarm
 */
void ClientSession::openHelpdeskIssue(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   // Get alarm id and it's source object
   uint32_t alarmId = request.getFieldAsUInt32(VID_ALARM_ID);
   shared_ptr<NetObj> object = GetAlarmSourceObject(alarmId);
   if (object != nullptr)
   {
      if (object->checkAccessRights(m_userId, OBJECT_ACCESS_CREATE_ISSUE))
      {
         TCHAR hdref[MAX_HELPDESK_REF_LEN];
         response.setField(VID_RCC, OpenHelpdeskIssue(alarmId, this, hdref));
         response.setField(VID_HELPDESK_REF, hdref);
         WriteAuditLog(AUDIT_OBJECTS, TRUE, m_userId, m_workstation, m_id, object->getId(),
            _T("Helpdesk issue created successfully from alarm on object %s"), object->getName());
      }
      else
      {
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
			WriteAuditLog(AUDIT_OBJECTS, FALSE, m_userId, m_workstation, m_id, object->getId(),
            _T("Access denied on creating issue from alarm on object %s"), object->getName());
      }
   }
   else
   {
      // Normally, for existing alarms object will not be nullptr,
      // so we assume that alarm id is invalid
      response.setField(VID_RCC, RCC_INVALID_ALARM_ID);
   }

   sendMessage(response);
}

/**
 * Get helpdesk URL for given alarm
 */
void ClientSession::getHelpdeskUrl(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   // Get alarm id and it's source object
   uint32_t alarmId = request.getFieldAsUInt32(VID_ALARM_ID);
   shared_ptr<NetObj> object = GetAlarmSourceObject(alarmId);
   if (object != nullptr)
   {
      if (object->checkAccessRights(m_userId, OBJECT_ACCESS_READ_ALARMS))
      {
         TCHAR url[MAX_PATH];
         response.setField(VID_RCC, GetHelpdeskIssueUrlFromAlarm(alarmId, m_userId, url, MAX_PATH, this));
         response.setField(VID_URL, url);
      }
      else
      {
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
			WriteAuditLog(AUDIT_OBJECTS, FALSE, m_userId, m_workstation, m_id, object->getId(),
            _T("Access denied on getting helpdesk URL for alarm on object %s"), object->getName());
      }
   }
   else
   {
      // Normally, for existing alarms object will not be nullptr,
      // so we assume that alarm id is invalid
      response.setField(VID_RCC, RCC_INVALID_ALARM_ID);
   }

   sendMessage(response);
}

/**
 * Unlink helpdesk issue from alarm
 */
void ClientSession::unlinkHelpdeskIssue(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   // Get alarm id and it's source object
   uint32_t alarmId = 0;
   TCHAR hdref[MAX_HELPDESK_REF_LEN];
   shared_ptr<NetObj> object;
   bool byHelpdeskRef;
   if (request.isFieldExist(VID_HELPDESK_REF))
   {
      request.getFieldAsString(VID_HELPDESK_REF, hdref, MAX_HELPDESK_REF_LEN);
      object = GetAlarmSourceObject(hdref);
      byHelpdeskRef = true;
   }
   else
   {
      alarmId = request.getFieldAsUInt32(VID_ALARM_ID);
      object = GetAlarmSourceObject(alarmId);
      byHelpdeskRef = false;
   }
   if (object != nullptr)
   {
      // User should have "update alarms" right to the object and "unlink issues" global right
      if (object->checkAccessRights(m_userId, OBJECT_ACCESS_UPDATE_ALARMS) && checkSystemAccessRights(SYSTEM_ACCESS_UNLINK_ISSUES))
      {
         response.setField(VID_RCC,
            byHelpdeskRef ?
            UnlinkHelpdeskIssueByHDRef(hdref, this) :
            UnlinkHelpdeskIssueById(alarmId, this));
      }
      else
      {
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
			WriteAuditLog(AUDIT_OBJECTS, FALSE, m_userId, m_workstation, m_id, object->getId(),
            _T("Access denied on unlinking helpdesk issue from alarm on object %s"), object->getName());
      }
   }
   else
   {
      // Normally, for existing alarms object will not be nullptr,
      // so we assume that alarm id is invalid
      response.setField(VID_RCC, RCC_INVALID_ALARM_ID);
   }

   sendMessage(response);
}

/**
 * Get list of incident summaries
 *
 * Expected input parameters (all optional):
 * VID_OBJECT_ID        Source object ID (0 = any object)
 * VID_INCIDENT_STATE   Int32 array of incident states to include (absent or empty = all states)
 * VID_TIME_FROM        Earliest creation time (0 = unbounded)
 * VID_TIME_TO          Latest creation time (0 = unbounded)
 * VID_MAX_RECORDS      Maximum number of summaries to return, newest first (0 = server default)
 *
 * Request is served from memory when only active states are requested without time range or limit,
 * otherwise from the database (closed incidents are not kept in memory).
 */
void ClientSession::getIncidents(const NXCPMessage& request)
{
   IntegerArray<uint32_t> requestedStates;
   request.getFieldAsInt32Array(VID_INCIDENT_STATE, &requestedStates);

   IntegerArray<int32_t> states(requestedStates.size());
   for (int i = 0; i < requestedStates.size(); i++)
   {
      uint32_t state = requestedStates.get(i);
      if (state > INCIDENT_STATE_CLOSED)
      {
         NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
         response.setField(VID_RCC, RCC_INVALID_INCIDENT_STATE);
         sendMessage(response);
         return;
      }
      states.add(static_cast<int32_t>(state));
   }

   SendIncidentsToClient(request.getFieldAsUInt32(VID_OBJECT_ID), states, request.getFieldAsTime(VID_TIME_FROM),
      request.getFieldAsTime(VID_TIME_TO), request.getFieldAsInt32(VID_MAX_RECORDS), request.getId(), this);
}

/**
 * Get incident details
 */
void ClientSession::getIncidentDetails(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   uint32_t incidentId = request.getFieldAsUInt32(VID_INCIDENT_ID);
   shared_ptr<Incident> incident = LoadIncidentById(incidentId);
   if (incident != nullptr)
   {
      shared_ptr<NetObj> object = FindObjectById(incident->getSourceObjectId());
      if ((object != nullptr) && object->checkAccessRights(m_userId, OBJECT_ACCESS_READ))
      {
         incident->fillMessage(&response);
         response.setField(VID_RCC, RCC_SUCCESS);
      }
      else
      {
         writeAuditLog(AUDIT_OBJECTS, false, incident->getSourceObjectId(), L"Access denied on reading incident [%u]", incidentId);
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_INCIDENT_ID);
   }

   sendMessage(response);
}

/**
 * Create new incident
 */
void ClientSession::createIncident(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   uint32_t objectId = request.getFieldAsUInt32(VID_OBJECT_ID);
   shared_ptr<NetObj> object = FindObjectById(objectId);

   if (object == nullptr)
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }
   else if (!object->checkAccessRights(m_userId, OBJECT_ACCESS_MANAGE_INCIDENTS))
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }
   else
   {
      TCHAR title[256];
      request.getFieldAsString(VID_INCIDENT_TITLE, title, 256);
      TCHAR *initialComment = request.getFieldAsString(VID_COMMENTS);
      uint32_t alarmId = request.getFieldAsUInt32(VID_SOURCE_ALARM_ID);

      uint32_t incidentId;
      uint32_t rcc = CreateIncident(objectId, title, initialComment, alarmId, m_userId, &incidentId);
      MemFree(initialComment);
      response.setField(VID_RCC, rcc);
      if (rcc == RCC_SUCCESS)
         response.setField(VID_INCIDENT_ID, incidentId);
   }

   sendMessage(response);
}

/**
 * Update incident title
 */
void ClientSession::updateIncident(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   uint32_t incidentId = request.getFieldAsUInt32(VID_INCIDENT_ID);
   shared_ptr<Incident> incident = FindIncidentById(incidentId);
   if (incident != nullptr)
   {
      shared_ptr<NetObj> object = FindObjectById(incident->getSourceObjectId());
      if ((object != nullptr) && object->checkAccessRights(m_userId, OBJECT_ACCESS_MANAGE_INCIDENTS))
      {
         TCHAR title[256];
         request.getFieldAsString(VID_INCIDENT_TITLE, title, 256);
         response.setField(VID_RCC, UpdateIncident(incidentId, title, m_userId));
      }
      else
      {
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_INCIDENT_ID);
   }

   sendMessage(response);
}

/**
 * Change incident state
 */
void ClientSession::changeIncidentState(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   uint32_t incidentId = request.getFieldAsUInt32(VID_INCIDENT_ID);
   int newState = request.getFieldAsInt16(VID_INCIDENT_STATE);
   wchar_t *comment = request.getFieldAsString(VID_COMMENTS);
   shared_ptr<Incident> incident = FindIncidentById(incidentId);

   if (incident != nullptr)
   {
      shared_ptr<NetObj> object = FindObjectById(incident->getSourceObjectId());
      if ((object != nullptr) && object->checkAccessRights(m_userId, OBJECT_ACCESS_MANAGE_INCIDENTS))
      {
         response.setField(VID_RCC, incident->changeState(newState, m_userId, comment));
      }
      else
      {
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_INCIDENT_ID);
   }

   MemFree(comment);
   sendMessage(response);
}

/**
 * Assign incident to user
 */
void ClientSession::assignIncident(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   uint32_t incidentId = request.getFieldAsUInt32(VID_INCIDENT_ID);
   uint32_t userId = request.getFieldAsUInt32(VID_USER_ID);
   shared_ptr<Incident> incident = FindIncidentById(incidentId);
   if (incident != nullptr)
   {
      shared_ptr<NetObj> object = FindObjectById(incident->getSourceObjectId());
      if ((object != nullptr) && object->checkAccessRights(m_userId, OBJECT_ACCESS_MANAGE_INCIDENTS))
      {
         response.setField(VID_RCC, AssignIncident(incidentId, userId, m_userId));
      }
      else
      {
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_INCIDENT_ID);
   }

   sendMessage(response);
}

/**
 * Link alarm to incident
 */
void ClientSession::linkAlarmToIncident(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   uint32_t incidentId = request.getFieldAsUInt32(VID_INCIDENT_ID);
   uint32_t alarmId = request.getFieldAsUInt32(VID_ALARM_ID);
   shared_ptr<Incident> incident = FindIncidentById(incidentId);
   if (incident != nullptr)
   {
      shared_ptr<NetObj> object = FindObjectById(incident->getSourceObjectId());
      if ((object != nullptr) && object->checkAccessRights(m_userId, OBJECT_ACCESS_MANAGE_INCIDENTS))
      {
         response.setField(VID_RCC, LinkAlarmToIncident(incidentId, alarmId, m_userId));
      }
      else
      {
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_INCIDENT_ID);
   }

   sendMessage(response);
}

/**
 * Unlink alarm from incident
 */
void ClientSession::unlinkAlarmFromIncident(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   uint32_t incidentId = request.getFieldAsUInt32(VID_INCIDENT_ID);
   uint32_t alarmId = request.getFieldAsUInt32(VID_ALARM_ID);
   shared_ptr<Incident> incident = FindIncidentById(incidentId);
   if (incident != nullptr)
   {
      shared_ptr<NetObj> object = FindObjectById(incident->getSourceObjectId());
      if ((object != nullptr) && object->checkAccessRights(m_userId, OBJECT_ACCESS_MANAGE_INCIDENTS))
      {
         response.setField(VID_RCC, UnlinkAlarmFromIncident(incidentId, alarmId, m_userId));
      }
      else
      {
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_INCIDENT_ID);
   }

   sendMessage(response);
}

/**
 * Add comment to incident
 */
void ClientSession::addIncidentComment(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   uint32_t incidentId = request.getFieldAsUInt32(VID_INCIDENT_ID);
   shared_ptr<Incident> incident = FindIncidentById(incidentId);
   if (incident != nullptr)
   {
      shared_ptr<NetObj> object = FindObjectById(incident->getSourceObjectId());
      if ((object != nullptr) && object->checkAccessRights(m_userId, OBJECT_ACCESS_MANAGE_INCIDENTS))
      {
         TCHAR *text = request.getFieldAsString(VID_COMMENTS);
         uint32_t commentId;
         uint32_t rcc = AddIncidentComment(incidentId, text, m_userId, &commentId);
         response.setField(VID_RCC, rcc);
         if (rcc == RCC_SUCCESS)
            response.setField(VID_COMMENT_ID, commentId);
         MemFree(text);
      }
      else
      {
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_INCIDENT_ID);
   }

   sendMessage(response);
}

/**
 * Get incident activity log
 */
void ClientSession::getIncidentActivity(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   uint32_t incidentId = request.getFieldAsUInt32(VID_INCIDENT_ID);
   shared_ptr<Incident> incident = LoadIncidentById(incidentId);
   if (incident != nullptr)
   {
      shared_ptr<NetObj> object = FindObjectById(incident->getSourceObjectId());
      if ((object != nullptr) && object->checkAccessRights(m_userId, OBJECT_ACCESS_READ))
      {
         response.setField(VID_RCC, GetIncidentActivity(incidentId, &response));
      }
      else
      {
         writeAuditLog(AUDIT_OBJECTS, false, incident->getSourceObjectId(), L"Access denied on reading activity log for incident [%u]", incidentId);
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_INCIDENT_ID);
   }

   sendMessage(response);
}

/**
 * Get comments for given alarm
 */
void ClientSession::getAlarmComments(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   // Get alarm id and it's source object
   uint32_t alarmId = request.getFieldAsUInt32(VID_ALARM_ID);
   shared_ptr<NetObj> object = GetAlarmSourceObject(alarmId, false, true);
   if (object != nullptr)
   {
      // User should have "view alarms" right to the object
		if (object->checkAccessRights(m_userId, OBJECT_ACCESS_READ_ALARMS))
      {
			response.setField(VID_RCC, GetAlarmComments(alarmId, &response));
      }
      else
      {
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
      }
   }
   else
   {
      // Normally, for existing alarms object will not be nullptr,
      // so we assume that alarm id is invalid
      response.setField(VID_RCC, RCC_INVALID_ALARM_ID);
   }

   sendMessage(response);
}

/**
 * Update alarm comment
 */
void ClientSession::updateAlarmComment(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   // Get alarm id and it's source object
   uint32_t alarmId = 0;
   TCHAR hdref[MAX_HELPDESK_REF_LEN];
   shared_ptr<NetObj> object;
   bool byHelpdeskRef;
   if (request.isFieldExist(VID_HELPDESK_REF))
   {
      request.getFieldAsString(VID_HELPDESK_REF, hdref, MAX_HELPDESK_REF_LEN);
      object = GetAlarmSourceObject(hdref);
      byHelpdeskRef = true;
   }
   else
   {
      alarmId = request.getFieldAsUInt32(VID_ALARM_ID);
      object = GetAlarmSourceObject(alarmId);
      byHelpdeskRef = false;
   }
   if (object != nullptr)
   {
      // User should have "update alarm" right to the object
		if (object->checkAccessRights(m_userId, OBJECT_ACCESS_UPDATE_ALARMS))
      {
			uint32_t commentId = request.getFieldAsUInt32(VID_COMMENT_ID);
			TCHAR *text = request.getFieldAsString(VID_COMMENTS);
			response.setField(VID_RCC,
            byHelpdeskRef ?
            AddAlarmComment(hdref, CHECK_NULL(text), m_userId) :
            UpdateAlarmComment(alarmId, &commentId, CHECK_NULL(text), m_userId));
			MemFree(text);
      }
      else
      {
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
      }
   }
   else
   {
      // Normally, for existing alarms object will not be nullptr,
      // so we assume that alarm id is invalid
      response.setField(VID_RCC, RCC_INVALID_ALARM_ID);
   }

   sendMessage(response);
}

/**
 * Delete alarm comment
 */
void ClientSession::deleteAlarmComment(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   // Get alarm id and it's source object
   uint32_t alarmId = request.getFieldAsUInt32(VID_ALARM_ID);
   shared_ptr<NetObj> object = GetAlarmSourceObject(alarmId);
   if (object != nullptr)
   {
      // User should have "acknowledge alarm" right to the object
		if (object->checkAccessRights(m_userId, OBJECT_ACCESS_UPDATE_ALARMS))
      {
			uint32_t commentId = request.getFieldAsUInt32(VID_COMMENT_ID);
			response.setField(VID_RCC, DeleteAlarmCommentByID(alarmId, commentId));
      }
      else
      {
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
      }
   }
   else
   {
      // Normally, for existing alarms object will not be nullptr,
      // so we assume that alarm id is invalid
      response.setField(VID_RCC, RCC_INVALID_ALARM_ID);
   }

   sendMessage(response);
}

/**
 * Create new server action
 */
void ClientSession::createAction(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   if (m_systemAccessRights & SYSTEM_ACCESS_MANAGE_ACTIONS)
   {
      TCHAR actionName[MAX_OBJECT_NAME];
      request.getFieldAsString(VID_ACTION_NAME, actionName, MAX_OBJECT_NAME);
      uint32_t actionId;
      uint32_t rcc = CreateAction(actionName, &actionId);
      response.setField(VID_RCC, rcc);
      if (rcc == RCC_SUCCESS)
         response.setField(VID_ACTION_ID, actionId);   // Send id of new action to client
   }
   else
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }

   sendMessage(response);
}

/**
 * Update existing action's data
 */
void ClientSession::updateAction(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   if (m_systemAccessRights & SYSTEM_ACCESS_MANAGE_ACTIONS)
   {
      response.setField(VID_RCC, ModifyActionFromMessage(request));
   }
   else
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }
   sendMessage(response);
}

/**
 * Delete action
 */
void ClientSession::deleteAction(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   if (m_systemAccessRights & SYSTEM_ACCESS_MANAGE_ACTIONS)
   {
      // Get Id of action to be deleted
      uint32_t actionId = request.getFieldAsUInt32(VID_ACTION_ID);
      if (!GetEventProcessingPolicy()->isActionInUse(actionId))
      {
         response.setField(VID_RCC, DeleteAction(actionId));
      }
      else
      {
         response.setField(VID_RCC, RCC_ACTION_IN_USE);
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }

   sendMessage(response);
}

/**
 * Send action configuration update message
 */
void ClientSession::sendActionDBUpdateMessage(NXCP_MESSAGE *msg)
{
   m_mutexSendActions.lock();
   sendRawMessage(msg);
   m_mutexSendActions.unlock();
   MemFree(msg);
}

/**
 * Process changes in actions
 */
void ClientSession::onActionDBUpdate(UINT32 dwCode, const Action *action)
{
   if (isAuthenticated() && (checkSystemAccessRights(SYSTEM_ACCESS_MANAGE_ACTIONS) || checkSystemAccessRights(SYSTEM_ACCESS_EPP)))
   {
      NXCPMessage msg(CMD_ACTION_DB_UPDATE, 0);
      msg.setField(VID_NOTIFICATION_CODE, dwCode);
      msg.setField(VID_ACTION_ID, action->id);
      if (dwCode != NX_NOTIFY_ACTION_DELETED)
         action->fillMessage(&msg);
      ThreadPoolExecute(g_clientThreadPool, this, &ClientSession::sendActionDBUpdateMessage, msg.serialize(isCompressionEnabled()));
   }
}

/**
 * Send all actions to client
 */
void ClientSession::sendAllActions(const NXCPMessage& request)
{
   NXCPMessage msg(CMD_REQUEST_COMPLETED, request.getId());

   if ((m_systemAccessRights & SYSTEM_ACCESS_MANAGE_ACTIONS) || (m_systemAccessRights & SYSTEM_ACCESS_EPP))
   {
      msg.setField(VID_RCC, RCC_SUCCESS);
      sendMessage(msg);
      m_mutexSendActions.lock();
      SendActionsToClient(this, request.getId());
      m_mutexSendActions.unlock();
   }
   else
   {
      msg.setField(VID_RCC, RCC_ACCESS_DENIED);
      sendMessage(msg);
   }
}

/**
 * Poll output writer that sends poll output to client as CMD_POLLING_INFO messages
 */
class ClientSessionPollOutputWriter : public PollOutputWriter
{
private:
   ClientSession *m_session;
   uint32_t m_requestId;

public:
   ClientSessionPollOutputWriter(ClientSession *session, uint32_t requestId)
   {
      m_session = session;
      m_requestId = requestId;
   }

   virtual void write(PollOutputLevel level, const wchar_t *text) override;
};

/**
 * Send poll output message to client. Client expects message level as marker character 0x7F followed by
 * level code at the beginning of the text, and line terminator at the end.
 */
void ClientSessionPollOutputWriter::write(PollOutputLevel level, const wchar_t *text)
{
   StringBuffer line;
   switch(level)
   {
      case PollOutputLevel::INFO:
         line.append(L'\x7F');
         line.append(L'i');
         break;
      case PollOutputLevel::WARNING:
         line.append(L'\x7F');
         line.append(L'w');
         break;
      case PollOutputLevel::FAILURE:
         line.append(L'\x7F');
         line.append(L'e');
         break;
      default:
         break;
   }
   line.append(text);
   line.append(L"\r\n");

   NXCPMessage msg(CMD_POLLING_INFO, m_requestId);
   msg.setField(VID_RCC, RCC_OPERATION_IN_PROGRESS);
   msg.setField(VID_POLLER_MESSAGE, line);
   m_session->sendMessage(msg);
}

/**
 * Perform a forced object poll
 */
void ClientSession::forcedObjectPoll(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   ClientSessionPollOutputWriter output(this, request.getId());

   int pollType = request.getFieldAsUInt16(VID_POLL_TYPE);
   shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID));
   uint32_t rcc = (object != nullptr) ? ValidateForcedPoll(*object, pollType, m_userId) : RCC_INVALID_OBJECT_ID;
   if (rcc == RCC_SUCCESS)
      output.write(PollOutputLevel::NORMAL, L"Poll request accepted, waiting for outstanding polling requests to complete...");
   response.setField(VID_RCC, rcc);
   sendMessage(response);

   if (rcc == RCC_SUCCESS)
   {
      ExecuteForcedPoll(object, pollType, &output);

      NXCPMessage msg(CMD_POLLING_INFO, request.getId());
      msg.setField(VID_RCC, RCC_SUCCESS);
      sendMessage(msg);
   }
}

/**
 * Receive event from user
 */
void ClientSession::onTrap(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   // Find event's source object
   uint32_t objectId = request.getFieldAsUInt32(VID_OBJECT_ID);
   shared_ptr<NetObj> object;
   if (objectId != 0)
	{
      object = FindObjectById(objectId);  // Object is specified explicitely
	}
   else   // Client is the source
	{
      if (m_clientAddr.isLoopback())
      {
			object = FindObjectById(g_dwMgmtNode);
      }
      else
      {
			object = FindNodeByIP(0, m_clientAddr);
      }
	}

   if (object != nullptr)
   {
      // User should have SEND_EVENTS access right to object
      if (object->checkAccessRights(m_userId, OBJECT_ACCESS_SEND_EVENTS))
      {
         uint32_t eventCode = request.getFieldAsUInt32(VID_EVENT_CODE);
			if ((eventCode == 0) && request.isFieldExist(VID_EVENT_NAME))
			{
				TCHAR eventName[256];
				request.getFieldAsString(VID_EVENT_NAME, eventName, 256);
				eventCode = EventCodeFromName(eventName, 0);
			}
		   TCHAR userTag[MAX_USERTAG_LENGTH] = _T("");
			request.getFieldAsString(VID_USER_TAG, userTag, MAX_USERTAG_LENGTH);
			Trim(userTag);

			bool success = EventBuilder(eventCode, *object)
			   .origin(EventOrigin::CLIENT)
			   .originTimestamp(request.getFieldAsTime(VID_ORIGIN_TIMESTAMP))
			   .tag(userTag)
			   .params(request, VID_EVENT_ARG_BASE, VID_EVENT_ARG_NAMES_BASE, VID_NUM_ARGS)
            .post();
         response.setField(VID_RCC, success ? RCC_SUCCESS : RCC_INVALID_EVENT_CODE);
      }
      else
      {
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   sendMessage(response);
}

/**
 * Wake up node
 */
void ClientSession::onWakeUpNode(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   // Find node or interface object
   shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID));
   if (object != nullptr)
   {
      if ((object->getObjectClass() == OBJECT_NODE) ||
          (object->getObjectClass() == OBJECT_INTERFACE))
      {
         if (object->checkAccessRights(m_userId, OBJECT_ACCESS_CONTROL))
         {
            uint32_t rcc;
            if (object->getObjectClass() == OBJECT_NODE)
               rcc = static_cast<Node&>(*object).wakeUp();
            else
               rcc = static_cast<Interface&>(*object).wakeUp();
            response.setField(VID_RCC, rcc);
         }
         else
         {
            response.setField(VID_RCC, RCC_ACCESS_DENIED);
         }
      }
      else
      {
         response.setField(VID_RCC, RCC_INCOMPATIBLE_OPERATION);
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   sendMessage(response);
}

/**
 * Query specific parameter from node
 */
void ClientSession::queryMetric(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   // Find node object
   shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID));
   if (object != nullptr)
   {
      if (object->isDataCollectionTarget())
      {
         TCHAR value[256], name[MAX_PARAM_NAME];
         request.getFieldAsString(VID_NAME, name, MAX_PARAM_NAME);
         uint32_t rcc = static_cast<DataCollectionTarget&>(*object).getMetricForClient(request.getFieldAsUInt16(VID_DCI_SOURCE_TYPE), m_userId, name, value, 256);
         response.setField(VID_RCC, rcc);
         if (rcc == RCC_SUCCESS)
            response.setField(VID_VALUE, value);
      }
      else
      {
         response.setField(VID_RCC, RCC_INCOMPATIBLE_OPERATION);
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   sendMessage(response);
}

/**
 * Query specific list from data collection target
 */
void ClientSession::queryList(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID));
   if (object != nullptr)
   {
      if (object->isDataCollectionTarget())
      {
         wchar_t name[MAX_PARAM_NAME];
         request.getFieldAsString(VID_NAME, name, MAX_PARAM_NAME);
         StringList *value = nullptr;
         uint32_t rcc = static_cast<DataCollectionTarget&>(*object).getListForClient(request.getFieldAsUInt16(VID_DCI_SOURCE_TYPE), m_userId, name, &value);
         response.setField(VID_RCC, rcc);
         if (rcc == RCC_SUCCESS)
            value->fillMessage(&response, VID_STRING_LIST_BASE, VID_STRING_COUNT);
         delete value;
      }
      else
      {
         response.setField(VID_RCC, RCC_INCOMPATIBLE_OPERATION);
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   sendMessage(response);
}

/**
 * Query specific table from node
 */
void ClientSession::queryTable(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   // Find node object
   shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID));
   if (object != nullptr)
   {
      if (object->isDataCollectionTarget())
      {
         TCHAR name[MAX_PARAM_NAME];
         request.getFieldAsString(VID_NAME, name, MAX_PARAM_NAME);

         shared_ptr<Table> table;
         uint32_t rcc = static_cast<DataCollectionTarget&>(*object).getTableForClient(request.getFieldAsUInt16(VID_DCI_SOURCE_TYPE), m_userId, name, &table);
         response.setField(VID_RCC, rcc);
         if (rcc == RCC_SUCCESS)
         {
            table->fillMessage(&response, 0, -1);
         }
      }
      else
      {
         response.setField(VID_RCC, RCC_INCOMPATIBLE_OPERATION);
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   sendMessage(response);
}

/**
 * Edit trap configuration record
 */
void ClientSession::editTrap(const NXCPMessage& request, int operation)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   // Check access rights
   if (checkSystemAccessRights(SYSTEM_ACCESS_CONFIGURE_TRAPS))
   {
      uint32_t trapMappingId, rcc;
      switch(operation)
      {
         case TRAP_CREATE:
            rcc = CreateNewTrapMapping(&trapMappingId);
            response.setField(VID_RCC, rcc);
            if (rcc == RCC_SUCCESS)
            {
               response.setField(VID_TRAP_ID, trapMappingId);
               writeAuditLog(AUDIT_SYSCFG, true, 0, _T("Trap mapping [%u] created"), trapMappingId);
            }
            break;
         case TRAP_UPDATE:
            rcc = UpdateTrapMappingFromMsg(request);
            response.setField(VID_RCC, rcc);
            if (rcc == RCC_SUCCESS)
               writeAuditLog(AUDIT_SYSCFG, true, 0, _T("Trap mapping [%u] updated"), request.getFieldAsUInt32(VID_TRAP_ID));
            break;
         case TRAP_DELETE:
            trapMappingId = request.getFieldAsUInt32(VID_TRAP_ID);
            rcc = DeleteTrapMapping(trapMappingId);
            response.setField(VID_RCC, rcc);
            if (rcc == RCC_SUCCESS)
               writeAuditLog(AUDIT_SYSCFG, true, 0, _T("Trap mapping [%u] deleted"), trapMappingId);
            break;
         default:
				response.setField(VID_RCC, RCC_INVALID_ARGUMENT);
            break;
      }
   }
   else
   {
      // Current user has no rights for trap management
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
      writeAuditLog(AUDIT_SYSCFG, false, 0, _T("Access denied on trap configuration update"));
   }

   sendMessage(response);
}

/**
 * Send all trap configuration records to client
 */
void ClientSession::sendAllTraps(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
	if (checkSystemAccessRights(SYSTEM_ACCESS_CONFIGURE_TRAPS))
   {
      response.setField(VID_RCC, RCC_SUCCESS);
      sendMessage(response);
      SendTrapMappingsToClient(this, request.getId());
   }
   else
   {
      // Current user has no rights for trap management
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
      sendMessage(response);
   }
}

/**
 * Send all trap configuration records to client
 * Send all in one message with less information and don't need a lock
 */
void ClientSession::sendAllTraps2(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
	if (checkSystemAccessRights(SYSTEM_ACCESS_CONFIGURE_TRAPS))
   {
      response.setField(VID_RCC, RCC_SUCCESS);
      CreateTrapMappingMessage(&response);
   }
   else
   {
      // Current user has no rights for trap management
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }
   sendMessage(response);
}

/**
 * Send list of all installed packages to client
 */
void ClientSession::getInstalledPackages(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   bool success = false;
   if (m_systemAccessRights & SYSTEM_ACCESS_MANAGE_PACKAGES)
   {
      DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
      DB_UNBUFFERED_RESULT hResult = DBSelectUnbuffered(hdb, _T("SELECT pkg_id,version,platform,pkg_file,pkg_type,pkg_name,description,command FROM agent_pkg"));
      if (hResult != nullptr)
      {
         response.setField(VID_RCC, RCC_SUCCESS);
         sendMessage(response);
         success = true;

         response.setCode(CMD_PACKAGE_INFO);
         response.deleteAllFields();

         TCHAR buffer[MAX_DB_STRING];
         while(DBFetch(hResult))
         {
            response.setField(VID_PACKAGE_ID, DBGetFieldULong(hResult, 0));
            response.setField(VID_PACKAGE_VERSION, DBGetField(hResult, 1, buffer, MAX_DB_STRING));
            response.setField(VID_PLATFORM_NAME, DBGetField(hResult, 2, buffer, MAX_DB_STRING));
            response.setField(VID_FILE_NAME, DBGetField(hResult, 3, buffer, MAX_DB_STRING));
            response.setField(VID_PACKAGE_TYPE, DBGetField(hResult, 4, buffer, MAX_DB_STRING));
            response.setField(VID_PACKAGE_NAME, DBGetField(hResult, 5, buffer, MAX_DB_STRING));
            response.setField(VID_DESCRIPTION, DBGetField(hResult, 6, buffer, MAX_DB_STRING));
            wchar_t *command = DBGetField(hResult, 7, nullptr, 0);
            response.setField(VID_COMMAND, command);
            MemFree(command);
            sendMessage(response);
            response.deleteAllFields();
         }

         response.setField(VID_PACKAGE_ID, (UINT32)0);
         sendMessage(response);

         DBFreeResult(hResult);
      }
      else
      {
         response.setField(VID_RCC, RCC_DB_FAILURE);
      }
      DBConnectionPoolReleaseConnection(hdb);
   }
   else
   {
      // Current user has no rights for package management
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }

   if (!success)
      sendMessage(response);
}

/**
 * Install package to server
 */
void ClientSession::installPackage(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   if (m_systemAccessRights & SYSTEM_ACCESS_MANAGE_PACKAGES)
   {
      wchar_t packageName[MAX_PACKAGE_NAME_LEN], description[MAX_DB_STRING];
      wchar_t packageVersion[MAX_AGENT_VERSION_LEN], packageType[16], fileName[MAX_DB_STRING];
      wchar_t platform[MAX_PLATFORM_NAME_LEN];

      request.getFieldAsString(VID_PACKAGE_NAME, packageName, MAX_PACKAGE_NAME_LEN);
      request.getFieldAsString(VID_DESCRIPTION, description, MAX_DB_STRING);
      request.getFieldAsString(VID_FILE_NAME, fileName, MAX_DB_STRING);
      request.getFieldAsString(VID_PACKAGE_VERSION, packageVersion, MAX_AGENT_VERSION_LEN);
      request.getFieldAsString(VID_PACKAGE_TYPE, packageType, 16);
      request.getFieldAsString(VID_PLATFORM_NAME, platform, MAX_PLATFORM_NAME_LEN);
      SharedString command = request.getFieldAsSharedString(VID_COMMAND);

      // Remove possible path specification from file name
      const wchar_t *cleanFileName = GetCleanFileName(fileName);

      if (IsValidObjectName(cleanFileName, true) && IsValidObjectName(packageName))
      {
         // Check if same package already exist
         if (!IsPackageInstalled(packageName, packageVersion, platform))
         {
            // Check for duplicate file name
            if (!IsDuplicatePackageFileName(cleanFileName))
            {
               wchar_t fullFileName[MAX_PATH];
               wcscpy(fullFileName, g_netxmsdDataDir);
               wcscat(fullFileName, DDIR_PACKAGES);
               wcscat(fullFileName, FS_PATH_SEPARATOR);
               wcscat(fullFileName, cleanFileName);

               ServerDownloadFileInfo *fInfo = new ServerDownloadFileInfo(fullFileName,
                  [] (const TCHAR *fileName, uint32_t uploadData, bool success) -> void
                  {
                     if (!success)
                     {
                        DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
                        ExecuteQueryOnObject(hdb, uploadData, _T("DELETE FROM agent_pkg WHERE pkg_id=?"));
                        DBConnectionPoolReleaseConnection(hdb);
                     }
                  });
               if (fInfo->open())
               {
                  uint32_t packageId = CreateUniqueId(IDG_PACKAGE);
                  fInfo->setUploadData(packageId);
                  m_downloadFileMap.set(request.getId(), fInfo);
                  response.setField(VID_RCC, RCC_SUCCESS);
                  response.setField(VID_PACKAGE_ID, packageId);

                  // Create record in database
                  fInfo->updatePackageDBInfo(description, packageName, packageVersion, packageType, platform, cleanFileName, command);
                  writeAuditLog(AUDIT_SYSCFG, true, 0, _T("New agent package \"%s\" [%u] version \"%s\" for platform \"%s\" installed"), packageName, packageId, packageVersion, platform);
               }
               else
               {
                  debugPrintf(5, _T("Cannot install agent package file \"%s\" (I/O error)"), cleanFileName);
                  delete fInfo;
                  response.setField(VID_RCC, RCC_IO_ERROR);
               }
            }
            else
            {
               debugPrintf(5, _T("Cannot install agent package file \"%s\" (same file name already used by another package)"), cleanFileName);
               response.setField(VID_RCC, RCC_PACKAGE_FILE_EXIST);
            }
         }
         else
         {
            debugPrintf(5, _T("Cannot install agent package file \"%s\" (pakage with same metadata already installed)"), cleanFileName);
            response.setField(VID_RCC, RCC_DUPLICATE_PACKAGE);
         }
      }
      else
      {
         debugPrintf(5, _T("Cannot install agent package file \"%s\" (unacceptable file name)"), cleanFileName);
         response.setField(VID_RCC, RCC_INVALID_OBJECT_NAME);
      }
   }
   else
   {
      // Current user has no rights for package management
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
      writeAuditLog(AUDIT_SYSCFG, false, 0, _T("Access denied on agent package installation"));
   }

   sendMessage(response);
}

/**
 * Update metadata for already installed package
 */
void ClientSession::updatePackageMetadata(const NXCPMessage& request)
{
   NXCPMessage msg(CMD_REQUEST_COMPLETED, request.getId());

   if (m_systemAccessRights & SYSTEM_ACCESS_MANAGE_PACKAGES)
   {
      TCHAR packageName[MAX_PACKAGE_NAME_LEN], description[MAX_DB_STRING];
      TCHAR packageVersion[MAX_AGENT_VERSION_LEN], packageType[16];
      TCHAR platform[MAX_PLATFORM_NAME_LEN];

      request.getFieldAsString(VID_PACKAGE_NAME, packageName, MAX_PACKAGE_NAME_LEN);
      request.getFieldAsString(VID_DESCRIPTION, description, MAX_DB_STRING);
      request.getFieldAsString(VID_PACKAGE_VERSION, packageVersion, MAX_AGENT_VERSION_LEN);
      request.getFieldAsString(VID_PACKAGE_TYPE, packageType, 16);
      request.getFieldAsString(VID_PLATFORM_NAME, platform, MAX_PLATFORM_NAME_LEN);
      SharedString command = request.getFieldAsSharedString(VID_COMMAND);

      uint32_t packageId = request.getFieldAsUInt32(VID_PACKAGE_ID);
      if (IsValidPackageId(packageId))
      {
         if (IsValidObjectName(packageName))
         {
            bool success = false;
            DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
            DB_STATEMENT hStmt = DBPrepare(hdb, _T("UPDATE agent_pkg SET pkg_name=?,version=?,description=?,platform=?,pkg_type=?,command=? WHERE pkg_id=?"));
            if (hStmt != nullptr)
            {
               DBBind(hStmt, 1, DB_SQLTYPE_VARCHAR, packageName, DB_BIND_STATIC);
               DBBind(hStmt, 2, DB_SQLTYPE_VARCHAR, packageVersion, DB_BIND_STATIC);
               DBBind(hStmt, 3, DB_SQLTYPE_VARCHAR, description, DB_BIND_STATIC);
               DBBind(hStmt, 4, DB_SQLTYPE_VARCHAR, platform, DB_BIND_STATIC);
               DBBind(hStmt, 5, DB_SQLTYPE_VARCHAR, packageType, DB_BIND_STATIC);
               DBBind(hStmt, 6, DB_SQLTYPE_VARCHAR, command, DB_BIND_STATIC, 4000);
               DBBind(hStmt, 7, DB_SQLTYPE_INTEGER, packageId);
               success = DBExecute(hStmt);
               DBFreeStatement(hStmt);

               if (success)
                  writeAuditLog(AUDIT_SYSCFG, true, 0, _T("Agent package \"%s\" [%u] version \"%s\" for platform \"%s\" updated"), packageName, packageId, packageVersion, platform);
            }
            DBConnectionPoolReleaseConnection(hdb);
            msg.setField(VID_RCC, success ? RCC_SUCCESS : RCC_DB_FAILURE);
         }
         else
         {
            msg.setField(VID_RCC, RCC_INVALID_OBJECT_NAME);
         }
      }
      else
      {
         msg.setField(VID_RCC, RCC_INVALID_PACKAGE_ID);
      }
   }
   else
   {
      // Current user has no rights for package management
      msg.setField(VID_RCC, RCC_ACCESS_DENIED);
      writeAuditLog(AUDIT_SYSCFG, false, 0, L"Access denied on agent package metadata update");
   }

   sendMessage(msg);
}

/**
 * Remove package from server
 */
void ClientSession::removePackage(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   if (m_systemAccessRights & SYSTEM_ACCESS_MANAGE_PACKAGES)
   {
      uint32_t packageId = request.getFieldAsUInt32(VID_PACKAGE_ID);
      uint32_t rcc = UninstallPackage(packageId);
      if (rcc == RCC_SUCCESS)
      {
         writeAuditLog(AUDIT_SYSCFG, true, 0, L"Agent package [%u] removed", packageId);
      }
      response.setField(VID_RCC, rcc);
   }
   else
   {
      // Current user has no rights for package management
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
      writeAuditLog(AUDIT_SYSCFG, false, 0, L"Access denied on agent package removal");
   }

   sendMessage(response);
}

/**
 * Deplay package to node(s)
 */
void ClientSession::deployPackage(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   if (m_systemAccessRights & SYSTEM_ACCESS_MANAGE_PACKAGES)
   {
      // Get package ID
      uint32_t packageId = request.getFieldAsUInt32(VID_PACKAGE_ID);

      SharedObjectArray<Node> nodeList;

      PackageDetails package;
      uint32_t rcc = GetPackageDetails(packageId, &package);
      if (rcc == RCC_SUCCESS)
      {
         // Create list of nodes for deployment
         IntegerArray<uint32_t> objectList;
         request.getFieldAsInt32Array(VID_OBJECT_LIST, &objectList);
         for(int i = 0; i < objectList.size(); i++)
         {
            shared_ptr<NetObj> object = FindObjectById(objectList.get(i));
            if (object != nullptr)
            {
               if (object->checkAccessRights(m_userId, OBJECT_ACCESS_READ))
               {
                  if (object->getObjectClass() == OBJECT_NODE)
                  {
                     // Check if this node already in the list
                     if (object->checkAccessRights(m_userId, OBJECT_ACCESS_MODIFY | OBJECT_ACCESS_CONTROL | OBJECT_ACCESS_UPLOAD))
                     {
                        int j;
                        for(j = 0; j < nodeList.size(); j++)
                           if (nodeList.get(j)->getId() == objectList.get(i))
                              break;
                        if (j == nodeList.size())
                        {
                           nodeList.add(static_pointer_cast<Node>(object));
                        }
                     }
                     else
                     {
                        rcc = RCC_ACCESS_DENIED;
                        break;
                     }
                  }
                  else
                  {
                     object->addChildNodesToList(&nodeList, m_userId);
                  }
               }
               else
               {
                  rcc = RCC_ACCESS_DENIED;
                  break;
               }
            }
            else
            {
               rcc = RCC_INVALID_OBJECT_ID;
               break;
            }
         }
      }

      if ((rcc == RCC_SUCCESS) && !nodeList.isEmpty())
      {
         time_t now = time(nullptr);
         for(int i = 0; i < nodeList.size(); i++)
         {
            Node *node = nodeList.get(i);
            if (node->getStatus() == STATUS_UNMANAGED)
            {
               debugPrintf(5, L"Deployment of package [%u] skipped for unmanaged node \"%s\" [%u]", packageId, node->getName(), node->getId());
               continue;
            }
            auto job = make_shared<PackageDeploymentJob>(node->getId(), m_userId, now, package);
            if (job->createDatabaseRecord())
            {
               debugPrintf(5, L"Scheduled deployment of package [%u] on node \"%s\" [%u]", packageId, node->getName(), node->getId());
               writeAuditLog(AUDIT_OBJECTS, true, node->getId(), L"Started deployment of package \"%s\" [%u]", package.name, packageId);
               RegisterPackageDeploymentJob(job);
            }
            else
            {
               debugPrintf(5, L"Cannot create database record for deployment job [%u] on node \"%s\" [%u]", job->getId(), node->getName(), node->getId());
               rcc = RCC_DB_FAILURE;
            }
         }
      }

      response.setField(VID_RCC, rcc);
   }
   else
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
      writeAuditLog(AUDIT_SYSCFG, false, 0, L"Access denied on starting package deployment");
   }

   sendMessage(response);
}

/**
 * Get package deployment jobs
 */
void ClientSession::getPackageDeploymentJobs(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   GetPackageDeploymentJobs(&response, m_userId);
   response.setField(VID_RCC, RCC_SUCCESS);
   sendMessage(response);
}

/**
 * Cancel package deployment job
 */
void ClientSession::cancelPackageDeploymentJob(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   uint32_t jobId = request.getFieldAsUInt32(VID_JOB_ID);
   uint32_t nodeId;
   uint32_t rcc = CancelPackageDeploymentJob(jobId, m_userId, &nodeId);
   if (rcc == RCC_SUCCESS)
      writeAuditLog(AUDIT_OBJECTS, true, nodeId, L"Scheduled package deployment job [%u] cancelled", jobId);
   else if (rcc == RCC_ACCESS_DENIED)
      writeAuditLog(AUDIT_OBJECTS, false, nodeId, L"Access denied on cancelling scheduled package deployment job [%u]", jobId);
   response.setField(VID_RCC, rcc);
   sendMessage(response);
}

/**
 * Get list of parameters supported by given node
 */
void ClientSession::getParametersList(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID));
   if (object != nullptr)
   {
      if (object->checkAccessRights(m_userId, OBJECT_ACCESS_READ))
      {
         int origin = request.isFieldExist(VID_DCI_SOURCE_TYPE) ? request.getFieldAsInt16(VID_DCI_SOURCE_TYPE) : DS_NATIVE_AGENT;
         uint16_t flags = request.getFieldAsUInt16(VID_FLAGS);
         shared_ptr<Node> node;
         switch(GetMetricListSource(*object, &node))
         {
            case MetricListSource::NODE:
               response.setField(VID_RCC, RCC_SUCCESS);
               if (node != nullptr)
                  node->writeParamListToMessage(&response, origin, flags);
               break;
            case MetricListSource::ALL_NODES:
               response.setField(VID_RCC, RCC_SUCCESS);
               WriteFullParamListToMessage(&response, origin, flags);
               break;
            default:
               response.setField(VID_RCC, RCC_INCOMPATIBLE_OPERATION);
               break;
         }
      }
      else
      {
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   sendMessage(response);
}

/**
 * Get list of supported lists for given node
 */
void ClientSession::getListsList(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID));
   if (object != nullptr)
   {
      if (object->checkAccessRights(m_userId, OBJECT_ACCESS_READ))
      {
         shared_ptr<Node> node;
         switch(GetMetricListSource(*object, &node))
         {
            case MetricListSource::NODE:
               response.setField(VID_RCC, RCC_SUCCESS);
               if (node != nullptr)
                  node->writeListListToMessage(&response);
               break;
            case MetricListSource::ALL_NODES:
               response.setField(VID_RCC, RCC_SUCCESS);
               WriteFullListListToMessage(&response);
               break;
            default:
               response.setField(VID_RCC, RCC_INCOMPATIBLE_OPERATION);
               break;
         }
      }
      else
      {
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   sendMessage(response);
}

/**
 * Get user variable
 */
void ClientSession::getUserVariable(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   uint32_t userId = request.isFieldExist(VID_USER_ID) ? request.getFieldAsUInt32(VID_USER_ID) : m_userId;
   if ((userId == m_userId) || (m_systemAccessRights & SYSTEM_ACCESS_MANAGE_USERS))
   {
      wchar_t *name = request.getFieldAsString(VID_NAME);
      wchar_t *value = nullptr;
      uint32_t rcc = GetUserVariable(userId, CHECK_NULL_EX(name), &value);
      if (rcc == RCC_SUCCESS)
         response.setField(VID_VALUE, value);
      response.setField(VID_RCC, rcc);
      MemFree(value);
      MemFree(name);
   }
   else
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }

   sendMessage(response);
}

/**
 * Set user variable
 */
void ClientSession::setUserVariable(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   uint32_t userId = request.isFieldExist(VID_USER_ID) ? request.getFieldAsUInt32(VID_USER_ID) : m_userId;
   if ((userId == m_userId) || (m_systemAccessRights & SYSTEM_ACCESS_MANAGE_USERS))
   {
      wchar_t *name = request.getFieldAsString(VID_NAME);
      wchar_t *value = request.getFieldAsString(VID_VALUE);
      response.setField(VID_RCC, SetUserVariable(userId, name, value));
      MemFree(value);
      MemFree(name);
   }
   else
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }

   sendMessage(response);
}

/**
 * Enumerate user variables. Response contains name/value pairs starting at VID_VARLIST_BASE
 * with stride 2, count is in VID_NUM_VARIABLES. Optional VID_SEARCH_PATTERN limits the result.
 */
void ClientSession::enumUserVariables(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   uint32_t userId = request.isFieldExist(VID_USER_ID) ? request.getFieldAsUInt32(VID_USER_ID) : m_userId;
   if ((userId == m_userId) || (m_systemAccessRights & SYSTEM_ACCESS_MANAGE_USERS))
   {
      wchar_t *pattern = request.getFieldAsString(VID_SEARCH_PATTERN);
      StringMap variables;
      uint32_t rcc = EnumerateUserVariables(userId, pattern, &variables);
      if (rcc == RCC_SUCCESS)
      {
         uint32_t fieldId = VID_VARLIST_BASE;
         for(KeyValuePair<const wchar_t> *v : variables)
         {
            response.setField(fieldId++, v->key);
            response.setField(fieldId++, v->value);
         }
         response.setField(VID_NUM_VARIABLES, variables.size());
      }
      response.setField(VID_RCC, rcc);
      MemFree(pattern);
   }
   else
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }

   sendMessage(response);
}

/**
 * Delete user variable
 */
void ClientSession::deleteUserVariable(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   uint32_t userId = request.isFieldExist(VID_USER_ID) ? request.getFieldAsUInt32(VID_USER_ID) : m_userId;
   if ((userId == m_userId) || (m_systemAccessRights & SYSTEM_ACCESS_MANAGE_USERS))
   {
      wchar_t *name = request.getFieldAsString(VID_NAME);
      response.setField(VID_RCC, DeleteUserVariable(userId, name));
      MemFree(name);
   }
   else
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }

   sendMessage(response);
}

/**
 * Change object's zone
 */
void ClientSession::changeObjectZone(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID));
   if (object != nullptr)
   {
      if (object->checkAccessRights(m_userId, OBJECT_ACCESS_MODIFY))
      {
         int32_t oldZoneUIN = object->getZoneUIN();
         int32_t zoneUIN = request.getFieldAsInt32(VID_ZONE_UIN);
         uint32_t rcc = ChangeObjectZone(object, zoneUIN);
         if ((rcc == RCC_SUCCESS) && (oldZoneUIN != zoneUIN))
            writeAuditLog(AUDIT_OBJECTS, true, object->getId(), L"Object %s moved from zone %d to zone %d", object->getName(), oldZoneUIN, zoneUIN);
         response.setField(VID_RCC, rcc);
      }
      else
      {
         writeAuditLog(AUDIT_OBJECTS, false, object->getId(), L"Access denied on zone change for object %s", object->getName());
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   sendMessage(response);
}

/**
 * Setup encryption with client
 */
void ClientSession::setupEncryption(const NXCPMessage& request)
{
   NXCPMessage msg(CMD_REQUEST_COMPLETED, request.getId());

   m_encryptionLock.lock();
   if (m_encryptionSetupState != EncryptionSetupState::NONE)
   {
      m_encryptionLock.unlock();
      debugPrintf(4, L"Repeated encryption setup request rejected");
      msg.setField(VID_RCC, RCC_OUT_OF_STATE_REQUEST);
      sendMessage(msg);
      return;
   }
   m_encryptionSetupState = EncryptionSetupState::WAITING_FOR_KEY;
   m_encryptionRqId = request.getId();
   m_encryptionLock.unlock();

   // Send request for session key
	PrepareKeyRequestMsg(&msg, g_serverKey, request.getFieldAsBoolean(VID_USE_X509_KEY_FORMAT));
   sendMessage(msg);
   msg.deleteAllFields();

   // Wait for session key. Condition is set by socket reading code after it suspends reading.
   bool handedOver = m_condEncryptionSetup.wait(30000);

   m_encryptionLock.lock();
   bool keyReceived = (m_encryptionSetupState == EncryptionSetupState::KEY_RECEIVED);
   m_encryptionSetupState = EncryptionSetupState::COMPLETED;
   NXCPMessage *keyMessage = m_sessionKeyMessage;
   m_sessionKeyMessage = nullptr;
   m_encryptionLock.unlock();

   // Key can be received just after timeout. Socket reading code that has received it always sets condition
   // right after it stops reading, so waiting here is not limited.
   if (keyReceived && !handedOver)
      m_condEncryptionSetup.wait();

   uint32_t rcc;
   if (keyReceived)
   {
      NXCPEncryptionContext *encryptionContext = nullptr;
      rcc = SetupEncryptionContext(keyMessage, &encryptionContext, nullptr, g_serverKey, NXCP_VERSION);
      if (encryptionContext != nullptr)
      {
         shared_ptr<NXCPEncryptionContext> ctx(encryptionContext);
         m_encryptionLock.lock();
         m_encryptionContext = ctx;
         m_encryptionLock.unlock();
         m_messageReceiver->setEncryptionContext(ctx);
      }
   }
   else
   {
      rcc = RCC_TIMEOUT;
   }
   delete keyMessage;

   // Send final response
   msg.setCode(CMD_REQUEST_COMPLETED);
   msg.setField(VID_RCC, rcc);
   sendMessage(msg);

   // Continue reading from socket suspended after receiving session key
   if (keyReceived)
   {
      m_socketReadSuspended = false;
      readSocketAndWait();
   }
}

/**
 * Get agent's configuration (master file or effective configuration). Cached copy is returned
 * with VID_READ_ONLY set and VID_TIMESTAMP holding cache time when agent is not reachable.
 */
void ClientSession::readAgentConfiguration(const NXCPMessage& request, AgentConfigType type)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   // Get object id and check prerequisites
   shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID));
   if (object != nullptr)
   {
      if (object->getObjectClass() == OBJECT_NODE)
      {
         if (object->checkAccessRights(m_userId, OBJECT_ACCESS_READ_AGENT))
         {
            char *content;
            time_t cacheTime;
            uint32_t rcc = static_cast<Node&>(*object).readAgentConfiguration(type, &content, &cacheTime);
            switch(rcc)
            {
               case ERR_SUCCESS:
                  response.setField(VID_RCC, RCC_SUCCESS);
                  response.setFieldFromUtf8String(VID_CONFIG_FILE, content);
                  response.setField(VID_READ_ONLY, cacheTime != 0);
                  if (cacheTime != 0)
                     response.setFieldFromTime(VID_TIMESTAMP, cacheTime);
                  MemFree(content);
                  break;
               case ERR_ACCESS_DENIED:
                  response.setField(VID_RCC, RCC_ACCESS_DENIED);
                  break;
               case ERR_UNKNOWN_COMMAND:   // agent too old to support requested configuration type
                  response.setField(VID_RCC, RCC_NOT_IMPLEMENTED);
                  break;
               default:
                  response.setField(VID_RCC, RCC_COMM_FAILURE);
                  break;
            }
         }
         else
         {
            response.setField(VID_RCC, RCC_ACCESS_DENIED);
         }
      }
      else
      {
         response.setField(VID_RCC, RCC_INCOMPATIBLE_OPERATION);
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   sendMessage(response);
}

/**
 * Write agent's configuration file
 */
void ClientSession::writeAgentConfigFile(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   // Get object id and check prerequisites
   shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID));
   if (object != nullptr)
   {
      if (object->getObjectClass() == OBJECT_NODE)
      {
         char *content = request.getFieldAsUtf8String(VID_CONFIG_FILE);
         if (content == nullptr)
         {
            response.setField(VID_RCC, RCC_INVALID_ARGUMENT);
         }
         else if (object->checkAccessRights(m_userId, OBJECT_ACCESS_CONFIGURE_AGENT))
         {
            shared_ptr<AgentConnectionEx> pConn = static_cast<Node&>(*object).createAgentConnection();
            if (pConn != nullptr)
            {
               uint32_t agentRCC = pConn->writeConfigFile(content);
               if (agentRCC == ERR_SUCCESS)
               {
                  wchar_t *wcontent = WideStringFromUTF8String(content);
                  writeAuditLogWithValues(AUDIT_SYSCFG, true, object->getId(), nullptr, wcontent, 'T', _T("New agent configuration file successfully uploaded to \"%s\""), object->getName());
                  MemFree(wcontent);
                  static_cast<Node&>(*object).updateAgentConfigCache(AgentConfigType::MASTER_FILE, content);
               }

               if ((request.getFieldAsUInt16(VID_APPLY_FLAG) != 0) && (agentRCC == ERR_SUCCESS))
               {
                  StringList list;
                  agentRCC = pConn->executeCommand(_T("Agent.Restart"), list);
                  writeAuditLog(AUDIT_SYSCFG, true, object->getId(), _T("Agent on \"%s\" restarted"), object->getName());
               }

               switch(agentRCC)
               {
                  case ERR_SUCCESS:
                     response.setField(VID_RCC, RCC_SUCCESS);
                     break;
                  case ERR_ACCESS_DENIED:
                     response.setField(VID_RCC, RCC_ACCESS_DENIED);
                     break;
                  case ERR_IO_FAILURE:
                     response.setField(VID_RCC, RCC_IO_ERROR);
                     break;
                  case ERR_MALFORMED_COMMAND:
                     response.setField(VID_RCC, RCC_INTERNAL_ERROR);
                     break;
                  default:
                     response.setField(VID_RCC, RCC_COMM_FAILURE);
                     break;
               }
            }
            else
            {
               response.setField(VID_RCC, RCC_COMM_FAILURE);
            }
         }
         else
         {
            wchar_t *wcontent = WideStringFromUTF8String(content);
            writeAuditLogWithValues(AUDIT_SYSCFG, false, object->getId(), nullptr, wcontent, 'T', _T("Access denied on uploading agent configuration file to \"%s\""), object->getName());
            MemFree(wcontent);
            response.setField(VID_RCC, RCC_ACCESS_DENIED);
         }
         MemFree(content);
      }
      else
      {
         response.setField(VID_RCC, RCC_INCOMPATIBLE_OPERATION);
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   sendMessage(response);
}

/**
 * Action execution data
 */
class ActionExecutionData
{
public:
   ClientSession *m_session;
   NXCPMessage m_msg;
   bool m_streamStarted;

   ActionExecutionData(ClientSession *session, uint32_t requestId) : m_msg(CMD_COMMAND_OUTPUT, requestId)
   {
      m_session = session;
      m_streamStarted = false;
   }

   /**
    * Send end of output marker with command execution result
    */
   void sendEndOfOutputMarker(uint32_t agentErrorCode)
   {
      NXCPMessage msg(CMD_COMMAND_OUTPUT, m_msg.getId());
      msg.setEndOfSequence();
      msg.setField(VID_RCC, AgentErrorToRCC(agentErrorCode));
      m_session->sendMessage(msg);
   }
};

/**
 * Action execution callback. End of output marker is not sent here, but by caller after execution
 * completes, so that actual execution result can be reported to client.
 */
static void ActionExecuteCallback(ActionCallbackEvent e, const void *text, void *arg)
{
   ActionExecutionData *data = static_cast<ActionExecutionData*>(arg);
   switch(e)
   {
      case ACE_CONNECTED:
         data->m_streamStarted = true;
         data->m_msg.setCode(CMD_REQUEST_COMPLETED);
         data->m_msg.setField(VID_RCC, RCC_SUCCESS);
         break;
      case ACE_DISCONNECTED:
         return;
      case ACE_DATA:
         data->m_msg.deleteAllFields();
         data->m_msg.setCode(CMD_COMMAND_OUTPUT);
         data->m_msg.setFieldFromUtf8String(VID_MESSAGE, static_cast<const char*>(text));
         break;
   }
   data->m_session->sendMessage(data->m_msg);
}

/**
 * Execute action on agent
 */
void ClientSession::executeAction(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   // Get object id and check prerequisites
   shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID));
   if (object != nullptr)
   {
      if (object->getObjectClass() == OBJECT_NODE)
      {
         TCHAR action[MAX_PARAM_NAME];
         TCHAR originalActionString[MAX_PARAM_NAME];
         request.getFieldAsString(VID_ACTION_NAME, action, MAX_PARAM_NAME);
         _tcsncpy(originalActionString, action, MAX_PARAM_NAME);
         bool expandString = request.getFieldAsBoolean(VID_EXPAND_STRING);

         if (object->checkAccessRights(m_userId, OBJECT_ACCESS_CONTROL))
         {
            shared_ptr<AgentConnectionEx> pConn = static_cast<Node&>(*object).createAgentConnection();
            if (pConn != nullptr)
            {
               StringList list;
               StringMap inputFields;
               Alarm *alarm = nullptr;
               if (expandString)
               {
                  inputFields.addAllFromMessage(request, VID_INPUT_FIELD_BASE, VID_INPUT_FIELD_COUNT);
                  alarm = FindAlarmById(request.getFieldAsUInt32(VID_ALARM_ID));
                  if ((alarm != nullptr) && !alarm->checkContextAccess(*object, this))
                  {
                     response.setField(VID_RCC, RCC_ACCESS_DENIED);
                     sendMessage(response);
                     delete alarm;
                     return;
                  }
                  list = SplitCommandLine(object->expandText(action, alarm, nullptr, shared_ptr<DCObjectInfo>(), m_loginName, nullptr, nullptr, &inputFields, nullptr));
                  _tcslcpy(action, list.get(0), MAX_PARAM_NAME);
                  list.remove(0);
               }
               else
               {
                  int argc = request.getFieldAsInt16(VID_NUM_ARGS);
                  if (argc > 64)
                  {
                     debugPrintf(4, _T("executeAction: too many arguments (%d)"), argc);
                     argc = 64;
                  }

                  uint32_t fieldId = VID_ACTION_ARG_BASE;
                  for(int i = 0; i < argc; i++)
                     list.addPreallocated(request.getFieldAsString(fieldId++));
               }

               uint32_t rcc;
               bool withOutput = request.getFieldAsBoolean(VID_RECEIVE_OUTPUT);
               if (withOutput)
               {
                  ActionExecutionData data(this, request.getId());
                  rcc = pConn->executeCommand(action, list, true, ActionExecuteCallback, &data, true);
                  if (data.m_streamStarted)
                     data.sendEndOfOutputMarker(rcc);
               }
               else
               {
                  rcc = pConn->executeCommand(action, list);
               }
               debugPrintf(4, _T("executeAction: rcc=%d"), rcc);

               if (expandString && (request.getFieldAsInt32(VID_NUM_MASKED_FIELDS) > 0))
               {
                  StringList maskedFields(request, VID_MASKED_FIELD_LIST_BASE, VID_NUM_MASKED_FIELDS);
                  for (int i = 0; i < maskedFields.size(); i++)
                  {
                     inputFields.set(maskedFields.get(i), _T("******"));
                  }
                  list = SplitCommandLine(object->expandText(originalActionString, alarm, nullptr, shared_ptr<DCObjectInfo>(), m_loginName, nullptr, nullptr, &inputFields, nullptr));
                  list.remove(0);
               }

               StringBuffer argsSuffix;
               StringBuffer joinedArgs;
               joinedArgs.appendPreallocated(list.join(_T(", ")));
               if (joinedArgs.length() > 0)
               {
                  argsSuffix.append(_T(", with arguments: "));
                  argsSuffix.append(joinedArgs);
               }
               // inputFields was already overwritten with ****** for masked entries above (when expandString is set),
               // so we don't need to pass a separate masked-fields list to BuildAuditInputFieldsString here.
               String inputFieldsLog = BuildAuditInputFieldsString(inputFields, nullptr);

               switch(rcc)
               {
                  case ERR_SUCCESS:
                     response.setField(VID_RCC, RCC_SUCCESS);
                     writeAuditLog(AUDIT_OBJECTS, true, object->getId(), _T("Executed agent action %s%s%s"),
                           action, argsSuffix.cstr(), inputFieldsLog.cstr());
                     break;
                  case ERR_EXEC_TIMEOUT:   // Action was started, but terminated by agent before completion
                     response.setField(VID_RCC, RCC_EXEC_TIMEOUT);
                     writeAuditLog(AUDIT_OBJECTS, true, object->getId(), _T("Executed agent action %s%s%s (terminated after exceeding execution time limit)"),
                           action, argsSuffix.cstr(), inputFieldsLog.cstr());
                     break;
                  case ERR_ACCESS_DENIED:
                     response.setField(VID_RCC, RCC_ACCESS_DENIED);
                     break;
                  case ERR_IO_FAILURE:
                     response.setField(VID_RCC, RCC_IO_ERROR);
                     break;
                  case ERR_EXEC_FAILED:
                     response.setField(VID_RCC, RCC_EXEC_FAILED);
                     break;
                  default:
                     response.setField(VID_RCC, RCC_COMM_FAILURE);
                     break;
               }
               delete alarm;
            }
            else
            {
               response.setField(VID_RCC, RCC_COMM_FAILURE);
            }
         }
         else
         {
            response.setField(VID_RCC, RCC_ACCESS_DENIED);
            writeAuditLog(AUDIT_OBJECTS, false, object->getId(), _T("Access denied on executing agent action %s"), action);
         }
      }
      else
      {
         response.setField(VID_RCC, RCC_INCOMPATIBLE_OPERATION);
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   sendMessage(response);
}

/**
 * Send tool list to client
 */
void ClientSession::getObjectTools(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   response.setField(VID_RCC, GetObjectToolsIntoMessage(&response, m_userId, checkSystemAccessRights(SYSTEM_ACCESS_MANAGE_TOOLS), m_language));
   sendMessage(response);
}

/**
 * Send tool list to client
 */
void ClientSession::getObjectToolDetails(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   if (checkSystemAccessRights(SYSTEM_ACCESS_MANAGE_TOOLS))
   {
      response.setField(VID_RCC, GetObjectToolDetailsIntoMessage(request.getFieldAsUInt32(VID_TOOL_ID), &response));
   }
   else
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
      WriteAuditLog(AUDIT_SYSCFG, FALSE, m_userId, m_workstation, m_id, 0, _T("Access denied on reading object tool details"));
   }
   sendMessage(response);
}

/**
 * Update object tool
 */
void ClientSession::updateObjectTool(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   if (m_systemAccessRights & SYSTEM_ACCESS_MANAGE_TOOLS)
   {
      uint32_t rcc = UpdateObjectToolFromMessage(request);
      response.setField(VID_RCC, rcc);
      if (rcc == RCC_SUCCESS)
         writeAuditLog(AUDIT_SYSCFG, true, 0, _T("Object tool [%u] updated"), request.getFieldAsUInt32(VID_TOOL_ID));
   }
   else
   {
      writeAuditLog(AUDIT_SYSCFG, false, 0, _T("Access denied on updating object tool [%u]"), request.getFieldAsUInt32(VID_TOOL_ID));
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }
   sendMessage(response);
}

/**
 * Delete object tool
 */
void ClientSession::deleteObjectTool(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   uint32_t toolId = request.getFieldAsUInt32(VID_TOOL_ID);
   if (m_systemAccessRights & SYSTEM_ACCESS_MANAGE_TOOLS)
   {
      uint32_t rcc = DeleteObjectToolFromDB(toolId);
      response.setField(VID_RCC, rcc);
      if (rcc == RCC_SUCCESS)
         writeAuditLog(AUDIT_SYSCFG, true, 0, _T("Object tool [%u] deleted"), toolId);
   }
   else
   {
      writeAuditLog(AUDIT_SYSCFG, false, 0, _T("Access denied on deleting object tool [%u]"), toolId);
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }
   sendMessage(response);
}

/**
 * Change Object Tool status (enabled/disabled)
 */
void ClientSession::changeObjectToolStatus(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   if (m_systemAccessRights & SYSTEM_ACCESS_MANAGE_TOOLS)
   {
      uint32_t toolID = request.getFieldAsUInt32(VID_TOOL_ID);
      response.setField(VID_RCC, ChangeObjectToolStatus(toolID, request.getFieldAsBoolean(VID_STATE)));
   }
   else
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }
   sendMessage(response);
}

/**
 * Generate ID for new object tool
 */
void ClientSession::generateObjectToolId(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   if (checkSystemAccessRights(SYSTEM_ACCESS_MANAGE_TOOLS))
   {
      response.setField(VID_TOOL_ID, CreateUniqueId(IDG_OBJECT_TOOL));
   }
   else
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }
   sendMessage(response);
}

/**
 * Execute table tool (either SNMP or agent table)
 */
void ClientSession::execTableTool(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   // Check if tool exist and has correct type
   uint32_t toolId = request.getFieldAsUInt32(VID_TOOL_ID);
   if (IsTableTool(toolId))
   {
      if (checkSystemAccessRights(SYSTEM_ACCESS_MANAGE_TOOLS) || CheckObjectToolAccess(toolId, m_userId))
      {
         shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID), OBJECT_NODE);
         if (object != nullptr)
         {
            if (object->checkAccessRights(m_userId, OBJECT_ACCESS_READ))
            {
               StringMap inputFields(request, VID_FIELD_LIST_BASE, VID_NUM_FIELDS);
               StringList maskedFields;
               uint32_t rcc = GetObjectToolPasswordFields(toolId, &maskedFields);
               if (rcc == RCC_SUCCESS)
                  rcc = ExecuteTableTool(toolId, static_pointer_cast<Node>(object), request.getId(), this, &inputFields, &maskedFields);
               if (rcc == RCC_SUCCESS)
               {
                  String inputFieldsLog = BuildAuditInputFieldsString(inputFields, &maskedFields);
                  writeAuditLog(AUDIT_OBJECTS, true, object->getId(), L"Executed table tool [%u] on node %s%s", toolId, object->getName(), inputFieldsLog.cstr());
               }
               response.setField(VID_RCC, rcc);
            }
            else
            {
               writeAuditLog(AUDIT_OBJECTS, false, object->getId(), L"Access denied on executing table tool [%u]", toolId);
               response.setField(VID_RCC, RCC_ACCESS_DENIED);
            }
         }
         else
         {
            response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
         }
      }
      else
      {
         writeAuditLog(AUDIT_OBJECTS, false, request.getFieldAsUInt32(VID_OBJECT_ID), _T("Access denied on executing table tool [%u]"), toolId);
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_TOOL_ID);
   }

   sendMessage(response);
}

/**
 * Change current subscription
 */
void ClientSession::changeSubscription(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   TCHAR channel[64];
   request.getFieldAsString(VID_NAME, channel, 64);
   Trim(channel);
   if (channel[0] != 0)
   {
      bool subscribe = request.getFieldAsBoolean(VID_OPERATION);
      m_subscriptionLock.lock();
      if (subscribe)
      {
         int count = m_subscriptions.add(channel);
         debugPrintf(5, _T("Subscription added: %s (%d)"), channel, count);
      }
      else
      {
         int count = m_subscriptions.remove(channel);
         debugPrintf(5, _T("Subscription removed: %s (%d)"), channel, count);
      }
      m_subscriptionLock.unlock();
      if (subscribe && !wcscmp(channel, NXC_CHANNEL_OBJECTS))
         completeObjectSyncHandoff();
      response.setField(VID_RCC, RCC_SUCCESS);
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_ARGUMENT);
   }

   sendMessage(response);
}

/**
 * Send script list
 */
void ClientSession::sendScriptList(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   if (m_systemAccessRights & SYSTEM_ACCESS_MANAGE_SCRIPTS)
   {
      GetServerScriptLibrary()->fillMessage(&response);
      response.setField(VID_RCC, RCC_SUCCESS);;
   }
   else
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }
   sendMessage(response);
}

/**
 * Send script
 */
void ClientSession::sendScript(const NXCPMessage& request)
{
   NXCPMessage msg(CMD_REQUEST_COMPLETED, request.getId());

   if (m_systemAccessRights & SYSTEM_ACCESS_MANAGE_SCRIPTS)
   {
      uint32_t id = request.getFieldAsUInt32(VID_SCRIPT_ID);
      shared_ptr<NXSL_LibraryScript> script = GetServerScriptLibrary()->findScript(id);
      if (script != nullptr)
         script->fillMessage(&msg);
      else
         msg.setField(VID_RCC, RCC_INVALID_SCRIPT_ID);
   }
   else
   {
      msg.setField(VID_RCC, RCC_ACCESS_DENIED);
   }

   sendMessage(&msg);
}

/**
 * Update script in library
 */
void ClientSession::updateScript(const NXCPMessage& request)
{
   NXCPMessage msg(CMD_REQUEST_COMPLETED, request.getId());
   if (m_systemAccessRights & SYSTEM_ACCESS_MANAGE_SCRIPTS)
   {
      uint32_t scriptId = 0;
      msg.setField(VID_RCC, UpdateScript(request, &scriptId, this));
      msg.setField(VID_SCRIPT_ID, scriptId);
   }
   else
   {
      msg.setField(VID_RCC, RCC_ACCESS_DENIED);
      TCHAR scriptName[MAX_DB_STRING];
      request.getFieldAsString(VID_NAME, scriptName, MAX_DB_STRING);
      uint32_t scriptId = ResolveScriptName(scriptName);
      if (scriptId == 0)
         writeAuditLog(AUDIT_SYSCFG, false, 0, _T("Access denied on creating library script %s"), scriptName);
      else
         writeAuditLog(AUDIT_SYSCFG, false, 0, _T("Access denied on updating library script %s [%u]"), scriptName, scriptId);
   }
   sendMessage(&msg);
}

/**
 * Rename script
 */
void ClientSession::renameScript(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   if (m_systemAccessRights & SYSTEM_ACCESS_MANAGE_SCRIPTS)
   {
      uint32_t scriptId = request.getFieldAsUInt32(VID_SCRIPT_ID);
      TCHAR oldName[MAX_DB_STRING];
      if (GetScriptName(scriptId, oldName, MAX_DB_STRING))
      {
         TCHAR newName[MAX_DB_STRING];
         request.getFieldAsString(VID_NAME, newName, MAX_DB_STRING);
         uint32_t rcc = RenameScript(scriptId, newName);
         response.setField(VID_RCC, rcc);
         if (rcc == RCC_SUCCESS)
         {
            writeAuditLog(AUDIT_SYSCFG, true, 0, _T("Library script with ID %u renamed from %s to %s"), scriptId, oldName, newName);
         }
      }
      else
      {
         response.setField(VID_RCC, RCC_INVALID_SCRIPT_ID);
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
      TCHAR newName[MAX_DB_STRING];
      writeAuditLog(AUDIT_SYSCFG, false, 0, _T("Access denied on renaming library script with ID %u to %s"),
               request.getFieldAsUInt32(VID_SCRIPT_ID), request.getFieldAsString(VID_NAME, newName, MAX_DB_STRING));
   }
   sendMessage(response);
}

/**
 * Delete script from library
 */
void ClientSession::deleteScript(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   uint32_t scriptId = request.getFieldAsUInt32(VID_SCRIPT_ID);
   if (m_systemAccessRights & SYSTEM_ACCESS_MANAGE_SCRIPTS)
   {
      TCHAR scriptName[MAX_DB_STRING];
      if (GetScriptName(scriptId, scriptName, MAX_DB_STRING))
      {
         uint32_t rcc = DeleteScript(scriptId);
         response.setField(VID_RCC, rcc);
         if (rcc == RCC_SUCCESS)
         {
            writeAuditLog(AUDIT_SYSCFG, true, 0, _T("Library script [%u] deleted"), scriptId);
         }
      }
      else
      {
         response.setField(VID_RCC, RCC_INVALID_SCRIPT_ID);
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
      TCHAR scriptName[MAX_DB_STRING];
      if (!GetScriptName(scriptId, scriptName, MAX_DB_STRING))
         _tcscpy(scriptName, _T("<unknown>"));
      writeAuditLog(AUDIT_SYSCFG, false, 0, _T("Access denied on deleting library script %s [%u]"), scriptName, scriptId);
   }
   sendMessage(response);
}

/**
 * Handler for new syslog messages
 */
void ClientSession::onSyslogMessage(const SyslogMessage *sm)
{
   if (isAuthenticated() && isSubscribedTo(NXC_CHANNEL_SYSLOG) && (m_systemAccessRights & SYSTEM_ACCESS_VIEW_SYSLOG))
   {
      shared_ptr<Node> node = sm->getNode();
      // If can't find object - just send to all sessions, if object found send to those who have rights
      if ((node == nullptr) || node->checkAccessRights(m_userId, OBJECT_ACCESS_READ_ALARMS))
      {
         NXCPMessage msg(CMD_SYSLOG_RECORDS, 0);
         sm->fillNXCPMessage(&msg);
         postMessage(&msg);
      }
   }
}

/**
 * SNMP walker thread's startup parameters
 */
struct SNMP_WalkerThreadArgs
{
   ClientSession *session;
   uint32_t requestId;
   shared_ptr<Node> node;
   TCHAR *baseOID;
   SharedString snmpAgentName;

   SNMP_WalkerThreadArgs(ClientSession *_session, uint32_t _requestId, const shared_ptr<Node>& _node) : node(_node)
   {
      session = _session;
      requestId = _requestId;
      baseOID = nullptr;
   }

   ~SNMP_WalkerThreadArgs()
   {
      session->decRefCount();
      MemFree(baseOID);
   }
};

/**
 * Arguments for SnmpEnumerate callback
 */
struct SNMP_WalkerContext
{
   NXCPMessage *msg;
   uint32_t fieldId;
   uint32_t varbindCount;
   ClientSession *session;
};

/**
 * SNMP walker enumeration callback
 */
static uint32_t WalkerCallback(SNMP_Variable *var, SNMP_Transport *transport, SNMP_WalkerContext *context)
{
   NXCPMessage *msg = context->msg;
   TCHAR buffer[4096];
	bool convertToHex = false;

   msg->setField(context->fieldId++, var->getName().toString(buffer, 4096));
   var->getValueAsPrintableString(buffer, 4096, &convertToHex);
   msg->setField(context->fieldId++, var->getType());
   msg->setField(context->fieldId++, buffer);
   msg->setField(context->fieldId++, var->getValue(), var->getValueLength());
   context->varbindCount++;
   if (context->varbindCount == 50)
   {
      msg->setField(VID_NUM_VARIABLES, context->varbindCount);
      context->session->sendMessage(msg);
      context->varbindCount = 0;
      context->fieldId = VID_SNMP_WALKER_DATA_BASE;
      msg->deleteAllFields();
   }
   return SNMP_ERR_SUCCESS;
}

/**
 * SNMP walker thread
 */
static void SNMP_WalkerThread(SNMP_WalkerThreadArgs *args)
{
   NXCPMessage msg(CMD_SNMP_WALK_DATA, args->requestId);

   SNMP_WalkerContext context;
   context.msg = &msg;
   context.fieldId = VID_SNMP_WALKER_DATA_BASE;
   context.varbindCount = 0;
   context.session = args->session;
   if (args->snmpAgentName.isEmpty())
      args->node->callSnmpEnumerate(args->baseOID, WalkerCallback, &context);
   else
      args->node->callSnmpEnumerate(args->snmpAgentName, args->baseOID, WalkerCallback, &context);
   msg.setField(VID_NUM_VARIABLES, context.varbindCount);
   msg.setEndOfSequence();
   args->session->sendMessage(msg);
   delete args;
}

/**
 * Start SNMP walk
 */
void ClientSession::startSnmpWalk(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID));
   if (object != nullptr)
   {
      if (object->getObjectClass() == OBJECT_NODE)
      {
         if (object->checkAccessRights(m_userId, OBJECT_ACCESS_READ_SNMP))
         {
            SharedString snmpAgentName = request.getFieldAsSharedString(VID_SNMP_AGENT_NAME);
            AdditionalSnmpAgent *agent = !snmpAgentName.isEmpty() ? static_cast<Node&>(*object).getAdditionalSnmpAgent(snmpAgentName) : nullptr;
            wchar_t *baseOID = request.getFieldAsString(VID_SNMP_OID);
            if ((baseOID != nullptr) && (snmpAgentName.isEmpty() || (agent != nullptr)))
            {
               delete agent;
               response.setField(VID_RCC, RCC_SUCCESS);

               incRefCount();

               SNMP_WalkerThreadArgs *args = new SNMP_WalkerThreadArgs(this, request.getId(), static_pointer_cast<Node>(object));
               args->baseOID = baseOID;
               args->snmpAgentName = snmpAgentName;
               ThreadPoolExecute(g_clientThreadPool, SNMP_WalkerThread, args);
            }
            else
            {
               delete agent;
               MemFree(baseOID);
               response.setField(VID_RCC, RCC_INVALID_ARGUMENT);
            }
         }
         else
         {
            response.setField(VID_RCC, RCC_ACCESS_DENIED);
         }
      }
      else
      {
         response.setField(VID_RCC, RCC_INCOMPATIBLE_OPERATION);
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }
   sendMessage(response);
}

/**
 * Arguments for ad-hoc web service query thread
 */
struct WebServiceQueryArgs
{
   ClientSession *session;
   uint32_t requestId;
   shared_ptr<Node> proxyNode;
   HttpRequestMethod requestMethod;
   WebServiceAuthType authType;
   uint32_t requestTimeout;
   SharedString url;
   SharedString login;
   SharedString password;
   SharedString data;
   StringMap headers;
   bool verifyCert;
   bool verifyHost;
   bool followLocation;

   WebServiceQueryArgs(ClientSession *session, uint32_t requestId, const shared_ptr<Node>& proxyNode) : proxyNode(proxyNode)
   {
      this->session = session;
      this->requestId = requestId;
      requestMethod = HttpRequestMethod::_GET;
      authType = WebServiceAuthType::NONE;
      requestTimeout = 30000;
      verifyCert = false;
      verifyHost = false;
      followLocation = false;
   }
};

/**
 * Worker thread for ad-hoc web service query
 */
static void WebServiceQueryThread(WebServiceQueryArgs *args)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, args->requestId);

   shared_ptr<AgentConnectionEx> conn = args->proxyNode->acquireProxyConnection(WEB_SERVICE_PROXY);
   if (conn != nullptr)
   {
      // Use cache retention time 0 so test queries always hit the live service
      WebServiceCallResult result = conn->webServiceCustomRequest(args->requestMethod, args->url.cstr(), args->requestTimeout,
               args->login.cstr(), args->password.cstr(), args->authType, args->headers, args->verifyCert, args->verifyHost,
               args->followLocation, 0, args->data.cstr());
      if (result.success)
      {
         response.setField(VID_RCC, RCC_SUCCESS);
         response.setField(VID_WEBSVC_RESPONSE_CODE, result.httpResponseCode);
         response.setFieldFromUtf8String(VID_WEBSVC_RESPONSE, CHECK_NULL_EX_A(result.document));
      }
      else
      {
         response.setField(VID_RCC, RCC_COMM_FAILURE);
         response.setField(VID_WEBSVC_ERROR_TEXT, result.errorMessage);
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_COMM_FAILURE);
   }

   args->session->sendMessage(response);
   args->session->decRefCount();
   delete args;
}

/**
 * Execute ad-hoc web service query on a node's web service proxy
 */
void ClientSession::queryWebService(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID));
   if (object != nullptr)
   {
      if (object->isDataCollectionTarget())
      {
         if (object->checkAccessRights(m_userId, OBJECT_ACCESS_QUERY_WEBSVC))
         {
            uint32_t proxyId = static_cast<DataCollectionTarget&>(*object).getEffectiveWebServiceProxy();
            shared_ptr<Node> proxyNode = static_pointer_cast<Node>(FindObjectById(proxyId, OBJECT_NODE));
            if (proxyNode != nullptr)
            {
               auto& target = static_cast<DataCollectionTarget&>(*object);
               auto args = new WebServiceQueryArgs(this, request.getId(), proxyNode);
               args->requestMethod = HttpRequestMethodFromInt(request.getFieldAsInt16(VID_HTTP_REQUEST_METHOD));
               args->authType = WebServiceAuthTypeFromInt(request.getFieldAsInt16(VID_AUTH_TYPE));
               args->requestTimeout = request.getFieldAsUInt32(VID_TIMEOUT);
               args->url = target.expandText(request.getFieldAsSharedString(VID_URL), nullptr, nullptr, shared_ptr<DCObjectInfo>(), m_loginName, nullptr, nullptr, nullptr, nullptr);
               args->login = request.getFieldAsSharedString(VID_LOGIN_NAME);
               args->password = request.getFieldAsSharedString(VID_PASSWORD);
               args->data = request.getFieldAsSharedString(VID_REQUEST_DATA);

               StringMap rawHeaders;
               rawHeaders.addAllFromMessage(request, VID_HEADERS_BASE, VID_NUM_HEADERS);
               auto it = rawHeaders.begin();
               while(it.hasNext())
               {
                  auto h = it.next();
                  args->headers.set(h->key, target.expandText(h->value, nullptr, nullptr, shared_ptr<DCObjectInfo>(), m_loginName, nullptr, nullptr, nullptr, nullptr));
               }
               uint32_t flags = request.getFieldAsUInt32(VID_FLAGS);
               args->verifyCert = (flags & WSF_VERIFY_CERTIFICATE) != 0;
               args->verifyHost = (flags & WSF_VERIFY_HOST) != 0;
               args->followLocation = (flags & WSF_FOLLOW_LOCATION) != 0;

               incRefCount();
               ThreadPoolExecute(g_clientThreadPool, WebServiceQueryThread, args);
               return;  // response will be sent by worker thread
            }
            else
            {
               response.setField(VID_RCC, RCC_COMM_FAILURE);
            }
         }
         else
         {
            writeAuditLog(AUDIT_OBJECTS, false, object->getId(), _T("Access denied on web service query"));
            response.setField(VID_RCC, RCC_ACCESS_DENIED);
         }
      }
      else
      {
         response.setField(VID_RCC, RCC_INCOMPATIBLE_OPERATION);
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }
   sendMessage(response);
}

/**
 * Resolve single DCI name
 */
uint32_t ClientSession::resolveDCIName(uint32_t nodeId, uint32_t dciId, WCHAR *metric, WCHAR *displayName, WCHAR *tag)
{
   uint32_t rcc;
   shared_ptr<NetObj> object = FindObjectById(nodeId);
   if (object != nullptr)
   {
		if (object->isDataCollectionTarget() || (object->getObjectClass() == OBJECT_TEMPLATE))
		{
			if (object->checkAccessRights(m_userId, OBJECT_ACCESS_READ))
			{
				shared_ptr<DCObject> dci = static_cast<DataCollectionOwner&>(*object).getDCObjectById(dciId, m_userId);
				if (dci != nullptr)
				{
               wcslcpy(metric, dci->getName(), MAX_ITEM_NAME);
               wcslcpy(displayName, dci->getDescription(), MAX_DB_STRING);
               wcslcpy(tag, dci->getUserTag(), MAX_DCI_TAG_LENGTH);
					rcc = RCC_SUCCESS;
				}
				else
				{
               _sntprintf(metric, MAX_DB_STRING, _T("[%d]"), dciId);
               _sntprintf(displayName, MAX_DB_STRING, _T("[%d]"), dciId);
               tag[0] = 0;
					rcc = RCC_SUCCESS;
				}
			}
			else
			{
				rcc = RCC_ACCESS_DENIED;
			}
		}
		else
		{
	      rcc = RCC_INCOMPATIBLE_OPERATION;
		}
   }
   else
   {
      rcc = RCC_INVALID_OBJECT_ID;
   }
   return rcc;
}

/**
 * Resolve DCI identifiers to names
 */
void ClientSession::resolveDCINames(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   IntegerArray<uint32_t> nodeList, dciList;
   request.getFieldAsInt32Array(VID_NODE_LIST, &nodeList);
   request.getFieldAsInt32Array(VID_DCI_LIST, &dciList);

   uint32_t rcc = RCC_INVALID_ARGUMENT;
   int count = std::min(nodeList.size(), dciList.size());
   int i = 0;
   uint32_t fieldId = VID_DCI_LIST_BASE;
   for(; i < count; i++)
   {
      WCHAR metric[MAX_ITEM_NAME], displayName[MAX_DB_STRING], tag[MAX_DCI_TAG_LENGTH];
      rcc = resolveDCIName(nodeList.get(i), dciList.get(i), metric, displayName, tag);
      if (rcc != RCC_SUCCESS)
         break;
      response.setField(fieldId++, dciList.get(i));
      response.setField(fieldId++, metric);
      response.setField(fieldId++, displayName);
      response.setField(fieldId++, tag);
   }
   response.setField(VID_NUM_ITEMS, static_cast<uint32_t>(i));

   response.setField(VID_RCC, rcc);
   sendMessage(response);
}

/**
 * Get list of available agent configurations
 */
void ClientSession::getAgentConfigurationList(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   if (m_systemAccessRights & SYSTEM_ACCESS_MANAGE_AGENT_CFG)
   {
      DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
      DB_RESULT hResult = DBSelect(hdb, _T("SELECT config_id,config_name,sequence_number FROM agent_configs"));
      if (hResult != nullptr)
      {
         int count = DBGetNumRows(hResult);
         response.setField(VID_RCC, RCC_SUCCESS);
         response.setField(VID_NUM_RECORDS, count);
         uint32_t fieldId = VID_AGENT_CFG_LIST_BASE;
         for(int i = 0; i < count; i++, fieldId += 7)
         {
            response.setField(fieldId++, DBGetFieldULong(hResult, i, 0));
            TCHAR name[MAX_DB_STRING];
            response.setField(fieldId++, DBGetField(hResult, i, 1, name, MAX_DB_STRING));
            response.setField(fieldId++, DBGetFieldULong(hResult, i, 2));
         }
         DBFreeResult(hResult);
      }
      else
      {
         response.setField(VID_RCC, RCC_DB_FAILURE);
      }
      DBConnectionPoolReleaseConnection(hdb);
   }
   else
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }

   sendMessage(response);
}

/**
 *  Get server-stored agent's configuration file
 */
void ClientSession::getAgentConfiguration(const NXCPMessage& request)
{
   NXCPMessage msg(CMD_REQUEST_COMPLETED, request.getId());

   if (m_systemAccessRights & SYSTEM_ACCESS_MANAGE_AGENT_CFG)
   {
      DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
      uint32_t configId = request.getFieldAsUInt32(VID_CONFIG_ID);
      TCHAR query[256];
      _sntprintf(query, 256, _T("SELECT config_name,config_file,config_filter,sequence_number FROM agent_configs WHERE config_id=%u"), configId);
      DB_RESULT hResult = DBSelect(hdb, query);
      if (hResult != nullptr)
      {
         if (DBGetNumRows(hResult) > 0)
         {
            msg.setField(VID_RCC, RCC_SUCCESS);
            msg.setField(VID_CONFIG_ID, configId);

            TCHAR name[MAX_DB_STRING];
            msg.setField(VID_NAME, DBGetField(hResult, 0, 0, name, MAX_DB_STRING));

            TCHAR *text = DBGetField(hResult, 0, 1, nullptr, 0);
            msg.setField(VID_CONFIG_FILE, text);
            MemFree(text);

            text = DBGetField(hResult, 0, 2, nullptr, 0);
            msg.setField(VID_FILTER, text);
            MemFree(text);

            msg.setField(VID_SEQUENCE_NUMBER, DBGetFieldULong(hResult, 0, 3));
         }
         else
         {
            msg.setField(VID_RCC, RCC_INVALID_CONFIG_ID);
         }
         DBFreeResult(hResult);
      }
      else
      {
         msg.setField(VID_RCC, RCC_DB_FAILURE);
      }
      DBConnectionPoolReleaseConnection(hdb);
   }
   else
   {
      msg.setField(VID_RCC, RCC_ACCESS_DENIED);
   }

   sendMessage(&msg);
}

/**
 * Update server-stored agent's configuration
 */
void ClientSession::updateAgentConfiguration(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   if (m_systemAccessRights & SYSTEM_ACCESS_MANAGE_AGENT_CFG)
   {
      DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
      uint32_t configId = request.getFieldAsUInt32(VID_CONFIG_ID);

      uint32_t sequence;
      DB_STATEMENT hStmt;
      if ((configId != 0) && IsDatabaseRecordExist(hdb, _T("agent_configs"), _T("config_id"), configId))
      {
         sequence = request.getFieldAsUInt32(VID_SEQUENCE_NUMBER);
         hStmt = DBPrepare(hdb, _T("UPDATE agent_configs SET config_name=?,config_filter=?,config_file=?,sequence_number=? WHERE config_id=?"));
      }
      else
      {
         if (configId == 0)
         {
            // Request for new ID creation
            configId = CreateUniqueId(IDG_AGENT_CONFIG);
            response.setField(VID_CONFIG_ID, configId);

            // Request sequence number
            DB_RESULT hResult = DBSelect(hdb, _T("SELECT max(sequence_number) FROM agent_configs"));
            if (hResult != nullptr)
            {
               if (DBGetNumRows(hResult) > 0)
                  sequence = DBGetFieldULong(hResult, 0, 0) + 1;
               else
                  sequence = 1;
               DBFreeResult(hResult);
            }
            else
            {
               sequence = 1;
            }
            response.setField(VID_SEQUENCE_NUMBER, sequence);
         }
         else
         {
            sequence = request.getFieldAsUInt32(VID_SEQUENCE_NUMBER);
         }
         hStmt = DBPrepare(hdb, _T("INSERT INTO agent_configs (config_name,config_filter,config_file,sequence_number,config_id) VALUES (?,?,?,?,?)"));
      }
      if (hStmt != nullptr)
      {
         DBBind(hStmt, 1, DB_SQLTYPE_VARCHAR, request.getFieldAsString(VID_NAME), DB_BIND_DYNAMIC);
         DBBind(hStmt, 2, DB_SQLTYPE_TEXT, request.getFieldAsString(VID_FILTER), DB_BIND_DYNAMIC);
         DBBind(hStmt, 3, DB_SQLTYPE_TEXT, request.getFieldAsString(VID_CONFIG_FILE), DB_BIND_DYNAMIC);
         DBBind(hStmt, 4, DB_SQLTYPE_INTEGER, sequence);
         DBBind(hStmt, 5, DB_SQLTYPE_INTEGER, configId);
         if (DBExecute(hStmt))
         {
            response.setField(VID_RCC, RCC_SUCCESS);
         }
         else
         {
            response.setField(VID_RCC, RCC_DB_FAILURE);
         }
         DBFreeStatement(hStmt);
      }
      else
      {
         response.setField(VID_RCC, RCC_DB_FAILURE);
      }
      DBConnectionPoolReleaseConnection(hdb);
   }
   else
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }

   sendMessage(response);
}

/**
 * Delete agent's configuration
 */
void ClientSession::deleteAgentConfiguration(const NXCPMessage& request)
{
   NXCPMessage msg(CMD_REQUEST_COMPLETED, request.getId());

   if (m_systemAccessRights & SYSTEM_ACCESS_MANAGE_AGENT_CFG)
   {
      DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
      uint32_t configId = request.getFieldAsUInt32(VID_CONFIG_ID);
      if (IsDatabaseRecordExist(hdb, _T("agent_configs"), _T("config_id"), configId))
      {
         if (ExecuteQueryOnObject(hdb, configId, _T("DELETE FROM agent_configs WHERE config_id=?")))
         {
            msg.setField(VID_RCC, RCC_SUCCESS);
         }
         else
         {
            msg.setField(VID_RCC, RCC_DB_FAILURE);
         }
      }
      else
      {
         msg.setField(VID_RCC, RCC_INVALID_CONFIG_ID);
      }
      DBConnectionPoolReleaseConnection(hdb);
   }
   else
   {
      msg.setField(VID_RCC, RCC_ACCESS_DENIED);
   }

   sendMessage(&msg);
}

/**
 * Swap sequence numbers of two agent configs
 */
void ClientSession::swapAgentConfigurations(const NXCPMessage& request)
{
   NXCPMessage msg(CMD_REQUEST_COMPLETED, request.getId());

   if (m_systemAccessRights & SYSTEM_ACCESS_MANAGE_AGENT_CFG)
   {
      DB_HANDLE hdb = DBConnectionPoolAcquireConnection();

      TCHAR query[256];
      _sntprintf(query, 256, _T("SELECT config_id,sequence_number FROM agent_configs WHERE config_id=%d OR config_id=%d"),
                 request.getFieldAsUInt32(VID_CONFIG_ID), request.getFieldAsUInt32(VID_CONFIG_ID_2));
      DB_RESULT hResult = DBSelect(hdb, query);
      if (hResult != nullptr)
      {
         if (DBGetNumRows(hResult) >= 2)
         {
            if (DBBegin(hdb))
            {
               _sntprintf(query, 256, _T("UPDATE agent_configs SET sequence_number=%d WHERE config_id=%d"),
                          DBGetFieldULong(hResult, 1, 1), DBGetFieldULong(hResult, 0, 0));
               bool success = DBQuery(hdb, query);
               if (success)
               {
                  _sntprintf(query, 256, _T("UPDATE agent_configs SET sequence_number=%d WHERE config_id=%d"),
                             DBGetFieldULong(hResult, 0, 1), DBGetFieldULong(hResult, 1, 0));
                  success = DBQuery(hdb, query);
               }

               if (success)
               {
                  DBCommit(hdb);
                  msg.setField(VID_RCC, RCC_SUCCESS);
               }
               else
               {
                  DBRollback(hdb);
                  msg.setField(VID_RCC, RCC_DB_FAILURE);
               }
            }
            else
            {
               msg.setField(VID_RCC, RCC_DB_FAILURE);
            }
         }
         else
         {
            msg.setField(VID_RCC, RCC_INVALID_CONFIG_ID);
         }
         DBFreeResult(hResult);
      }
      else
      {
         msg.setField(VID_RCC, RCC_DB_FAILURE);
      }
      DBConnectionPoolReleaseConnection(hdb);
   }
   else
   {
      msg.setField(VID_RCC, RCC_ACCESS_DENIED);
   }

   sendMessage(&msg);
}

/**
 * Send config to agent on request
 */
void ClientSession::sendConfigForAgent(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   if (!ConfigReadBoolean(L"Agent.EnableConfigDownload", false))
   {
      debugPrintf(4, L"Agent configuration request from %s rejected: configuration download is disabled", m_clientAddr.toString().cstr());
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
      sendMessage(response);
      return;
   }

   TCHAR platform[MAX_DB_STRING];
   request.getFieldAsString(VID_PLATFORM_NAME, platform, MAX_DB_STRING);
   uint16_t versionMajor = request.getFieldAsUInt16(VID_VERSION_MAJOR);
   uint16_t versionMinor = request.getFieldAsUInt16(VID_VERSION_MINOR);
   uint16_t versionRelease = request.getFieldAsUInt16(VID_VERSION_RELEASE);
   debugPrintf(3, _T("Finding config for agent at %s: platform=\"%s\", version=\"%d.%d.%d\""),
            m_clientAddr.toString().cstr(), platform, (int)versionMajor, (int)versionMinor, (int)versionRelease);

   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
   DB_RESULT hResult = DBSelect(hdb, _T("SELECT config_id,config_file,config_filter FROM agent_configs ORDER BY sequence_number"));
   if (hResult != nullptr)
   {
      int nNumRows = DBGetNumRows(hResult);
      int i;
      for(i = 0; i < nNumRows; i++)
      {
         uint32_t configId = DBGetFieldULong(hResult, i, 0);

         // Compile script
         TCHAR *filterSource = DBGetField(hResult, i, 2, nullptr, 0);
         NXSL_CompilationDiagnostic diag;
         NXSL_VM *filter = NXSLCompileAndCreateVM(filterSource, new NXSL_ServerEnv(), &diag);
         MemFree(filterSource);

         if (filter != nullptr)
         {
            // Set arguments:
            // $1 - IP address
            // $2 - platform
            // $3 - major version number
            // $4 - minor version number
            // $5 - release number
            NXSL_Value *args[5];
            args[0] = filter->createValue(m_clientAddr.toString());
            args[1] = filter->createValue(platform);
            args[2] = filter->createValue(versionMajor);
            args[3] = filter->createValue(versionMinor);
            args[4] = filter->createValue(versionRelease);

            // Run script
            debugPrintf(3, _T("Running configuration matching script %d"), configId);
            if (filter->run(5, args))
            {
               NXSL_Value *pValue = filter->getResult();
               if (pValue->isTrue())
               {
                  debugPrintf(3, _T("Configuration script %d matched for agent %s, sending config"), configId, m_clientAddr.toString().cstr());
                  response.setField(VID_RCC, (WORD)0);
                  TCHAR *content = DBGetField(hResult, i, 1, nullptr, 0);
                  response.setField(VID_CONFIG_FILE, content);
                  response.setField(VID_CONFIG_ID, configId);
                  MemFree(content);
                  delete filter;
                  break;
               }
               else
               {
                  debugPrintf(3, _T("Configuration script %d not matched for agent %s"), configId, m_clientAddr.toString().cstr());
               }
            }
            else
            {
               ReportScriptError(SCRIPT_CONTEXT_AGENT_CFG, nullptr, 0, filter->getErrorText(), _T("AgentCfg::%d"), configId);
            }
            delete filter;
         }
         else
         {
            ReportScriptError(SCRIPT_CONTEXT_AGENT_CFG, nullptr, 0, diag.errorText, _T("AgentCfg::%d"), configId);
         }
      }
      DBFreeResult(hResult);

      if (i == nNumRows)
         response.setField(VID_RCC, (uint16_t)1);  // No matching configs found
   }
   else
   {
      response.setField(VID_RCC, (uint16_t)1);  // DB Failure
   }
   DBConnectionPoolReleaseConnection(hdb);

   sendMessage(response);
}

/**
 * Update object comments from client.
 * Receives comments source, expands it and sends expanded comments to all clients via setModified in setComments.
 */
void ClientSession::updateObjectComments(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID));
   if (object != nullptr)
   {
      if (object->checkAccessRights(m_userId, OBJECT_ACCESS_MODIFY) || object->checkAccessRights(m_userId, OBJECT_ACCESS_EDIT_COMMENTS))
      {
         TCHAR *commentsSource = request.getFieldAsString(VID_COMMENTS);
         object->setComments(commentsSource);
         MemFree(commentsSource);
      }
      else
      {
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   sendMessage(response);
}

/**
 * Update list of responsible users for object.
 */
void ClientSession::updateResponsibleUsers(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID));
   if (object != nullptr)
   {
      if (object->checkAccessRights(m_userId, OBJECT_ACCESS_MODIFY) || object->checkAccessRights(m_userId, OBJECT_ACCESS_EDIT_RESP_USERS))
      {
         object->setResponsibleUsersFromMessage(request, this);
         response.setField(VID_RCC, RCC_SUCCESS);
      }
      else
      {
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   sendMessage(response);
}

/**
 * Get effective list of responsible users for object (own entries followed by
 * entries inherited from ancestors, each with the ID of the contributing object)
 */
void ClientSession::getEffectiveResponsibleUsers(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID));
   if (object != nullptr)
   {
      if (object->checkAccessRights(m_userId, OBJECT_ACCESS_READ))
      {
         unique_ptr<StructArray<ResponsibleUser>> users = object->getAllResponsibleUsers();
         response.setField(VID_RESPONSIBLE_USERS_COUNT, users->size());
         uint32_t fieldId = VID_RESPONSIBLE_USERS_BASE;
         for(int i = 0; i < users->size(); i++)
         {
            const ResponsibleUser *r = users->get(i);
            response.setField(fieldId++, r->userId);
            response.setField(fieldId++, r->tag);
            response.setField(fieldId++, r->sourceObjectId);
            fieldId += 7;
         }
         response.setField(VID_RCC, RCC_SUCCESS);
      }
      else
      {
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   sendMessage(response);
}

/**
 * Data push element
 */
struct ClientDataPushElement
{
   shared_ptr<DataCollectionTarget> dcTarget;
   shared_ptr<DCObject> dci;
   wchar_t *value;

   ClientDataPushElement(const shared_ptr<DataCollectionTarget>& _dcTarget, const shared_ptr<DCObject> &_dci, TCHAR *_value) : dcTarget(_dcTarget), dci(_dci)
   {
      value = _value;
   }

   ~ClientDataPushElement()
   {
      MemFree(value);
   }
};

/**
 * Push DCI data
 */
void ClientSession::pushDCIData(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   int count = request.getFieldAsInt32(VID_NUM_ITEMS);
   if (count > 0)
   {
      ObjectArray<ClientDataPushElement> values(count, 16, Ownership::True);

      uint32_t fieldId = VID_PUSH_DCI_DATA_BASE;
      bool bOK = true;
      int i;
      for(i = 0; (i < count) && bOK; i++)
      {
         bOK = false;

         // Find object either by ID or name (id ID==0)
         shared_ptr<DataCollectionTarget> object;
         uint32_t objectId = request.getFieldAsUInt32(fieldId++);
         if (objectId != 0)
         {
            shared_ptr<NetObj> o = FindObjectById(objectId);
            if ((o != nullptr) && o->isDataCollectionTarget())
               object = static_pointer_cast<DataCollectionTarget>(o);
         }
         else
         {
            wchar_t name[256];
            request.getFieldAsString(fieldId++, name, 256);
				if (name[0] == L'@')
				{
               InetAddress ipAddr = InetAddress::resolveHostName(&name[1]);
					object = FindNodeByIP(0, ipAddr);
				}
				else
				{
					object = FindDataCollectionTargetByName(name);
				}
         }

         // Validate object
         if (object != nullptr)
         {
            if (object->checkAccessRights(m_userId, OBJECT_ACCESS_PUSH_DATA))
            {
               // Object OK, find DCI by ID or name (if ID==0)
               uint32_t dciId = request.getFieldAsUInt32(fieldId++);
               shared_ptr<DCObject> dci;
               if (dciId != 0)
               {
                  dci = object->getDCObjectById(dciId, m_userId);
               }
               else
               {
                  wchar_t name[256];
                  request.getFieldAsString(fieldId++, name, 256);
                  dci = object->getDCObjectByName(name, m_userId);
                  if (dci == nullptr)
                  {
                     debugPrintf(5, _T("data push: DCI not found for %s, trying to create one using instance discovery"), object->getName(), name);
                     dci = object->createPushDciInstance(name);
                  }
               }

               if ((dci != nullptr) && (dci->getType() == DCO_TYPE_ITEM))
               {
                  if (dci->getDataSource() == DS_PUSH_AGENT)
                  {
                     wchar_t *value = request.getFieldAsString(fieldId++);
                     if (value != nullptr)
                     {
                        values.add(new ClientDataPushElement(object, dci, value));
                        bOK = true;
                     }
                     else
                     {
                        response.setField(VID_RCC, RCC_INVALID_ARGUMENT);
                     }
                  }
                  else
                  {
                     response.setField(VID_RCC, RCC_NOT_PUSH_DCI);
                  }
               }
               else
               {
                  response.setField(VID_RCC, RCC_INVALID_DCI_ID);
               }
            }
            else
            {
               response.setField(VID_RCC, RCC_ACCESS_DENIED);
            }
         }
         else
         {
            response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
         }
      }

      // If all items was checked OK, push data
      if (bOK)
      {
         bool localTimestamp = false;
         Timestamp t = request.getFieldAsTimestamp(VID_TIMESTAMP_MS);
         if (t.isNull())
         {
            t = Timestamp::fromTime(request.getFieldAsTime(VID_TIMESTAMP));
            if (t.isNull())
            {
               t = Timestamp::now();
               localTimestamp = true;
            }
         }
         shared_ptr<Table> tableValue; // Empty pointer to pass to processNewDCValue()
         for(int i = 0; i < values.size(); i++)
         {
            ClientDataPushElement *e = values.get(i);
				if (wcslen(e->value) >= MAX_DCI_STRING_VALUE)
					e->value[MAX_DCI_STRING_VALUE - 1] = 0;
				if (localTimestamp && e->dci->getLastValueTimestamp() == t)
            {
               // Prevent multiple values with the same timestamp
				   ThreadSleepMs(1);
               t = Timestamp::now();
            }
				e->dcTarget->processNewDCValue(e->dci, t, e->value, tableValue, true);
            if (t > e->dci->getLastPollTime())
				   e->dci->setLastPollTime(t);
         }
         response.setField(VID_RCC, RCC_SUCCESS);
      }
      else
      {
         response.setField(VID_FAILED_DCI_INDEX, i - 1);
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_ARGUMENT);
   }

   sendMessage(response);
}

/**
 * Get address list
 */
void ClientSession::getAddrList(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   if (m_systemAccessRights & SYSTEM_ACCESS_SERVER_CONFIG)
   {
      ObjectArray<InetAddressListElement> *list = LoadServerAddressList(request.getFieldAsInt32(VID_ADDR_LIST_TYPE));
      if (list != nullptr)
      {
         response.setField(VID_NUM_RECORDS, list->size());

         uint32_t fieldId = VID_ADDR_LIST_BASE;
         for(int i = 0; i < list->size(); i++)
         {
            list->get(i)->fillMessage(&response, fieldId);
            fieldId += 10;
         }
         response.setField(VID_RCC, RCC_SUCCESS);
         delete list;
      }
      else
      {
         response.setField(VID_RCC, RCC_DB_FAILURE);
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }

   sendMessage(response);
}

/**
 * Set address list
 */
void ClientSession::setAddrList(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   int listType = request.getFieldAsInt32(VID_ADDR_LIST_TYPE);
   if (m_systemAccessRights & SYSTEM_ACCESS_SERVER_CONFIG)
   {
      if (UpdateAddressListFromMessage(request))
      {
         response.setField(VID_RCC, RCC_SUCCESS);
         WriteAuditLog(AUDIT_SYSCFG, true, m_userId, m_workstation, m_id, 0, _T("Address list %d modified"), listType);
         if (listType == ADDR_LIST_TOPOLOGY_EXCLUDED_SUBNETS)
            ReloadTopologyExcludedSubnets();
      }
      else
      {
         response.setField(VID_RCC, RCC_DB_FAILURE);
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
      WriteAuditLog(AUDIT_SYSCFG, false, m_userId, m_workstation, m_id, 0, _T("Access denied on modify address list %d"), listType);
   }

   sendMessage(response);
}

/**
 * Reset server component
 */
void ClientSession::resetComponent(const NXCPMessage& request)
{
   NXCPMessage msg;
   UINT32 dwCode;

   msg.setCode(CMD_REQUEST_COMPLETED);
   msg.setId(request.getId());

   if (m_systemAccessRights & SYSTEM_ACCESS_SERVER_CONFIG)
   {
      dwCode = request.getFieldAsUInt32(VID_COMPONENT_ID);
      switch(dwCode)
      {
         case SRV_COMPONENT_DISCOVERY_MGR:
            ResetDiscoveryPoller();
            msg.setField(VID_RCC, RCC_SUCCESS);
            break;
         default:
            msg.setField(VID_RCC, RCC_INVALID_ARGUMENT);
            break;
      }
   }
   else
   {
      msg.setField(VID_RCC, RCC_ACCESS_DENIED);
   }

   sendMessage(msg);
}

/**
 * Get list of events used by template's or node's DCIs
 */
void ClientSession::getRelatedEventList(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID));
   if (object != nullptr)
   {
      if (object->checkAccessRights(m_userId, OBJECT_ACCESS_READ))
      {
         if (object->isDataCollectionTarget() || (object->getObjectClass() == OBJECT_TEMPLATE))
         {
            HashSet<uint32_t> *eventList = static_cast<DataCollectionOwner&>(*object).getRelatedEventsList();
            response.setField(VID_NUM_EVENTS, (UINT32)eventList->size());
            response.setFieldFromInt32Array(VID_EVENT_LIST, eventList);
            delete eventList;
            response.setField(VID_RCC, RCC_SUCCESS);
         }
         else
         {
            response.setField(VID_RCC, RCC_INCOMPATIBLE_OPERATION);
         }
      }
      else
      {
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   sendMessage(response);
}

/**
 * Get list of scripts used by template's or node's DCIs
 */
void ClientSession::getDCIScriptList(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID));
   if (object != nullptr)
   {
      if (object->checkAccessRights(m_userId, OBJECT_ACCESS_READ | OBJECT_ACCESS_READ_DC_CONFIG))
      {
         if (object->isDataCollectionTarget() || (object->getObjectClass() == OBJECT_TEMPLATE))
         {
            unique_ptr<StringSet> scripts = static_cast<DataCollectionOwner&>(*object).getDCIScriptList();

            // Also include auto-bind filter dependencies for templates
            if (object->getObjectClass() == OBJECT_TEMPLATE)
            {
               static_cast<Template&>(*object).getAutoBindScriptDependencies(scripts.get());
            }

            response.setField(VID_NUM_SCRIPTS, static_cast<uint32_t>(scripts->size()));
            uint32_t fieldId = VID_SCRIPT_LIST_BASE;
            scripts->forEach(
               [&response, &fieldId] (const TCHAR *name) -> bool
               {
                  response.setField(fieldId++, ResolveScriptName(name));
                  response.setField(fieldId++, name);
                  return true;
               });
            response.setField(VID_RCC, RCC_SUCCESS);
         }
         else
         {
            response.setField(VID_RCC, RCC_INCOMPATIBLE_OPERATION);
         }
      }
      else
      {
         writeAuditLog(AUDIT_OBJECTS, false, object->getId(), L"Access denied on reading data collection configuration for object %s", object->getName());
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   sendMessage(response);
}

/**
 * Get list of scripts used by event processing policy rules
 */
void ClientSession::getEPPScriptList(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   if (checkSystemAccessRights(SYSTEM_ACCESS_EPP))
   {
      StringSet scripts;
      uint32_t count = request.getFieldAsUInt32(VID_NUM_RULES);
      if (count > 0)
      {
         auto guids = MemAllocArray<uuid>(count);
         uint32_t fieldId = VID_RULE_LIST_BASE;
         for (uint32_t i = 0; i < count; i++)
         {
            guids[i] = request.getFieldAsGUID(fieldId++);
         }
         GetEventProcessingPolicy()->getScriptDependencies(count, guids, &scripts);
         MemFree(guids);
      }
      response.setField(VID_NUM_SCRIPTS, static_cast<uint32_t>(scripts.size()));
      uint32_t fieldId = VID_SCRIPT_LIST_BASE;
      scripts.forEach(
         [&response, &fieldId](const TCHAR *name) -> bool
         {
            response.setField(fieldId++, ResolveScriptName(name));
            response.setField(fieldId++, name);
            return true;
         });
      response.setField(VID_RCC, RCC_SUCCESS);
   }
   else
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }

   sendMessage(response);
}

/**
 * Get list of scripts used by DCI summary table filters
 */
void ClientSession::getSummaryTableScriptList(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   if (checkSystemAccessRights(SYSTEM_ACCESS_MANAGE_SUMMARY_TBLS))
   {
      StringSet scripts;
      uint32_t count = request.getFieldAsUInt32(VID_NUM_ITEMS);
      uint32_t fieldId = VID_ITEM_LIST;
      for (uint32_t i = 0; i < count; i++)
      {
         uint32_t tableId = request.getFieldAsUInt32(fieldId++);
         GetSummaryTableScriptDependencies(tableId, &scripts);
      }
      response.setField(VID_NUM_SCRIPTS, static_cast<uint32_t>(scripts.size()));
      fieldId = VID_SCRIPT_LIST_BASE;
      scripts.forEach(
         [&response, &fieldId](const TCHAR *name) -> bool
         {
            response.setField(fieldId++, ResolveScriptName(name));
            response.setField(fieldId++, name);
            return true;
         });
      response.setField(VID_RCC, RCC_SUCCESS);
   }
   else
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }

   sendMessage(response);
}

/**
 * Get recursive script dependencies (use/import) for given script IDs
 */
void ClientSession::getScriptDependencies(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   if (!checkSystemAccessRights(SYSTEM_ACCESS_MANAGE_SCRIPTS))
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
      sendMessage(response);
      return;
   }

   StringSet dependencies;
   uint32_t count = request.getFieldAsUInt32(VID_NUM_SCRIPTS);
   uint32_t fieldId = VID_SCRIPT_LIST_BASE;
   for (uint32_t i = 0; i < count; i++)
   {
      uint32_t scriptId = static_cast<uint32_t>(request.getFieldAsUInt64(fieldId++));
      TCHAR name[256];
      if (GetScriptName(scriptId, name, 256))
      {
         AddScriptDependencies(&dependencies, name);
      }
   }
   response.setField(VID_NUM_SCRIPTS, static_cast<uint32_t>(dependencies.size()));
   fieldId = VID_SCRIPT_LIST_BASE;
   dependencies.forEach(
      [&response, &fieldId](const TCHAR *name) -> bool
      {
         response.setField(fieldId++, ResolveScriptName(name));
         response.setField(fieldId++, name);
         return true;
      });
   response.setField(VID_RCC, RCC_SUCCESS);

   sendMessage(response);
}

/**
 * Find configuration export section requested in given message that cannot be exported with given system access rights.
 * Sections require same rights as reading their elements with dedicated calls. Returns section name or nullptr if all
 * requested sections can be exported.
 */
static const wchar_t *FindDeniedExportSection(const NXCPMessage& request, uint64_t systemAccessRights)
{
   static const struct
   {
      uint32_t fieldId;
      uint64_t accessRights;
      const wchar_t *name;
   } sections[] =
   {
      { VID_SCRIPT_LIST, SYSTEM_ACCESS_MANAGE_SCRIPTS, L"scripts" },
      { VID_TOOL_LIST, SYSTEM_ACCESS_MANAGE_TOOLS, L"object tools" },
      { VID_SUMMARY_TABLE_LIST, SYSTEM_ACCESS_MANAGE_SUMMARY_TBLS, L"DCI summary tables" },
      { VID_WEB_SERVICE_DEF_LIST, SYSTEM_ACCESS_WEB_SERVICE_DEFINITIONS, L"web service definitions" },
      { VID_NETCONF_QUERY_LIST, SYSTEM_ACCESS_WEB_SERVICE_DEFINITIONS, L"NETCONF queries" }
   };

   for(size_t i = 0; i < sizeof(sections) / sizeof(sections[0]); i++)
   {
      if (systemAccessRights & sections[i].accessRights)
         continue;
      IntegerArray<uint32_t> idList;
      request.getFieldAsInt32Array(sections[i].fieldId, &idList);
      if (!idList.isEmpty())
         return sections[i].name;
   }
   return nullptr;
}

/**
 * Export server configuration (event, templates, etc.)
 */
void ClientSession::exportConfiguration(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   wchar_t exportFileName[MAX_PATH];
   bool success = false;

   if (checkSystemAccessRights(SYSTEM_ACCESS_CONFIGURE_TRAPS | SYSTEM_ACCESS_VIEW_EVENT_DB | SYSTEM_ACCESS_EPP | SYSTEM_ACCESS_SERVER_CONFIG))
   {
      const wchar_t *deniedSection = FindDeniedExportSection(request, m_systemAccessRights);
      if (deniedSection != nullptr)
      {
         writeAuditLog(AUDIT_SYSCFG, false, 0, L"Access denied on exporting %s", deniedSection);
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
         sendMessage(response);
         return;
      }

      IntegerArray<uint32_t> templateList;
      request.getFieldAsInt32Array(VID_OBJECT_LIST, &templateList);

      int i;
      for(i = 0; i < templateList.size(); i++)
      {
         shared_ptr<NetObj> object = FindObjectById(templateList.get(i));
         if (object != nullptr)
         {
            if (object->getObjectClass() == OBJECT_TEMPLATE)
            {
               if (!object->checkAccessRights(m_userId, OBJECT_ACCESS_READ | OBJECT_ACCESS_READ_DC_CONFIG))
               {
                  writeAuditLog(AUDIT_OBJECTS, false, object->getId(), L"Access denied on reading data collection configuration for object %s", object->getName());
                  response.setField(VID_RCC, RCC_ACCESS_DENIED);
                  break;
               }
            }
            else
            {
               response.setField(VID_RCC, RCC_INCOMPATIBLE_OPERATION);
               break;
            }
         }
         else
         {
            response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
            break;
         }
      }

      if (i == templateList.size())   // All objects passed test
      {
         GetNetXMSDirectory(nxDirData, exportFileName);
         wcslcat(exportFileName, FS_PATH_SEPARATOR L"export-", MAX_PATH);
         IntegerToString(GetCurrentTimeMs(), &exportFileName[wcslen(exportFileName)]);
         wcslcat(exportFileName, L".json", MAX_PATH);

         FILE *out = _wfopen(exportFileName, L"w");
         if (out != nullptr)
         {
            json_t *root = json_object();

            // Set format version to 6 (JSON format)
            json_object_set_new(root, "formatVersion", json_integer(6));
            json_object_set_new(root, "nxslVersionV5", json_boolean(true));

            // Server information
            json_t *server = json_object();
            json_object_set_new(server, "version", json_string(NETXMS_VERSION_STRING_A));
            json_object_set_new(server, "buildTag", json_string(NETXMS_BUILD_TAG_A));

            wchar_t osVersion[256];
            GetOSVersionString(osVersion, 256);
#ifdef UNICODE
            json_object_set_new(server, "operatingSystem", json_string_t(osVersion));
#else
            json_object_set_new(server, "operatingSystem", json_string(osVersion));
#endif
            json_object_set_new(root, "server", server);

            // Description
            wchar_t *description = request.getFieldAsString(VID_DESCRIPTION);
            json_object_set_new(root, "description", description ? json_string_t(description) : json_string(""));
            MemFree(description);

            // Export events
            json_t *events = json_array();
            IntegerArray<uint32_t> idList;
            request.getFieldAsInt32Array(VID_EVENT_LIST, &idList);
            for(int i = 0; i < idList.size(); i++)
            {
               CreateEventTemplateExportRecord(events, idList.get(i));
            }
            json_object_set_new(root, "events", events);

            // Export templates and non-default retention policies referenced by their data collection objects
            json_t *templates = json_array();
            StringList exportErrors;
            IntegerArray<uint32_t> retentionPolicyList;
            for(int i = 0; i < templateList.size(); i++)
            {
               shared_ptr<NetObj> object = FindObjectById(templateList.get(i));
               if ((object != nullptr) && (object->getObjectClass() == OBJECT_TEMPLATE))
               {
                  static_cast<Template*>(object.get())->createExportRecord(templates, &exportErrors);
                  SharedObjectArray<DCObject> dcObjects = static_cast<Template*>(object.get())->getDCObjectsByFilter(
                     [] (DCObject *dco) -> bool { return (dco->getRetentionType() == DC_RETENTION_POLICY) && (dco->getRetentionPolicyId() != DEFAULT_RETENTION_POLICY_ID); });
                  for(int j = 0; j < dcObjects.size(); j++)
                  {
                     if (!retentionPolicyList.contains(dcObjects.get(j)->getRetentionPolicyId()))
                        retentionPolicyList.add(dcObjects.get(j)->getRetentionPolicyId());
                  }
               }
            }
            json_object_set_new(root, "templates", templates);

            json_t *retentionPolicies = json_array();
            for(int i = 0; i < retentionPolicyList.size(); i++)
            {
               unique_ptr<RetentionPolicy> policy = FindRetentionPolicyById(retentionPolicyList.get(i));
               if (policy != nullptr)
                  json_array_append_new(retentionPolicies, policy->toJson());
            }
            json_object_set_new(root, "retentionPolicies", retentionPolicies);

            // Export traps
            json_t *traps = json_array();
            idList.clear();
            request.getFieldAsInt32Array(VID_TRAP_LIST, &idList);
            for(int i = 0; i < idList.size(); i++)
            {
               json_t *trap = CreateTrapMappingExportRecord(idList.get(i));
               if (trap != nullptr)
               {
                  json_array_append_new(traps, trap);
               }
            }
            json_object_set_new(root, "traps", traps);

            // Export rules using request UUIDs
            json_t *rules = json_array();
            EventProcessingPolicy *epp = GetEventProcessingPolicy();
            uint32_t count = request.getFieldAsUInt32(VID_NUM_RULES);
            if (count > 0)
            {
               uint32_t fieldId = VID_RULE_LIST_BASE;
               for(uint32_t i = 0; i < count; i++)
               {
                  uuid_t guid;
                  request.getFieldAsBinary(fieldId++, guid, UUID_LENGTH);

                  // Use new JSON export method
                  json_t *ruleObj = epp->exportRule(uuid(guid));
                  if (ruleObj != nullptr)
                  {
                     json_array_append_new(rules, ruleObj);
                  }
               }
            }
            json_object_set_new(root, "rules", rules);

            // Export rule ordering and referenced chain registry entries only if there are rules to export
            if (json_array_size(rules) > 0)
            {
               json_t *ruleOrdering = epp->exportRuleOrdering();
               if (ruleOrdering != nullptr)
               {
                  json_object_set_new(root, "ruleOrdering", ruleOrdering);
               }
               else
               {
                  json_object_set_new(root, "ruleOrdering", json_array());
               }
               json_object_set_new(root, "chains", epp->exportChains(rules));
            }

            // Export scripts
            json_t *scripts = json_array();
            idList.clear();
            request.getFieldAsInt32Array(VID_SCRIPT_LIST, &idList);
            for(int i = 0; i < idList.size(); i++)
            {
               json_t *script = CreateScriptExportRecord(idList.get(i));
               if (script != nullptr)
               {
                  json_array_append_new(scripts, script);
               }
            }
            json_object_set_new(root, "scripts", scripts);

            // Export object tools
            json_t *objectTools = json_array();
            idList.clear();
            request.getFieldAsInt32Array(VID_TOOL_LIST, &idList);
            for(int i = 0; i < idList.size(); i++)
            {
               json_t *tool = CreateObjectToolExportRecord(idList.get(i));
               if (tool != nullptr)
               {
                  json_array_append_new(objectTools, tool);
               }
            }
            json_object_set_new(root, "objectTools", objectTools);

            // Export DCI summary tables
            json_t *dciSummaryTables = json_array();
            idList.clear();
            request.getFieldAsInt32Array(VID_SUMMARY_TABLE_LIST, &idList);
            for(int i = 0; i < idList.size(); i++)
            {
               CreateSummaryTableExportRecord(idList.get(i), dciSummaryTables);
            }
            json_object_set_new(root, "dciSummaryTables", dciSummaryTables);

            // Export mapping tables
            json_t *mappingTables = json_array();
            idList.clear();
            request.getFieldAsInt32Array(VID_MAPPING_TABLE_LIST, &idList);
            for(int i = 0; i < idList.size(); i++)
            {
               CreateMappingTableExportRecord(mappingTables, idList.get(i));
            }
            json_object_set_new(root, "mappingTables", mappingTables);

            // Export actions
            json_t *actions = json_array();
            idList.clear();
            request.getFieldAsInt32Array(VID_ACTION_LIST, &idList);
            for(int i = 0; i < idList.size(); i++)
            {
               json_t *action = CreateActionExportRecord(idList.get(i));
               if (action != nullptr)
               {
                  json_array_append_new(actions, action);
               }
            }
            json_object_set_new(root, "actions", actions);

            // Export web service definitions
            json_t *webServiceDefinitions = json_array();
            idList.clear();
            request.getFieldAsInt32Array(VID_WEB_SERVICE_DEF_LIST, &idList);
            CreateWebServiceDefinitionExportRecord(webServiceDefinitions, idList.size(), idList.getBuffer());
            json_object_set_new(root, "webServiceDefinitions", webServiceDefinitions);

            // Export NETCONF query definitions
            json_t *netconfQueries = json_array();
            idList.clear();
            request.getFieldAsInt32Array(VID_NETCONF_QUERY_LIST, &idList);
            CreateNetconfQueryDefinitionExportRecords(netconfQueries, idList.size(), idList.getBuffer());
            json_object_set_new(root, "netconfQueries", netconfQueries);

            // Export asset management schema
            json_t *assetManagementSchema = json_array();
            StringList assetAttributeNames(request, VID_ASSET_ATTRIBUTE_NAMES);
            ExportAssetManagementSchema(assetManagementSchema, assetAttributeNames);
            json_object_set_new(root, "assetManagementSchema", assetManagementSchema);

            // Export log parser rules - separate sections like XML
            json_t *syslog = json_object();
            ExportSyslogParserRulesJSON(request, VID_SYSLOG_NUM_RECORDS, VID_SYSLOG_RULES_LIST_BASE, syslog);
            json_object_set_new(root, "syslog", syslog);

            json_t *winlog = json_object();
            ExportWinlogParserRulesJSON(request, VID_WIN_LOG_NUM_RECORDS, VID_WIN_EVENT_RULES_LIST_BASE, winlog);
            json_object_set_new(root, "winlog", winlog);

            json_t *opentelemetry = json_object();
            ExportOtelLogParserRulesJSON(request, VID_OTEL_LOG_NUM_RECORDS, VID_OTEL_LOG_RULES_LIST_BASE, opentelemetry);
            json_object_set_new(root, "opentelemetry", opentelemetry);

            // Write JSON to file unless some parts could not be exported and caller did not allow to skip them
            if (!exportErrors.isEmpty() && !(request.getFieldAsUInt32(VID_FLAGS) & CFG_EXPORT_SKIP_UNEXPORTABLE_FILES))
            {
               response.setField(VID_RCC, RCC_POLICY_FILES_NOT_EXPORTABLE);
               wchar_t *errorText = exportErrors.join(L"\n");
               response.setField(VID_ERROR_TEXT, errorText);
               MemFree(errorText);
            }
            else
            {
               char *jsonString = json_dumps(root, JSON_INDENT(2) | JSON_PRESERVE_ORDER);
               if (jsonString != nullptr)
               {
                  fputs(jsonString, out);
                  MemFree(jsonString);
                  response.setField(VID_RCC, RCC_SUCCESS);
                  success = true;
               }
               else
               {
                  response.setField(VID_RCC, RCC_INTERNAL_ERROR);
               }
            }
            json_decref(root);
            fclose(out);
            if (!success)
               _wremove(exportFileName);
         }
         else
         {
            debugPrintf(4, L"Cannot open configuration export file \"%s\" (%s)", exportFileName, _wcserror(errno));
            response.setField(VID_RCC, RCC_FILE_IO_ERROR);
         }
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }

   sendMessage(response);

   if (success)
   {
      sendFile(exportFileName, request.getId(), 0, true);
      _wremove(exportFileName);
   }
}

/**
 * Import server configuration (events, templates, etc.)
 */
void ClientSession::importConfiguration(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   if (checkSystemAccessRights(SYSTEM_ACCESS_IMPORT_CONFIGURATION))
   {
      char *content = request.getFieldAsUtf8String(VID_NXMP_CONTENT);
      if (content != nullptr)
      {
         uint32_t flags = request.getFieldAsUInt32(VID_FLAGS);

         finalizeConfigurationImport(content, flags, &response);

         MemFree(content);
      }
      else
      {
         response.setField(VID_RCC, RCC_INVALID_ARGUMENT);
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }

   sendMessage(response);
}

/**
 * Import server configuration (events, templates, etc.)
 */
void ClientSession::importConfigurationFromFile(const NXCPMessage& request)
{
   uint32_t requestId = request.getId();
   NXCPMessage response(CMD_REQUEST_COMPLETED, requestId);

   if (checkSystemAccessRights(SYSTEM_ACCESS_IMPORT_CONFIGURATION))
   {
      TCHAR fileName[MAX_PATH];
      _sntprintf(fileName, MAX_PATH, _T("%s") FS_PATH_SEPARATOR _T("import-%s"), g_netxmsdDataDir, uuid::generate().toString().cstr());
      debugPrintf(5, _T("importConfigurationFromFile: fileName=%s"), fileName);

      ServerDownloadFileInfo *dInfo = new ServerDownloadFileInfo(fileName,
         [this, requestId] (const TCHAR *fileName, uint32_t uploadData, bool success) -> void
         {
            if (!success)
               return;

            NXCPMessage response2(CMD_REQUEST_COMPLETED, requestId);

            // Read file content
            FILE *file = _tfopen(fileName, _T("r"));
            if (file != nullptr)
            {
               fseek(file, 0, SEEK_END);
               long size = ftell(file);
               fseek(file, 0, SEEK_SET);

               char *content = (char*)malloc(size + 1);
               if (content != nullptr)
               {
                  size_t bytesRead = fread(content, 1, size, file);
                  content[bytesRead] = 0;

                  finalizeConfigurationImport(content, uploadData, &response2);

                  MemFree(content);
               }
               else
               {
                  response2.setField(VID_RCC, RCC_OUT_OF_MEMORY);
               }
               fclose(file);
            }
            else
            {
               response2.setField(VID_RCC, RCC_IO_ERROR);
            }

            sendMessage(response2);

            _tremove(fileName);
         });
      if (dInfo->open())
      {
         dInfo->setUploadData(request.getFieldAsUInt32(VID_FLAGS));
         m_downloadFileMap.set(request.getId(), dInfo);
      }
      else
      {
         response.setField(VID_RCC, RCC_IO_ERROR);
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }

   sendMessage(response);
}

/**
 * Finalize configuration import after successful transfer - supports both JSON and XML formats
 */
void ClientSession::finalizeConfigurationImport(const char* content, uint32_t flags, NXCPMessage *response)
{
   // Use ImportConfigFromContent which auto-detects format (JSON vs XML)
   StringBuffer *log;
   uint32_t result = ImportConfigFromContent(content, flags, &log);

   if (result == RCC_SUCCESS)
      response->setField(VID_EXECUTION_RESULT, log->cstr());
   else
      response->setField(VID_ERROR_TEXT, log->cstr());
   response->setField(VID_RCC, result);
   delete log;
}

/**
 * Get graph
 */
void ClientSession::getGraph(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   uint32_t rcc = CheckGraphAccess(request.getFieldAsUInt32(VID_GRAPH_ID), m_userId, NXGRAPH_ACCESS_READ);
   if (rcc == RCC_SUCCESS)
   {
      FillGraphListMsg(&response, m_userId, false, request.getFieldAsUInt32(VID_GRAPH_ID));
   }
   response.setField(VID_RCC, rcc);
   sendMessage(response);
}

/**
 * Send list of available graphs to client
 */
void ClientSession::getGraphList(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   FillGraphListMsg(&response, m_userId, request.getFieldAsBoolean(VID_GRAPH_TEMPALTE), 0);
   sendMessage(response);
}

/**
 * Save graph
 */
void ClientSession::saveGraph(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   uint32_t graphId = request.getFieldAsUInt32(VID_GRAPH_ID);
   uint32_t rcc = SaveGraph(request, m_userId, &graphId);
   if (rcc == RCC_SUCCESS)
      writeAuditLog(AUDIT_SYSCFG, true, 0, _T("Predefined graph [%u] saved"), graphId);
   else if (rcc == RCC_ACCESS_DENIED)
      writeAuditLog(AUDIT_SYSCFG, false, 0, _T("Access denied on saving predefined graph [%u]"), graphId);
   sendMessage(response);
}

/**
 * Delete graph
 */
void ClientSession::deleteGraph(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   uint32_t graphId = request.getFieldAsUInt32(VID_GRAPH_ID);
   uint32_t rcc = DeleteGraph(graphId, m_userId);
   response.setField(VID_RCC, rcc);
   if (rcc == RCC_SUCCESS)
      writeAuditLog(AUDIT_SYSCFG, true, 0, _T("Predefined graph [%u] deleted"), graphId);
   else if (rcc == RCC_ACCESS_DENIED)
      writeAuditLog(AUDIT_SYSCFG, false, 0, _T("Access denied on predefined graph [%u] deletion"), graphId);
   sendMessage(response);
}

/**
 * Get list of DCIs to be shown in performance tab
 */
void ClientSession::getPerfTabDCIList(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

	shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID));
	if (object != nullptr)
	{
		if (object->checkAccessRights(m_userId, OBJECT_ACCESS_READ))
		{
			if (object->isDataCollectionTarget())
			{
				response.setField(VID_RCC, static_cast<DataCollectionTarget&>(*object).getPerfTabDCIList(&response, m_userId));
			}
			else
			{
				response.setField(VID_RCC, RCC_INCOMPATIBLE_OPERATION);
			}
		}
		else
		{
			response.setField(VID_RCC, RCC_ACCESS_DENIED);
		}
	}
	else
	{
		response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
	}

   sendMessage(&response);
}

/**
 * Query layer 2 topology from device
 */
void ClientSession::queryL2Topology(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

	shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID));
	if (object != nullptr)
	{
		if (object->checkAccessRights(m_userId, OBJECT_ACCESS_READ))
		{
			if (object->getObjectClass() == OBJECT_NODE)
			{
            bool useL1Topology = request.getFieldAsBoolean(VID_USE_L1_TOPOLOGY);
            int radius = request.getFieldAsInt32(VID_DISCOVERY_RADIUS);
            uint32_t rcc;
			   shared_ptr<NetworkMapObjectList> topology = static_cast<Node&>(*object).getAndUpdateL2Topology(&rcc, radius, useL1Topology);
				if (topology != nullptr)
				{
					response.setField(VID_RCC, RCC_SUCCESS);
					topology->createMessage(&response);
				}
				else
				{
					response.setField(VID_RCC, rcc);
				}
			}
			else
			{
				response.setField(VID_RCC, RCC_INCOMPATIBLE_OPERATION);
			}
		}
		else
		{
			response.setField(VID_RCC, RCC_ACCESS_DENIED);
		}
	}
	else
	{
		response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
	}

	sendMessage(response);
}

/**
 * Query IP topology from device
 */
void ClientSession::queryIPTopology(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID));
   if (object != nullptr)
   {
      if (object->checkAccessRights(m_userId, OBJECT_ACCESS_READ))
      {
         if (object->getObjectClass() == OBJECT_NODE)
         {
            int radius = request.getFieldAsInt32(VID_DISCOVERY_RADIUS);
            unique_ptr<NetworkMapObjectList> topology = BuildIPTopology(static_pointer_cast<Node>(object), nullptr, radius, true);
            response.setField(VID_RCC, RCC_SUCCESS);
            topology->createMessage(&response);
         }
         else
         {
            response.setField(VID_RCC, RCC_INCOMPATIBLE_OPERATION);
         }
      }
      else
      {
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   sendMessage(response);
}

/**
 * Query object internal connection topology
 */
void ClientSession::queryInternalCommunicationTopology(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID));
   if (object != nullptr)
   {
      if (object->checkAccessRights(m_userId, OBJECT_ACCESS_READ))
      {
         shared_ptr<NetworkMapObjectList> topology;
         if (object->isDataCollectionTarget())
         {
            topology = static_cast<DataCollectionTarget&>(*object).buildInternalCommunicationTopology();
         }

         if (topology != nullptr)
         {
            response.setField(VID_RCC, RCC_SUCCESS);
            topology->createMessage(&response);
         }
         else
         {
            response.setField(VID_RCC, RCC_INCOMPATIBLE_OPERATION);
         }
      }
      else
      {
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   sendMessage(response);
}

/**
 * Query OSPF topology from device
 */
void ClientSession::queryOSPFTopology(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID));
   if (object != nullptr)
   {
      if (object->checkAccessRights(m_userId, OBJECT_ACCESS_READ))
      {
         if (object->getObjectClass() == OBJECT_NODE)
         {
            unique_ptr<NetworkMapObjectList> topology = BuildOSPFTopology(static_pointer_cast<Node>(object), nullptr, -1);
            if (topology != nullptr)
            {
               response.setField(VID_RCC, RCC_SUCCESS);
               topology->createMessage(&response);
            }
            else
            {
               response.setField(VID_RCC, RCC_INTERNAL_ERROR);
            }
         }
         else
         {
            response.setField(VID_RCC, RCC_INCOMPATIBLE_OPERATION);
         }
      }
      else
      {
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   sendMessage(response);
}

/**
 * Get list of dependent nodes
 */
void ClientSession::getDependentNodes(const NXCPMessage& request)
{
   NXCPMessage msg(CMD_REQUEST_COMPLETED, request.getId());

   shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(VID_NODE_ID));
   if (object != nullptr)
   {
      if (object->checkAccessRights(m_userId, OBJECT_ACCESS_READ))
      {
         if (object->getObjectClass() == OBJECT_NODE)
         {
            unique_ptr<StructArray<DependentNode>> dependencies = GetNodeDependencies(object->getId());
            msg.setField(VID_NUM_ELEMENTS, dependencies->size());
            UINT32 fieldId = VID_ELEMENT_LIST_BASE;
            for(int i = 0; i < dependencies->size(); i++)
            {
               msg.setField(fieldId++, dependencies->get(i)->nodeId);
               msg.setField(fieldId++, dependencies->get(i)->dependencyType);
               fieldId += 8;
            }
            msg.setField(VID_RCC, RCC_SUCCESS);
         }
         else
         {
            msg.setField(VID_RCC, RCC_INCOMPATIBLE_OPERATION);
         }
      }
      else
      {
         msg.setField(VID_RCC, RCC_ACCESS_DENIED);
      }
   }
   else
   {
      msg.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   sendMessage(&msg);
}

/**
 * Send notification
 */
void ClientSession::sendNotification(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

	if ((m_systemAccessRights & SYSTEM_ACCESS_SEND_NOTIFICATION))
	{
	   TCHAR channelName[MAX_OBJECT_NAME];
	   request.getFieldAsString(VID_CHANNEL_NAME, channelName, MAX_OBJECT_NAME);
	   if (IsNotificationChannelExists(channelName))
	   {
	      TCHAR *phone = request.getFieldAsString(VID_RCPT_ADDR);
	      TCHAR *subject = request.getFieldAsString(VID_EMAIL_SUBJECT);
	      TCHAR *message = request.getFieldAsString(VID_MESSAGE);
	      SendNotification(channelName, phone, subject, message, 0, 0, uuid::NULL_UUID);
	      response.setField(VID_RCC, RCC_SUCCESS);
	      MemFree(phone);
	      MemFree(subject);
	      MemFree(message);
	   }
	   else
	   {
         response.setField(VID_RCC, RCC_NO_CHANNEL_NAME);
	   }
	}
	else
	{
		response.setField(VID_RCC, RCC_ACCESS_DENIED);
	}

	sendMessage(response);
}

/**
 * Send persistent storage entries to client
 */
void ClientSession::getPersistantStorage(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
	if (m_systemAccessRights & SYSTEM_ACCESS_PERSISTENT_STORAGE)
	{
		GetPersistentStorageList(&response);
	}
	else
	{
		response.setField(VID_RCC, RCC_ACCESS_DENIED);
	}
   sendMessage(response);
}

/**
 * Set persistent storage value
 */
void ClientSession::setPstorageValue(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   wchar_t key[256];
   request.getFieldAsString(VID_PSTORAGE_KEY, key, 256);
	if (m_systemAccessRights & SYSTEM_ACCESS_PERSISTENT_STORAGE)
	{
		wchar_t *value = request.getFieldAsString(VID_PSTORAGE_VALUE);
		SharedString oldValue = GetPersistentStorageValue(key);
		SetPersistentStorageValue(key, value);
		writeAuditLogWithValues(AUDIT_SYSCFG, true, 0, oldValue.isNull() ? nullptr : oldValue.cstr(), value, 'T', L"Persistent storage entry \"%s\" set", key);
		MemFree(value);
      response.setField(VID_RCC, RCC_SUCCESS);
	}
	else
	{
		response.setField(VID_RCC, RCC_ACCESS_DENIED);
		writeAuditLog(AUDIT_SYSCFG, false, 0, L"Access denied on setting persistent storage entry \"%s\"", key);
	}

	sendMessage(response);
}

/**
 * Delete persistent storage value
 */
void ClientSession::deletePstorageValue(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   wchar_t key[256];
   request.getFieldAsString(VID_PSTORAGE_KEY, key, 256);
	if (m_systemAccessRights & SYSTEM_ACCESS_PERSISTENT_STORAGE)
	{
		SharedString oldValue = GetPersistentStorageValue(key);
		bool success = DeletePersistentStorageValue(key);
		if (success)
		   writeAuditLogWithValues(AUDIT_SYSCFG, true, 0, oldValue.cstr(), nullptr, 'T', L"Persistent storage entry \"%s\" deleted", key);
		response.setField(VID_RCC, success ? RCC_SUCCESS : RCC_INVALID_PSTORAGE_KEY);
	}
	else
	{
	   response.setField(VID_RCC, RCC_ACCESS_DENIED);
	   writeAuditLog(AUDIT_SYSCFG, false, 0, L"Access denied on deleting persistent storage entry \"%s\"", key);
	}

   sendMessage(response);
}

/**
 * Time of last warning about rejected agent registration request
 */
static std::atomic<int64_t> s_agentRegistrationWarningTime(0);

/**
 * Register agent
 */
void ClientSession::registerAgent(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

	if (ConfigReadBoolean(_T("Agent.EnableRegistration"), false))
	{
	   int32_t zoneUIN = request.getFieldAsUInt32(VID_ZONE_UIN);
      shared_ptr<Node> node = FindNodeByIP(zoneUIN, m_clientAddr);
      if (node != nullptr)
      {
         // Node already exist, force configuration poll
         node->setRecheckCapsFlag();
         node->forceConfigurationPoll();
      }
      else
      {
         DiscoveredAddress *info = new DiscoveredAddress(m_clientAddr, zoneUIN, 0, DA_SRC_AGENT_REGISTRATION);
         info->ignoreFilter = true;		// Ignore discovery filters and add node anyway
         EnqueueDiscoveredAddress(info);
      }
      response.setField(VID_RCC, RCC_SUCCESS);
	}
	else
	{
      // Request is sent without authentication, so warning is written to log no more than once per hour
      int64_t now = time(nullptr);
      int64_t lastWarningTime = s_agentRegistrationWarningTime.load();
      if ((now - lastWarningTime >= 3600) && s_agentRegistrationWarningTime.compare_exchange_strong(lastWarningTime, now))
      {
         nxlog_write_tag(NXLOG_WARNING, DEBUG_TAG, L"Agent registration request from %s rejected: agent registration is disabled (server configuration variable Agent.EnableRegistration)",
            m_clientAddr.toString().cstr());
      }
      else
      {
         debugPrintf(4, L"Agent registration request from %s rejected: agent registration is disabled", m_clientAddr.toString().cstr());
      }
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
	}

   sendMessage(response);
}

/**
 * Get file from server
 */
void ClientSession::getServerFile(const NXCPMessage& request)
{
   NXCPMessage msg(CMD_REQUEST_COMPLETED, request.getId());

   TCHAR name[MAX_PATH];
   request.getFieldAsString(VID_FILE_NAME, name, MAX_PATH);
   TCHAR *extension = _tcsrchr(name, _T('.'));
   bool soundFile = (extension != nullptr) && m_soundFileTypes.contains(extension);

	if ((m_systemAccessRights & SYSTEM_ACCESS_READ_SERVER_FILES) || soundFile)
	{
	   TCHAR fname[MAX_PATH];
      _tcslcpy(fname, g_netxmsdDataDir, MAX_PATH);
      _tcslcat(fname, DDIR_FILES, MAX_PATH);
      _tcslcat(fname, FS_PATH_SEPARATOR, MAX_PATH);
      _tcslcat(fname, GetCleanFileName(name), MAX_PATH);
		debugPrintf(4, _T("getServerFile: Requested file: %s"), fname);
		if (_taccess(fname, 0) == 0)
		{
			debugPrintf(5, _T("getServerFile: Sending file %s"), fname);
			if (SendFileOverNXCP(m_socket, request.getId(), fname, getEncryptionContext().get(), 0, nullptr, nullptr, &m_mutexSocketWrite))
			{
				debugPrintf(5, _T("getServerFile: File %s was successfully sent"), fname);
		      msg.setField(VID_RCC, RCC_SUCCESS);
			}
			else
			{
				debugPrintf(5, _T("getServerFile: Unable to send file %s: SendFileOverNXCP() failed"), fname);
		      msg.setField(VID_RCC, RCC_IO_ERROR);
			}
		}
		else
		{
			debugPrintf(5, _T("getServerFile: Unable to send file %s: access() failed"), fname);
	      msg.setField(VID_RCC, RCC_IO_ERROR);
		}
	}
	else
	{
      msg.setField(VID_RCC, RCC_ACCESS_DENIED);
	}

   sendMessage(&msg);
}

/**
 * Send file referenced by file delivery policy back to client
 */
void ClientSession::getPolicyFile(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   uint32_t templateId = request.getFieldAsUInt32(VID_TEMPLATE_ID);
   uuid policyGuid = request.getFieldAsGUID(VID_GUID);
   uuid fileGuid = request.getFieldAsGUID(VID_POLICY_FILE_GUID);

   shared_ptr<NetObj> templateObject = FindObjectById(templateId, OBJECT_TEMPLATE);
   if (templateObject == nullptr)
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
      sendMessage(response);
      return;
   }

   if (!templateObject->checkAccessRights(m_userId, OBJECT_ACCESS_MANAGE_POLICIES))
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
      writeAuditLog(AUDIT_OBJECTS, false, templateId,
            L"Access denied on download of file %s from policy %s",
            fileGuid.toString().cstr(), policyGuid.toString().cstr());
      sendMessage(response);
      return;
   }

   wchar_t storedName[64];
   uint32_t rcc = static_cast<Template&>(*templateObject).resolvePolicyFile(policyGuid, fileGuid, storedName, sizeof(storedName) / sizeof(wchar_t));
   if (rcc != RCC_SUCCESS)
   {
      response.setField(VID_RCC, rcc);
      sendMessage(response);
      return;
   }

   wchar_t fname[MAX_PATH];
   wcslcpy(fname, g_netxmsdDataDir, MAX_PATH);
   wcslcat(fname, DDIR_FILES, MAX_PATH);
   wcslcat(fname, FS_PATH_SEPARATOR, MAX_PATH);
   wcslcat(fname, storedName, MAX_PATH);

   debugPrintf(4, L"getPolicyFile: requested file %s", fname);
   if (_waccess(fname, 0) != 0)
   {
      debugPrintf(5, L"getPolicyFile: file %s not found on disk", fname);
      response.setField(VID_RCC, RCC_IO_ERROR);
      sendMessage(response);
      return;
   }

   if (SendFileOverNXCP(m_socket, request.getId(), fname, getEncryptionContext().get(), 0, nullptr, nullptr, &m_mutexSocketWrite))
   {
      debugPrintf(5, L"getPolicyFile: file %s sent successfully", fname);
      response.setField(VID_RCC, RCC_SUCCESS);
   }
   else
   {
      debugPrintf(5, L"getPolicyFile: SendFileOverNXCP() failed for %s", fname);
      response.setField(VID_RCC, RCC_IO_ERROR);
   }
   sendMessage(response);
}

/**
 * Get file from agent
 */
void ClientSession::getAgentFile(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

	bool success = false;

	shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID));
	if (object != nullptr)
	{
		if (object->checkAccessRights(m_userId, OBJECT_ACCESS_DOWNLOAD))
		{
			if (object->getObjectClass() == OBJECT_NODE)
			{
			   TCHAR remoteFile[MAX_PATH];
				request.getFieldAsString(VID_FILE_NAME, remoteFile, MAX_PATH);
            bool monitor = request.getFieldAsBoolean(VID_FILE_FOLLOW);
            shared_ptr<FileDownloadTask> task;
            if (request.getFieldAsBoolean(VID_EXPAND_STRING))
            {
               StringMap inputFields;
               inputFields.addAllFromMessage(request, VID_INPUT_FIELD_BASE, VID_INPUT_FIELD_COUNT);
               Alarm *alarm = FindAlarmById(request.getFieldAsUInt32(VID_ALARM_ID));
               if ((alarm != nullptr) && !alarm->checkContextAccess(*object, this))
               {
                  response.setField(VID_RCC, RCC_ACCESS_DENIED);
               }
               else
               {
                  task = make_shared<FileDownloadTask>(static_pointer_cast<Node>(object), this, request.getId(),
                           object->expandText(remoteFile, alarm, nullptr, shared_ptr<DCObjectInfo>(), m_loginName, nullptr, nullptr, &inputFields, nullptr),
                           true, request.getFieldAsUInt32(VID_FILE_SIZE_LIMIT), monitor);
                  success = true;
               }
               delete alarm;
            }
            else
            {
               task = make_shared<FileDownloadTask>(static_pointer_cast<Node>(object), this, request.getId(),
                        remoteFile, false, request.getFieldAsUInt32(VID_FILE_SIZE_LIMIT), monitor);
               success = true;
            }

				if (success)
				{
		         writeAuditLog(AUDIT_OBJECTS, true, object->getId(), _T("Initiated download of file \"%s\" from node %s"), remoteFile, object->getName());
				   ThreadPoolExecute(g_clientThreadPool, task, &FileDownloadTask::run);
				}
			}
			else
			{
				response.setField(VID_RCC, RCC_INCOMPATIBLE_OPERATION);
			}
		}
		else
		{
		   writeAuditLog(AUDIT_OBJECTS, false, object->getId(), _T("Access denied on download file from node %s"), object->getName());
			response.setField(VID_RCC, RCC_ACCESS_DENIED);
		}
	}
	else
	{
		response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
	}

	if (!success) // In case of success download task will send response message with all required information
	   sendMessage(response);
}

/**
 * Get agent's own log file (tail limited by VID_FILE_SIZE_LIMIT, 0 for whole file)
 */
void ClientSession::getAgentLogFile(const NXCPMessage& request)
{
   uint32_t rcc;
   bool abortForwarded = false;  // agent aborted transfer and its abort was already passed to client
   shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID));
   if (object == nullptr)
   {
      rcc = RCC_INVALID_OBJECT_ID;
   }
   else if (object->getObjectClass() != OBJECT_NODE)
   {
      rcc = RCC_INCOMPATIBLE_OPERATION;
   }
   else if (!object->checkAccessRights(m_userId, OBJECT_ACCESS_DOWNLOAD))
   {
      writeAuditLog(AUDIT_OBJECTS, false, object->getId(), L"Access denied on download of agent log file from node %s", object->getName());
      rcc = RCC_ACCESS_DENIED;
   }
   else
   {
      writeAuditLog(AUDIT_OBJECTS, true, object->getId(), L"Initiated download of agent log file from node %s", object->getName());
      shared_ptr<AgentConnectionEx> agentConnection = static_cast<Node&>(*object).createAgentConnection();
      if (agentConnection != nullptr)
      {
         agentConnection->setDeleteFileOnDownloadFailure(false);

         NXCPMessage msg(CMD_GET_AGENT_LOG_FILE, 0, agentConnection->getProtocolVersion());
         msg.setField(VID_FILE_SIZE_LIMIT, request.getFieldAsUInt64(VID_FILE_SIZE_LIMIT));
         msg.setField(VID_COMPRESSION_METHOD, static_cast<int16_t>(isCompressionEnabled() ? NXCP_STREAM_COMPRESSION_DEFLATE : NXCP_STREAM_COMPRESSION_NONE));

         // Forwarding callback may still run on agent connection thread pool after this handler returns;
         // it touches this session only under forwardingState mutex and while closed flag is not set
         struct ForwardingState
         {
            Mutex mutex;
            bool closed = false;
            bool abortForwarded = false;
         };
         auto forwardingState = make_shared<ForwardingState>();
         uint32_t requestId = request.getId();
         NXCPMessage *agentResponse = agentConnection->customRequest(&msg, L"agent.log", false, nullptr,
            [this, requestId, forwardingState] (NXCPMessage *agentMsg)
            {
               LockGuard lockGuard(forwardingState->mutex);
               if (!forwardingState->closed)
               {
                  if (agentMsg->getCode() == CMD_ABORT_FILE_TRANSFER)
                     forwardingState->abortForwarded = true;
                  agentMsg->setId(requestId);
                  sendMessage(agentMsg);
               }
            });

         uint32_t agentRcc;
         if (agentResponse != nullptr)
         {
            agentRcc = agentResponse->getFieldAsUInt32(VID_RCC);
            delete agentResponse;
         }
         else
         {
            agentRcc = agentConnection->isConnected() ? ERR_REQUEST_TIMEOUT : ERR_CONNECTION_BROKEN;
         }
         // Drop file download state so that late data from agent is not forwarded
         if (agentRcc != ERR_SUCCESS)
            agentConnection->disconnect();
         forwardingState->mutex.lock();
         forwardingState->closed = true;
         abortForwarded = forwardingState->abortForwarded;
         forwardingState->mutex.unlock();
         debugPrintf(5, L"getAgentLogFile: download from node %s [%u] completed with agent RCC=%u (%s)", object->getName(), object->getId(), agentRcc, AgentErrorCodeToText(agentRcc));
         rcc = AgentErrorToRCC(agentRcc);
      }
      else
      {
         rcc = RCC_NO_CONNECTION_TO_AGENT;
      }
   }

   if ((rcc != RCC_SUCCESS) && !abortForwarded)
   {
      NXCPMessage abortCmd(CMD_ABORT_FILE_TRANSFER, request.getId());
      abortCmd.setField(VID_JOB_CANCELLED, false);
      sendMessage(abortCmd);
   }

   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   response.setField(VID_RCC, rcc);
   sendMessage(response);
}

/**
 * Cancel file monitoring
 */
void ClientSession::cancelFileMonitoring(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   bool success;
   if (request.isFieldExist(VID_MONITOR_ID))
   {
      uuid clientId = request.getFieldAsGUID(VID_MONITOR_ID);
      success = RemoveFileMonitorByClientId(clientId, m_id);
      TCHAR buffer[64];
      debugPrintf(5, _T("Requested cancellation for file monitor with client ID %s (result=%s)"), clientId.toString(buffer), success ? _T("success") : _T("failure"));
   }
   else
   {
      // For compatibility with older clients that do cancel using agent file ID
      TCHAR agentFileId[64];
      request.getFieldAsString(VID_FILE_NAME, agentFileId, 64);
      success = RemoveFileMonitorsByAgentId(agentFileId, m_id);
      debugPrintf(5, _T("Requested cancellation for file monitor with agent file ID %s (result=%s)"), agentFileId, success ? _T("success") : _T("failure"));
   }
   response.setField(VID_RCC, success ? RCC_SUCCESS : RCC_INVALID_ARGUMENT);
   sendMessage(response);
}

/**
 * Test DCI transformation script
 */
void ClientSession::testDCITransformation(const NXCPMessage& request)
{
   NXCPMessage msg(CMD_REQUEST_COMPLETED, request.getId());

   // Get node id and check object class and access rights
   shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID));
   if (object != nullptr)
   {
      if (object->isDataCollectionTarget())
      {
         if (object->checkAccessRights(m_userId, OBJECT_ACCESS_READ | OBJECT_ACCESS_READ_DC_CONFIG))
         {
				TCHAR *script = request.getFieldAsString(VID_SCRIPT);
				if (script != nullptr)
				{
				   shared_ptr<DCObjectInfo> dcObjectInfo;
				   if (request.isFieldExist(VID_DCI_ID))
				   {
				      uint32_t dciId = request.getFieldAsUInt32(VID_DCI_ID);
				      shared_ptr<DCObject> dcObject = static_cast<DataCollectionTarget&>(*object).getDCObjectById(dciId, m_userId);
				      dcObjectInfo = make_shared<DCObjectInfo>(request, dcObject.get());
				   }

				   TCHAR value[256], result[256];
					request.getFieldAsString(VID_VALUE, value, sizeof(value) / sizeof(TCHAR));
               bool success = DCItem::testTransformation(static_cast<DataCollectionTarget*>(object.get()), dcObjectInfo, script, value,
                     new NXSL_UserSecurityContext(this), result, sizeof(result) / sizeof(TCHAR));
					MemFree(script);
					msg.setField(VID_RCC, RCC_SUCCESS);
					msg.setField(VID_EXECUTION_STATUS, success);
					msg.setField(VID_EXECUTION_RESULT, result);
				}
				else
				{
	            msg.setField(VID_RCC, RCC_INVALID_ARGUMENT);
				}
         }
         else  // User doesn't have rights to read data collection configuration
         {
            writeAuditLog(AUDIT_OBJECTS, false, object->getId(), L"Access denied on reading data collection configuration for object %s", object->getName());
            msg.setField(VID_RCC, RCC_ACCESS_DENIED);
         }
      }
      else     // Object is not a node
      {
         msg.setField(VID_RCC, RCC_INCOMPATIBLE_OPERATION);
      }
   }
   else  // No object with given ID
   {
      msg.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   // Send response
   sendMessage(&msg);
}

/**
 * Compile script
 */
void ClientSession::compileScript(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   char *source = request.getFieldAsUtf8String(VID_SCRIPT);
   if (source != nullptr)
   {
      NXSL_CompilationDiagnostic diag;
      NXSL_ServerEnv env;
      NXSL_Program *script = NXSLCompile(source, &env, &diag);
      if (script != nullptr)
      {
         response.setField(VID_COMPILATION_STATUS, true);
         if (request.getFieldAsBoolean(VID_SERIALIZE))
         {
            ByteStream bs;
            script->serialize(bs);

            size_t size;
            const BYTE *code = bs.buffer(&size);
            response.setField(VID_SCRIPT_CODE, code, size);
         }
         delete script;
      }
      else
      {
         response.setField(VID_COMPILATION_STATUS, false);
         response.setField(VID_ERROR_TEXT, diag.errorText);
         response.setField(VID_ERROR_LINE, diag.errorLineNumber);
      }

      if (!diag.warnings.isEmpty())
      {
         response.setField(VID_NUM_WARNINGS, diag.warnings.size());
         uint32_t fieldId = VID_WARNING_LIST_BASE;
         for(NXSL_CompilationWarning *w : diag.warnings)
         {
            response.setField(fieldId++, w->lineNumber);
            response.setField(fieldId++, w->message);
            fieldId += 8;
         }
      }

      response.setField(VID_RCC, RCC_SUCCESS);
      MemFree(source);
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_ARGUMENT);
   }

   sendMessage(response);
}

/**
 * Execute script in object's context
 */
void ClientSession::executeScript(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   bool success = false;
   bool developmentMode = request.getFieldAsBoolean(VID_DEVELOPMENT_MODE);
   NXSL_VM *vm = nullptr;
   uint32_t executorId;

   // Get node id and check object class and access rights
   shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID));
   if (object != nullptr)
   {
      TCHAR *script = request.getFieldAsString(VID_SCRIPT);
      if (object->checkAccessRights(m_userId, OBJECT_ACCESS_EXECUTE_SCRIPT))
      {
         if (script != nullptr)
         {
            NXSL_CompilationDiagnostic diag;
            vm = NXSLCompileAndCreateVM(script, new NXSL_ClientSessionEnv(this, &response), &diag);
            if (vm != nullptr)
            {
               m_scriptExecutorsLock.lock();
               executorId = m_scriptExecutorId++;
               m_scriptExecutors.set(executorId, vm);
               m_scriptExecutorsLock.unlock();

               SetupServerScriptVM(vm, object, shared_ptr<DCObjectInfo>());
               vm->setSecurityContext(new NXSL_UserSecurityContext(this));
               response.setField(VID_RCC, RCC_SUCCESS);
               response.setField(VID_PROCESS_ID, executorId);
               sendMessage(response);
               success = true;
               writeAuditLogWithValues(AUDIT_OBJECTS, true, object->getId(), nullptr, script, 'T', _T("Executed ad-hoc script for object %s [%u]"), object->getName(), object->getId());

               if (developmentMode && !diag.warnings.isEmpty())
               {
                  response.setCode(CMD_EXECUTE_SCRIPT_UPDATE);

                  TCHAR message[1024];
                  for(NXSL_CompilationWarning *w : diag.warnings)
                  {
                     _sntprintf(message, 1024, _T("Compilation warning in line %d: %s\n"), w->lineNumber, w->message.cstr());
                     response.setField(VID_MESSAGE, message);
                     response.setField(VID_RCC, RCC_SUCCESS);
                     sendMessage(response);
                  }
               }
            }
            else
            {
               response.setField(VID_RCC, RCC_NXSL_COMPILATION_ERROR);
               response.setField(VID_ERROR_TEXT, diag.errorText);
            }
         }
         else
         {
            response.setField(VID_RCC, RCC_INVALID_ARGUMENT);
         }
      }
      else  // User doesn't have rights for ad-hoc script execution on object
      {
         writeAuditLogWithValues(AUDIT_OBJECTS, false, object->getId(), nullptr, script, 'T', _T("Access denied on ad-hoc script execution for object %s [%u]"), object->getName(), object->getId());
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
      }
      MemFree(script);
   }
   else  // No object with given ID
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   // start execution
   if (success)
   {
      response.setCode(CMD_EXECUTE_SCRIPT_UPDATE);

      int count = request.getFieldAsInt16(VID_NUM_FIELDS);
      ObjectRefArray<NXSL_Value> sargs(count, 1);
      if (request.isFieldExist(VID_PARAMETER))
      {
         TCHAR parameters[1024];
         request.getFieldAsString(VID_PARAMETER, parameters, 1024);
         TCHAR *p = parameters;
         ParseValueList(vm, &p, sargs, false);
      }
      else if (count > 0)
      {
         uint32_t fieldId = VID_FIELD_LIST_BASE;
         for(int i = 0; i < count; i++)
         {
            SharedString value = request.getFieldAsSharedString(fieldId++);
            sargs.add(vm->createValue(value));
         }
      }

      if (vm->run(sargs))
      {
         wchar_t buffer[1024];
         const wchar_t *value = vm->getResult()->getValueAsCString();
         _sntprintf(buffer, 1024, L"\n\n*** FINISHED ***\n\nResult: %s\n\n", CHECK_NULL(value));
         buffer[1023] = 0;
         response.setField(VID_MESSAGE, buffer);
         response.setField(VID_RCC, RCC_SUCCESS);
         response.setEndOfSequence();
         sendMessage(response);

         if (request.getFieldAsBoolean(VID_RESULT_AS_MAP))
         {
            response.setCode(CMD_SCRIPT_EXECUTION_RESULT);
            NXSL_Value *result = vm->getResult();
            StringMap map;
            if (result->isHashMap())
            {
               result->getValueAsHashMap()->toStringMap(&map);
            }
            else if (result->isArray())
            {
               NXSL_Array *a = result->getValueAsArray();
               for(int i = 0; i < a->size(); i++)
               {
                  NXSL_Value *e = a->getByPosition(i);
                  wchar_t key[16];
                  IntegerToString(i + 1, key);
                  if (e->isHashMap())
                  {
                     json_t *json = e->toJson();
                     char *jsonText = json_dumps(json, 0);
                     map.setPreallocated(MemCopyString(key), TStringFromUTF8String(jsonText));
                     MemFree(jsonText);
                     json_decref(json);
                  }
                  else
                  {
                     map.set(key, e->getValueAsCString());
                  }
               }
            }
            else
            {
               map.set(L"1", result->getValueAsCString());
            }
            map.fillMessage(&response, VID_ELEMENT_LIST_BASE, VID_NUM_ELEMENTS);
            sendMessage(response);
         }
      }
      else
      {
         response.setField(VID_ERROR_TEXT, vm->getErrorText());
         response.setField(VID_RCC, RCC_NXSL_EXECUTION_ERROR);
         response.setEndOfSequence();
         sendMessage(response);

         if (!developmentMode)
            ReportScriptError(SCRIPT_CONTEXT_CLIENT, object.get(), 0, vm->getErrorText(), L"ClientSession::executeScript");
      }

      m_scriptExecutorsLock.lock();
      m_scriptExecutors.remove(executorId);
      m_scriptExecutorsLock.unlock();
      delete vm;
   }
   else
   {
      sendMessage(response);
   }
}

/**
 * Execute library script in object's context
 */
void ClientSession::executeLibraryScript(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   bool success = false;
   NXSL_VM *vm = nullptr;
   StringList *args = nullptr;
   uint32_t executorId;
   bool withOutput = request.getFieldAsBoolean(VID_RECEIVE_OUTPUT);

   // Get node id and check object class and access rights
   shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID));
   wchar_t *script = request.getFieldAsString(VID_SCRIPT);
   MutableString maskedScript = script;
   MutableString inputFieldsAudit;
   if (object != nullptr)
   {
      if ((object->getObjectClass() == OBJECT_NODE) ||
          (object->getObjectClass() == OBJECT_CLUSTER) ||
          (object->getObjectClass() == OBJECT_MOBILEDEVICE) ||
          (object->getObjectClass() == OBJECT_CHASSIS) ||
          (object->getObjectClass() == OBJECT_COLLECTOR) ||
          (object->getObjectClass() == OBJECT_CONTAINER) ||
          (object->getObjectClass() == OBJECT_FACILITY) ||
          (object->getObjectClass() == OBJECT_POWERDOMAIN) ||
          (object->getObjectClass() == OBJECT_COOLINGZONE) || (object->getObjectClass() == OBJECT_ROOM) ||
          (object->getObjectClass() == OBJECT_ZONE) ||
          (object->getObjectClass() == OBJECT_SUBNET) ||
          (object->getObjectClass() == OBJECT_SENSOR) ||
          (object->getObjectClass() == OBJECT_INTERFACE) ||
          (object->getObjectClass() == OBJECT_ACCESSPOINT))
      {
         if (object->checkAccessRights(m_userId, OBJECT_ACCESS_CONTROL))
         {
            if (script != nullptr)
            {
               StringMap inputFields;
               int count = request.getFieldAsInt16(VID_NUM_FIELDS);
               if (count > 0)
               {
                  uint32_t fieldId = VID_FIELD_LIST_BASE;
                  for(int i = 0; i < count; i++)
                  {
                     wchar_t *name = request.getFieldAsString(fieldId++);
                     wchar_t *value = request.getFieldAsString(fieldId++);
                     inputFields.setPreallocated(name, value);
                  }
               }

               Alarm *alarm;
               if (object->isEventSource())
               {
                  alarm = FindAlarmById(request.getFieldAsUInt32(VID_ALARM_ID));
                  if ((alarm != nullptr) && !alarm->checkContextAccess(*object, this))
                  {
                     response.setField(VID_RCC, RCC_ACCESS_DENIED);
                     sendMessage(response);
                     delete alarm;
                     return;
                  }
               }
               else
               {
                  alarm = nullptr;
               }

               String expScript = object->expandText(script, alarm, nullptr, shared_ptr<DCObjectInfo>(), m_loginName, nullptr, nullptr, &inputFields, nullptr);
               if (request.getFieldAsInt32(VID_NUM_MASKED_FIELDS) > 0)
               {
                  StringList maskedFields(request, VID_MASKED_FIELD_LIST_BASE, VID_NUM_MASKED_FIELDS);
                  StringMap maskedInputFields(inputFields);
                  for (int i = 0; i < maskedFields.size(); i++)
                  {
                     maskedInputFields.set(maskedFields.get(i), _T("******"));
                  }
                  maskedScript = object->expandText(script, alarm, nullptr, shared_ptr<DCObjectInfo>(), m_loginName, nullptr, nullptr, &maskedInputFields, nullptr);
                  inputFieldsAudit = BuildAuditInputFieldsString(inputFields, &maskedFields);
               }
               else
               {
                  maskedScript = expScript;
                  inputFieldsAudit = BuildAuditInputFieldsString(inputFields, nullptr);
               }
               MemFree(script);
               script = MemCopyString(expScript);
               delete alarm;

               args = ParseCommandLine(script);
               if (args->size() > 0)
               {
                  NXSL_Environment *env = withOutput ? new NXSL_ClientSessionEnv(this, &response) : new NXSL_ServerEnv();
                  vm = GetServerScriptLibrary()->createVM(args->get(0), env);
                  if (vm != nullptr)
                  {
                     m_scriptExecutorsLock.lock();
                     executorId = m_scriptExecutorId++;
                     m_scriptExecutors.set(executorId, vm);
                     m_scriptExecutorsLock.unlock();

                     SetupServerScriptVM(vm, object, shared_ptr<DCObjectInfo>());
                     vm->setSecurityContext(new NXSL_UserSecurityContext(this));
                     vm->setGlobalVariable("$INPUT", vm->createValue(new NXSL_HashMap(vm, &inputFields)));
                     response.setField(VID_RCC, RCC_SUCCESS);
                     response.setField(VID_PROCESS_ID, executorId);
                     sendMessage(response);
                     success = true;
                  }
                  else
                  {
                     response.setField(VID_RCC, RCC_INVALID_SCRIPT_NAME);
                  }
               }
               else
               {
                  response.setField(VID_RCC, RCC_INVALID_ARGUMENT);
               }
            }
            else
            {
               response.setField(VID_RCC, RCC_INVALID_ARGUMENT);
            }
         }
         else  // User doesn't have CONTROL rights on object
         {
			   writeAuditLog(AUDIT_OBJECTS, false, object->getId(), _T("Access denied on executing library script \"%s\" on object %s [%u]"),
                  CHECK_NULL(script), object->getName(), object->getId());
            response.setField(VID_RCC, RCC_ACCESS_DENIED);
         }
      }
      else     // Object is not a node
      {
         response.setField(VID_RCC, RCC_INCOMPATIBLE_OPERATION);
      }
   }
   else  // No object with given ID
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   // start execution
   if (success)
   {
      writeAuditLog(AUDIT_OBJECTS, true, object->getId(), _T("Executed library script \"%s\" for object %s [%u]%s"),
            maskedScript.cstr(), object->getName(), object->getId(), inputFieldsAudit.cstr());

      ObjectRefArray<NXSL_Value> sargs(args->size() - 1, 1);
      for(int i = 1; i < args->size(); i++)
         sargs.add(vm->createValue(args->get(i)));
      response.setCode(CMD_EXECUTE_SCRIPT_UPDATE);

      if (vm->run(sargs))
      {
         if (withOutput)
         {
            wchar_t buffer[1024];
            const wchar_t *value = vm->getResult()->getValueAsCString();
            nx_swprintf(buffer, 1024, L"\n\n*** FINISHED ***\n\nResult: %s\n\n", CHECK_NULL(value));
            response.setField(VID_MESSAGE, buffer);
         }
         response.setField(VID_RCC, RCC_SUCCESS);
         response.setEndOfSequence();
         sendMessage(response);
      }
      else
      {
         response.setField(VID_ERROR_TEXT, vm->getErrorText());
         response.setField(VID_RCC, RCC_NXSL_EXECUTION_ERROR);
         response.setEndOfSequence();
         sendMessage(response);

         if (!request.getFieldAsBoolean(VID_DEVELOPMENT_MODE))
            ReportScriptError(SCRIPT_CONTEXT_CLIENT, object.get(), 0, vm->getErrorText(), script);
      }

      m_scriptExecutorsLock.lock();
      m_scriptExecutors.remove(executorId);
      m_scriptExecutorsLock.unlock();
      delete vm;
   }
   else
   {
      sendMessage(response);
   }

   MemFree(script);
   delete args;
}

/**
 * Execute dashboard script
 */
void ClientSession::executeDashboardScript(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   bool success = false;
   NXSL_VM *vm = nullptr;
   uint32_t executorId;

   shared_ptr<NetObj> contextObject = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID));
   shared_ptr<NetObj> dashboard = FindObjectById(request.getFieldAsUInt32(VID_DASHBOARD_ID), { OBJECT_DASHBOARD, OBJECT_DASHBOARDTEMPLATE });
   int elementIndex = request.getFieldAsInt32(VID_ELEMENT_INDEX);
   if (dashboard != nullptr && contextObject != nullptr)
   {
      if ((contextObject->checkAccessRights(m_userId, OBJECT_ACCESS_READ) ||
               (contextObject->checkAccessRights(m_userId, OBJECT_ACCESS_DELEGATED_READ) &&
               static_cast<Dashboard&>(*dashboard).isElementContextObject(elementIndex, contextObject->getId()))) &&
               dashboard->checkAccessRights(m_userId, OBJECT_ACCESS_READ))
      {
         String script = static_cast<Dashboard&>(*dashboard).getElementScript(elementIndex);
         if (!script.isEmpty())
         {
            NXSL_CompilationDiagnostic diag;
            vm = NXSLCompileAndCreateVM(script, new NXSL_ClientSessionEnv(this, &response), &diag);
            if (vm != nullptr)
            {
               m_scriptExecutorsLock.lock();
               executorId = m_scriptExecutorId++;
               m_scriptExecutors.set(executorId, vm);
               m_scriptExecutorsLock.unlock();

               SetupServerScriptVM(vm, contextObject, shared_ptr<DCObjectInfo>());
               vm->setSecurityContext(new NXSL_UserSecurityContext(this));
               response.setField(VID_RCC, RCC_SUCCESS);
               success = true;
               writeAuditLogWithValues(AUDIT_OBJECTS, true, contextObject->getId(), nullptr, script, 'T', _T("Executed %s [%u] dashboard element %d script for object %s [%u]"), dashboard->getName(), dashboard->getId(), elementIndex, contextObject->getName(), contextObject->getId());
            }
            else
            {
               response.setField(VID_RCC, RCC_NXSL_COMPILATION_ERROR);
               response.setField(VID_ERROR_TEXT, diag.errorText);
            }
         }
         else
         {
            response.setField(VID_RCC, RCC_INVALID_ARGUMENT);
         }
      }
      else  // User doesn't have READ rights on object
      {
         if (contextObject->checkAccessRights(m_userId, OBJECT_ACCESS_READ))
            writeAuditLog(AUDIT_OBJECTS, false, contextObject->getId(), _T("Access denied on dashboard script execution for context object %s [%u]"), contextObject->getName(), contextObject->getId());
         if (dashboard->checkAccessRights(m_userId, OBJECT_ACCESS_READ))
            writeAuditLog(AUDIT_OBJECTS, false, dashboard->getId(), _T("Access denied on dashboard script execution for dashboard %s [%u]"), dashboard->getName(), dashboard->getId());
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
      }
   }
   else  // No object with given ID
   {
     response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }
   sendMessage(response);

   // start execution
   if (success)
   {
      response.setCode(CMD_SCRIPT_EXECUTION_RESULT);
      if (vm->run())
      {
         NXSL_Value *result = vm->getResult();
         StringMap map;
         if (result->isHashMap())
         {
            result->getValueAsHashMap()->toStringMap(&map);
         }
         else if (result->isArray())
         {
            NXSL_Array *a = result->getValueAsArray();
            for(int i = 0; i < a->size(); i++)
            {
               NXSL_Value *e = a->getByPosition(i);
               wchar_t key[16];
               IntegerToString(i + 1, key);
               if (e->isHashMap())
               {
                  json_t *json = e->toJson();
                  char *jsonText = json_dumps(json, 0);
                  map.setPreallocated(MemCopyString(key), TStringFromUTF8String(jsonText));
                  MemFree(jsonText);
                  json_decref(json);
               }
               else
               {
                  map.set(key, e->getValueAsCString());
               }
            }
         }
         else
         {
            map.set(L"1", result->getValueAsCString());
         }
         map.fillMessage(&response, VID_ELEMENT_LIST_BASE, VID_NUM_ELEMENTS);
      }
      else
      {
         response.setField(VID_ERROR_TEXT, vm->getErrorText());
         response.setField(VID_RCC, RCC_NXSL_EXECUTION_ERROR);
      }
      sendMessage(response);

     m_scriptExecutorsLock.lock();
     m_scriptExecutors.remove(executorId);
     m_scriptExecutorsLock.unlock();
     delete vm;
   }
}

/**
 * Stop running script
 */
void ClientSession::stopScript(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   m_scriptExecutorsLock.lock();
   NXSL_VM *vm = m_scriptExecutors.get(request.getFieldAsUInt32(VID_PROCESS_ID));
   if (vm != nullptr)
   {
      vm->stop();
      response.setField(VID_RCC, RCC_SUCCESS);
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_SCRIPT_ID);
   }
   m_scriptExecutorsLock.unlock();
   sendMessage(response);
}

/**
 * Check if user of this session can see given background task. Task is visible to its owner, to users with
 * read access to related object, and to users with server configuration access right.
 */
bool GenericClientSession::checkBackgroundTaskAccess(const BackgroundTask& task) const
{
   if ((m_userId == 0) || (task.getOwnerId() == m_userId) || (m_systemAccessRights & SYSTEM_ACCESS_SERVER_CONFIG))
      return true;
   if (task.getRelatedObjectId() == 0)
      return false;
   shared_ptr<NetObj> object = FindObjectById(task.getRelatedObjectId());
   return (object != nullptr) && object->checkAccessRights(m_userId, OBJECT_ACCESS_READ);
}

/**
 * Get state of background task
 */
void ClientSession::getBackgroundTaskState(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   shared_ptr<BackgroundTask> task = GetBackgroundTask(request.getFieldAsUInt64(VID_TASK_ID));
   if ((task != nullptr) && checkBackgroundTaskAccess(*task))
   {
      response.setField(VID_RCC, RCC_SUCCESS);
      response.setField(VID_STATE, static_cast<int16_t>(task->getState()));
      response.setField(VID_PROGRESS, static_cast<int16_t>(task->getProgress()));
      response.setField(VID_DESCRIPTION, task->getDescription());
      response.setField(VID_FAILURE_REASON, task->getFailureReson());
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_JOB_ID);
   }
   sendMessage(response);
}

/**
 * Open server log
 */
void ClientSession::openServerLog(const NXCPMessage& request)
{
	NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

	TCHAR name[256];
	request.getFieldAsString(VID_LOG_NAME, name, 256);

	uint32_t rcc;
	int32_t handle = OpenLog(name, this, &rcc);
	if (handle != -1)
	{
		response.setField(VID_RCC, RCC_SUCCESS);
		response.setField(VID_LOG_HANDLE, handle);

		shared_ptr<LogHandle> log = AcquireLogHandleObject(this, handle);
		log->getColumnInfo(&response);
		log->release();
	}
	else
	{
		response.setField(VID_RCC, rcc);
	}

	sendMessage(response);
}

/**
 * Close server log
 */
void ClientSession::closeServerLog(const NXCPMessage& request)
{
	NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

	int handle = request.getFieldAsInt32(VID_LOG_HANDLE);
	response.setField(VID_RCC, CloseLog(this, handle));

	sendMessage(response);
}

/**
 * Query server log
 */
void ClientSession::queryServerLog(const NXCPMessage& request)
{
	NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

	int32_t handle = request.getFieldAsInt32(VID_LOG_HANDLE);
	shared_ptr<LogHandle> log = AcquireLogHandleObject(this, handle);
	if (log != nullptr)
	{
		auto filter = new LogFilter(request, log.get());
		if (filter->isValid())
		{
		   int64_t rowCount = 0;
		   response.setField(VID_RCC, log->query(filter, &rowCount, getUserId()) ? RCC_SUCCESS : RCC_DB_FAILURE);
		   response.setField(VID_NUM_ROWS, rowCount);
		}
		else
		{
		   delete filter;
		   response.setField(VID_RCC, RCC_INVALID_ARGUMENT);
		}
		log->release();
	}
	else
	{
		response.setField(VID_RCC, RCC_INVALID_LOG_HANDLE);
	}

	sendMessage(response);
}

/**
 * Get log data from query result
 */
void ClientSession::getServerLogQueryData(const NXCPMessage& request)
{
	NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
	Table *data = nullptr;

	int32_t handle = (int)request.getFieldAsUInt32(VID_LOG_HANDLE);
	shared_ptr<LogHandle> log = AcquireLogHandleObject(this, handle);
	if (log != nullptr)
	{
	   int64_t startRow = request.getFieldAsUInt64(VID_START_ROW);
	   int64_t numRows = request.getFieldAsUInt64(VID_NUM_ROWS);
		bool refresh = request.getFieldAsUInt16(VID_FORCE_RELOAD) ? true : false;
		data = log->getData(startRow, numRows, refresh, m_userId); // pass user id from session
		log->release();
		if (data != nullptr)
		{
			response.setField(VID_RCC, RCC_SUCCESS);
		}
		else
		{
			response.setField(VID_RCC, RCC_DB_FAILURE);
		}
	}
	else
	{
		response.setField(VID_RCC, RCC_INVALID_LOG_HANDLE);
	}

	sendMessage(response);

	if (data != nullptr)
	{
		response.setCode(CMD_LOG_DATA);
		int offset = 0;
		do
		{
			response.deleteAllFields();
			offset = data->fillMessage(&response, offset, 200);
			sendMessage(response);
		} while(offset < data->getNumRows());
		delete data;
	}
}

/**
 * Get details for server log record
 */
void ClientSession::getServerLogRecordDetails(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   int32_t handle = request.getFieldAsInt32(VID_LOG_HANDLE);
   shared_ptr<LogHandle> log = AcquireLogHandleObject(this, handle);
   if (log != nullptr)
   {
      log->getRecordDetails(request.getFieldAsInt64(VID_RECORD_ID), m_userId, &response);
      log->release();
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_LOG_HANDLE);
   }

   sendMessage(response);
}

/**
 * Get SQL query for server log
 */
void ClientSession::getServerLogQuerySql(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   int32_t handle = request.getFieldAsInt32(VID_LOG_HANDLE);
   shared_ptr<LogHandle> log = AcquireLogHandleObject(this, handle);
   if (log != nullptr)
   {
      LogFilter filter(request, log.get());
      StringBuffer sql = log->buildQuerySql(&filter, -1, 0);
      response.setField(VID_RCC, RCC_SUCCESS);
      response.setField(VID_QUERY_SQL, sql);
      log->release();
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_LOG_HANDLE);
   }

   sendMessage(response);
}

/**
 * Find connection point for the node
 */
void ClientSession::findNodeConnection(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

	uint32_t objectId = request.getFieldAsUInt32(VID_OBJECT_ID);
	shared_ptr<NetObj> object = FindObjectById(objectId);
	if ((object != nullptr) && !object->isDeleted())
	{
		if (object->checkAccessRights(m_userId, OBJECT_ACCESS_READ))
		{
			debugPrintf(5, _T("findNodeConnection: objectId=%d class=%d name=\"%s\""), objectId, object->getObjectClass(), object->getName());
			shared_ptr<NetObj> cp;
			uint32_t localNodeId, localIfId;
			BYTE localMacAddr[MAC_ADDR_LENGTH];
			int type = 0;
			if (object->getObjectClass() == OBJECT_NODE)
			{
				localNodeId = objectId;
				cp = static_cast<Node&>(*object).findConnectionPoint(&localIfId, localMacAddr, &type);
				response.setField(VID_RCC, RCC_SUCCESS);
			}
			else if (object->getObjectClass() == OBJECT_INTERFACE)
			{
				localNodeId = static_cast<Interface&>(*object).getParentNodeId();
				localIfId = objectId;
				memcpy(localMacAddr, static_cast<Interface&>(*object).getMacAddress().value(), MAC_ADDR_LENGTH);
				cp = FindInterfaceConnectionPoint(MacAddress(localMacAddr, MAC_ADDR_LENGTH), &type);
				response.setField(VID_RCC, RCC_SUCCESS);
			}
         else if (object->getObjectClass() == OBJECT_ACCESSPOINT)
			{
				localNodeId = 0;
				localIfId = 0;
				memcpy(localMacAddr, static_cast<AccessPoint&>(*object).getMacAddress().value(), MAC_ADDR_LENGTH);
				cp = FindInterfaceConnectionPoint(MacAddress(localMacAddr, MAC_ADDR_LENGTH), &type);
				response.setField(VID_RCC, RCC_SUCCESS);
			}
			else
			{
				response.setField(VID_RCC, RCC_INCOMPATIBLE_OPERATION);
			}

			if (cp != nullptr)
         {
            debugPrintf(5, _T("findNodeConnection: cp=%s [%u] type=%d"), cp->getName(), cp->getId(), type);
            shared_ptr<Node> node;
            if (cp->getObjectClass() == OBJECT_INTERFACE)
               node = static_cast<Interface&>(*cp).getParentNode();
            if (node != nullptr)
            {
               response.setField(VID_OBJECT_ID, node->getId());
				   response.setField(VID_INTERFACE_ID, cp->getId());
               response.setField(VID_IF_INDEX, (cp->getObjectClass() == OBJECT_INTERFACE) ? static_cast<Interface&>(*cp).getIfIndex() : (UINT32)0);
				   response.setField(VID_LOCAL_NODE_ID, localNodeId);
				   response.setField(VID_LOCAL_INTERFACE_ID, localIfId);
				   response.setField(VID_MAC_ADDR, localMacAddr, MAC_ADDR_LENGTH);
				   response.setField(VID_CONNECTION_TYPE, static_cast<uint16_t>(type));
               if (cp->getObjectClass() == OBJECT_INTERFACE)
                  debugPrintf(5, _T("findNodeConnection: nodeId=%u ifId=%u ifName=%s ifIndex=%u"), node->getId(), cp->getId(), cp->getName(), static_cast<Interface&>(*cp).getIfIndex());
               else
                  debugPrintf(5, _T("findNodeConnection: nodeId=%u apId=%u apName=%s"), node->getId(), cp->getId(), cp->getName());
            }
            else
            {
               debugPrintf(5, _T("findNodeConnection: cp=(null)"));
      			response.setField(VID_RCC, RCC_INTERNAL_ERROR);
            }
			}
		}
		else
		{
			response.setField(VID_RCC, RCC_ACCESS_DENIED);
		}
	}
	else
	{
		response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
	}

	sendMessage(&response);
}

/**
 * Find nodes and/or connection ports for given MAC address pattern
 */
void ClientSession::findMacAddress(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   if (!checkSystemAccessRights(SYSTEM_ACCESS_SEARCH_NETWORK))
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
      sendMessage(response);
      return;
   }

   BYTE macPattern[MAC_ADDR_LENGTH];
   size_t macPatternSize = request.getFieldAsBinary(VID_MAC_ADDR, macPattern, MAC_ADDR_LENGTH);
   int searchLimit = request.getFieldAsInt32(VID_MAX_RECORDS);

   ObjectArray<MacAddressInfo> icpl(0, 16, Ownership::True);
   FindMacAddresses(macPattern, macPatternSize, &icpl, searchLimit);

   response.setField(VID_RCC, RCC_SUCCESS);

   if (icpl.isEmpty())
   {
      response.setField(VID_NUM_ELEMENTS, 0);
   }
   else
   {
      response.setField(VID_NUM_ELEMENTS, icpl.size());
      uint32_t base = VID_ELEMENT_LIST_BASE;
      for (int i = 0; i < icpl.size(); i++)
      {
         icpl.get(i)->fillMessage(&response, base);
         base += 10;
      }
   }

   sendMessage(response);
}

/**
 * Find connection port for given IP address
 */
void ClientSession::findIpAddress(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   if (!checkSystemAccessRights(SYSTEM_ACCESS_SEARCH_NETWORK))
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
      sendMessage(response);
      return;
   }

   TCHAR ipAddrText[64];
	response.setField(VID_RCC, RCC_SUCCESS);

	MacAddress macAddr;
	bool found = false;
	int32_t zoneUIN = request.getFieldAsUInt32(VID_ZONE_UIN);
	InetAddress ipAddr = request.getFieldAsInetAddress(VID_IP_ADDRESS);
	shared_ptr<Interface> iface = FindInterfaceByIP(zoneUIN, ipAddr);
	if ((iface != nullptr) && iface->getMacAddress().isValid())
	{
		macAddr = iface->getMacAddress();
		found = true;
		debugPrintf(5, _T("findIpAddress(%s): endpoint iface=%s"), ipAddr.toString(ipAddrText), iface->getName());
	}
	else
	{
		// no interface object with this IP or MAC address not known, try to find it in ARP caches
		debugPrintf(5, _T("findIpAddress(%s): interface not found, looking in ARP cache"), ipAddr.toString(ipAddrText));
		shared_ptr<Subnet> subnet = FindSubnetForNode(zoneUIN, ipAddr);
		if (subnet != nullptr)
		{
			debugPrintf(5, _T("findIpAddress(%s): found subnet %s"), ipAddrText, subnet->getName());
			macAddr = subnet->findMacAddress(ipAddr);
			found = macAddr.isValid();
		}
		else
		{
			debugPrintf(5, _T("findIpAddress(%s): subnet not found"), ipAddrText);
		}
	}

	// Find switch port
	if (found)
	{
		int type;
		shared_ptr<NetObj> cp = FindInterfaceConnectionPoint(macAddr, &type);
		if (cp != nullptr)
		{
			uint32_t localNodeId, localIfId;
			shared_ptr<Interface> localIf = (iface != nullptr) ? iface : FindInterfaceByMAC(macAddr);
			if (localIf != nullptr)
			{
				localIfId = localIf->getId();
				localNodeId = localIf->getParentNodeId();
			}
			else
			{
				localIfId = 0;
				localNodeId = 0;
			}

         shared_ptr<Node> node;
         if (cp->getObjectClass() == OBJECT_INTERFACE)
            node = static_cast<Interface&>(*cp).getParentNode();
         if (node != nullptr)
         {
		      response.setField(VID_OBJECT_ID, node->getId());
			   response.setField(VID_INTERFACE_ID, cp->getId());
            response.setField(VID_IF_INDEX, (cp->getObjectClass() == OBJECT_INTERFACE) ? static_cast<Interface&>(*cp).getIfIndex() : (UINT32)0);
			   response.setField(VID_LOCAL_NODE_ID, localNodeId);
			   response.setField(VID_LOCAL_INTERFACE_ID, localIfId);
			   response.setField(VID_MAC_ADDR, macAddr);
			   response.setField(VID_IP_ADDRESS, ipAddr);
			   response.setField(VID_CONNECTION_TYPE, (UINT16)type);
            if (cp->getObjectClass() == OBJECT_INTERFACE)
            {
               debugPrintf(5, _T("findIpAddress(%s): nodeId=%u ifId=%u ifName=%s ifIndex=%u"), ipAddr.toString(ipAddrText),
                        node->getId(), cp->getId(), cp->getName(), static_cast<Interface&>(*cp).getIfIndex());
            }
            else
            {
               debugPrintf(5, _T("findIpAddress(%s): nodeId=%u apId=%u apName=%s"), ipAddr.toString(ipAddrText), node->getId(), cp->getId(), cp->getName());
            }
         }
		}
		else if (iface != nullptr)
		{
		   // Connection not found but node with given IP address registered in the system
         response.setField(VID_CONNECTION_TYPE, (UINT16)CP_TYPE_UNKNOWN);
         response.setField(VID_MAC_ADDR, macAddr);
         response.setField(VID_IP_ADDRESS, ipAddr);
         response.setField(VID_LOCAL_NODE_ID, iface->getParentNodeId());
         response.setField(VID_LOCAL_INTERFACE_ID, iface->getId());
		}
	}
   else if (iface != nullptr)
   {
      // Connection not found but node with given IP address registered in the system
      response.setField(VID_CONNECTION_TYPE, (UINT16)CP_TYPE_UNKNOWN);
      response.setField(VID_IP_ADDRESS, ipAddr);
      response.setField(VID_LOCAL_NODE_ID, iface->getParentNodeId());
      response.setField(VID_LOCAL_INTERFACE_ID, iface->getId());
   }

	sendMessage(response);
}

/**
 * Find nodes by hostname
 */
void ClientSession::findHostname(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   response.setField(VID_RCC, RCC_SUCCESS);

   int32_t zoneUIN = request.getFieldAsUInt32(VID_ZONE_UIN);
   TCHAR hostname[MAX_DNS_NAME];
   request.getFieldAsString(VID_HOSTNAME, hostname, MAX_DNS_NAME);

   unique_ptr<SharedObjectArray<NetObj>> nodes = FindNodesByHostname(zoneUIN, hostname);

   int count = 0;
   uint32_t fieldId = VID_ELEMENT_LIST_BASE;
   for(int i = 0; i < nodes->size(); i++)
   {
      NetObj *node = nodes->get(i);
      if (!node->checkAccessRights(m_userId, OBJECT_ACCESS_READ))
         continue;
      response.setField(fieldId++, node->getId());
      count++;
   }
   response.setField(VID_NUM_ELEMENTS, count);

   sendMessage(response);
}

/**
 * Send image from library to client
 */
void ClientSession::sendImage(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   wchar_t guidText[64];
   uint32_t rcc = RCC_SUCCESS;
   BYTE *imageData = nullptr;
   size_t imageSize = 0;

   uuid_t guid;
   request.getFieldAsBinary(VID_GUID, guid, UUID_LENGTH);
   _uuid_to_string(guid, guidText);
   debugPrintf(5, L"sendImage: guid=%s", guidText);

   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
   DB_STATEMENT hStmt = DBPrepare(hdb, L"SELECT name,category,mimetype,protected,image_data FROM images WHERE guid=?");
   if (hStmt != nullptr)
   {
      DBBind(hStmt, 1, DB_SQLTYPE_VARCHAR, guidText, DB_BIND_STATIC);
      DB_RESULT result = DBSelectPrepared(hStmt);
      if (result != nullptr)
      {
         if (DBGetNumRows(result) > 0)
         {
            wchar_t buffer[MAX_DB_STRING];

            response.setField(VID_GUID, guid, UUID_LENGTH);
            DBGetField(result, 0, 0, buffer, MAX_DB_STRING);
            response.setField(VID_NAME, buffer);
            DBGetField(result, 0, 1, buffer, MAX_DB_STRING);
            response.setField(VID_CATEGORY, buffer);
            DBGetField(result, 0, 2, buffer, MAX_DB_STRING);
            response.setField(VID_IMAGE_MIMETYPE, buffer);
            response.setField(VID_IMAGE_PROTECTED, static_cast<uint16_t>(DBGetFieldLong(result, 0, 3)));

            imageData = DBGetFieldBinary(result, 0, 4, &imageSize);
            if ((imageData == nullptr) || (imageSize == 0))
               rcc = RCC_IO_ERROR;
         }
         else
         {
            rcc = RCC_INVALID_OBJECT_ID;
         }
         DBFreeResult(result);
      }
      else
      {
         rcc = RCC_DB_FAILURE;
      }
      DBFreeStatement(hStmt);
   }
   else
   {
      rcc = RCC_DB_FAILURE;
   }
   DBConnectionPoolReleaseConnection(hdb);

   response.setField(VID_RCC, rcc);
   sendMessage(response);

   if (rcc == RCC_SUCCESS)
   {
      std::istringstream stream(std::string(reinterpret_cast<const char*>(imageData), imageSize));
      sendFile(stream, request.getId());
   }
   MemFree(imageData);
}

/**
 * Handle image library change
 */
void ClientSession::onLibraryImageChange(const uuid& guid, bool removed)
{
   if (guid.isNull() || !isAuthenticated())
      return;

   NXCPMessage msg(CMD_IMAGE_LIBRARY_UPDATE, 0);
   msg.setField(VID_GUID, guid);
   msg.setField(VID_FLAGS, (UINT32)(removed ? 1 : 0));
   postMessage(msg);
}

/**
 * Update library image from client
 */
void ClientSession::updateImage(const NXCPMessage& request)
{
	NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   if (!checkSystemAccessRights(SYSTEM_ACCESS_MANAGE_IMAGE_LIB))
   {
	   response.setField(VID_RCC, RCC_ACCESS_DENIED);
      sendMessage(response);
      return;
   }

   TCHAR name[MAX_OBJECT_NAME] = _T("");
	TCHAR category[MAX_OBJECT_NAME] = _T("");
	TCHAR mimetype[MAX_DB_STRING] = _T("");
	TCHAR absFileName[MAX_PATH] = _T("");

	uuid guid = request.getFieldAsGUID(VID_GUID);
	if (guid.isNull())
	   guid = uuid::generate();

	TCHAR guidText[64];
	guid.toString(guidText);

	request.getFieldAsString(VID_NAME, name, MAX_OBJECT_NAME);
	request.getFieldAsString(VID_CATEGORY, category, MAX_OBJECT_NAME);
	request.getFieldAsString(VID_IMAGE_MIMETYPE, mimetype, MAX_DB_STRING);

	// Set default values for empty fields
	if (name[0] == 0)
		_tcscpy(name, guidText);
	if (category[0] == 0)
		_tcscpy(category, _T("Default"));
	if (mimetype[0] == 0)
		_tcscpy(mimetype, _T("image/unknown"));

	debugPrintf(5, _T("updateImage: guid=%s, name=%s, category=%s"), guidText, name, category);

   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();

	uint32_t rcc = RCC_SUCCESS;
   TCHAR query[MAX_DB_STRING];
   _sntprintf(query, MAX_DB_STRING, _T("SELECT protected FROM images WHERE guid = '%s'"), guidText);
   DB_RESULT result = DBSelect(hdb, query);
   if (result != nullptr)
   {
      int count = DBGetNumRows(result);
      TCHAR query[MAX_DB_STRING] = {0};
      if (count > 0)
      {
         bool isProtected = DBGetFieldLong(result, 0, 0) != 0; // protected
         if (!isProtected)
         {
            _sntprintf(query, MAX_DB_STRING, _T("UPDATE images SET name = %s, category = %s, mimetype = %s WHERE guid = '%s'"),
                  (const TCHAR *)DBPrepareString(hdb, name),
                  (const TCHAR *)DBPrepareString(hdb, category),
                  (const TCHAR *)DBPrepareString(hdb, mimetype, 32),
                  guidText);
         }
         else
         {
            rcc = RCC_PROTECTED_IMAGE;
         }
      }
      else
      {
         // not found in DB, create
         _sntprintf(query, MAX_DB_STRING, _T("INSERT INTO images (guid, name, category, mimetype, protected, width, height) VALUES ('%s', %s, %s, %s, 0, 0, 0)"),
               guidText,
               (const TCHAR *)DBPrepareString(hdb, name),
               (const TCHAR *)DBPrepareString(hdb, category),
               (const TCHAR *)DBPrepareString(hdb, mimetype, 32));
      }

      if (query[0] != 0)
      {
         if (DBQuery(hdb, query))
         {
            // Stage uploaded bytes to a temp file under {datadir}/images; on
            // completion the lambda loads it into image_data column and unlinks.
            _sntprintf(absFileName, MAX_PATH, _T("%s%s%s%s"), g_netxmsdDataDir, DDIR_IMAGES, FS_PATH_SEPARATOR, guidText);
            debugPrintf(5, _T("updateImage: guid=%s, stagingFile=%s"), guidText, absFileName);

            bool isSVG = !_tcsicmp(mimetype, _T("image/svg+xml"));
            ServerDownloadFileInfo *dInfo = new ServerDownloadFileInfo(absFileName,
               [guid, isSVG] (const TCHAR *fileName, uint32_t uploadData, bool success) -> void
               {
                  if (success)
                  {
                     if (isSVG)
                        SanitizeSVGFile(fileName);

                     size_t fileSize = 0;
                     BYTE *data = LoadFile(fileName, &fileSize);
                     if (data != nullptr)
                     {
                        DB_HANDLE cbHdb = DBConnectionPoolAcquireConnection();
                        DB_STATEMENT cbStmt = DBPrepare(cbHdb, L"UPDATE images SET image_data=?,width=?,height=?,content_hash=? WHERE guid=?");
                        if (cbStmt != nullptr)
                        {
                           ImageDataAttributes attributes(data, fileSize);
                           DBBind(cbStmt, 1, DB_SQLTYPE_TEXT, data, fileSize, DB_BIND_DYNAMIC);
                           DBBind(cbStmt, 2, DB_SQLTYPE_INTEGER, attributes.width);
                           DBBind(cbStmt, 3, DB_SQLTYPE_INTEGER, attributes.height);
                           DBBind(cbStmt, 4, DB_SQLTYPE_VARCHAR, attributes.hash, DB_BIND_STATIC);
                           DBBind(cbStmt, 5, DB_SQLTYPE_VARCHAR, guid);
                           DBExecute(cbStmt);
                           DBFreeStatement(cbStmt);
                        }
                        else
                        {
                           MemFree(data);
                        }
                        DBConnectionPoolReleaseConnection(cbHdb);
                     }
                     EnumerateClientSessions([] (ClientSession *pSession, void *arg) { pSession->onLibraryImageChange(*((const uuid *)arg), false); }, (void *)&guid);
                  }
                  _tremove(fileName);
               });
            if (dInfo->open())
            {
               m_downloadFileMap.set(request.getId(), dInfo);
            }
            else
            {
               rcc = RCC_IO_ERROR;
            }
         }
         else
         {
            rcc = RCC_DB_FAILURE;
         }
      }

      DBFreeResult(result);
   }
   else
   {
      rcc = RCC_DB_FAILURE;
   }

	if (rcc == RCC_SUCCESS)
	{
		response.setField(VID_GUID, guid);
	}

   DBConnectionPoolReleaseConnection(hdb);
	response.setField(VID_RCC, rcc);
	sendMessage(response);
}

/**
 * Delete image from library
 */
void ClientSession::deleteImage(const NXCPMessage& request)
{
	NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   if (!checkSystemAccessRights(SYSTEM_ACCESS_MANAGE_IMAGE_LIB))
   {
	   response.setField(VID_RCC, RCC_ACCESS_DENIED);
      sendMessage(response);
      return;
   }

	uuid guid = request.getFieldAsGUID(VID_GUID);
   TCHAR guidText[64];
	guid.toString(guidText);
	debugPrintf(5, _T("deleteImage: guid=%s"), guidText);

   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();

   uint32_t rcc = RCC_SUCCESS;
   TCHAR query[MAX_DB_STRING];
	_sntprintf(query, MAX_DB_STRING, _T("SELECT protected FROM images WHERE guid = '%s'"), guidText);
	DB_RESULT hResult = DBSelect(hdb, query);
	if (hResult != nullptr)
	{
		if (DBGetNumRows(hResult) > 0)
		{
			if (DBGetFieldLong(hResult, 0, 0) == 0)
			{
				_sntprintf(query, MAX_DB_STRING, _T("DELETE FROM images WHERE protected = 0 AND guid = '%s'"), guidText);
				if (!DBQuery(hdb, query))
				{
					rcc = RCC_DB_FAILURE;
				}
			}
			else
			{
            rcc = RCC_PROTECTED_IMAGE;
			}
		}
		else
		{
			rcc = RCC_INVALID_OBJECT_ID;
		}
		DBFreeResult(hResult);
	}
	else
	{
		rcc = RCC_DB_FAILURE;
	}

   DBConnectionPoolReleaseConnection(hdb);

	response.setField(VID_RCC, rcc);
	sendMessage(response);

	if (rcc == RCC_SUCCESS)
	{
		EnumerateClientSessions(ImageLibraryDeleteCallback, &guid);
	}
}

/**
 * Send list of available images (in category)
 */
void ClientSession::listImages(const NXCPMessage& request)
{
	NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

	uint32_t rcc = RCC_SUCCESS;

   TCHAR category[MAX_DB_STRING];
	if (request.isFieldExist(VID_CATEGORY))
	{
		request.getFieldAsString(VID_CATEGORY, category, MAX_DB_STRING);
	}
	else
	{
		category[0] = 0;
	}
	debugPrintf(5, _T("listImages: category=%s"), category[0] == 0 ? _T("*ANY*") : category);

   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();

   StringBuffer query(_T("SELECT guid,name,category,mimetype,protected FROM images"));
	if (category[0] != 0)
	{
		query.append(_T(" WHERE category="));
      query.append(DBPrepareString(hdb, category));
	}

	DB_RESULT result = DBSelect(hdb, query);
	if (result != nullptr)
	{
		int count = DBGetNumRows(result);
		response.setField(VID_NUM_RECORDS, static_cast<uint32_t>(count));

		TCHAR buffer[MAX_DB_STRING];
		uint32_t varId = VID_IMAGE_LIST_BASE;
		for (int i = 0; i < count; i++)
		{
			uuid guid = DBGetFieldGUID(result, i, 0);	// guid
			response.setField(varId++, guid);

			DBGetField(result, i, 1, buffer, MAX_DB_STRING);	// image name
			response.setField(varId++, buffer);

			DBGetField(result, i, 2, buffer, MAX_DB_STRING);	// category
			response.setField(varId++, buffer);

			DBGetField(result, i, 3, buffer, MAX_DB_STRING);	// mime type
			response.setField(varId++, buffer);

			response.setField(varId++, static_cast<uint16_t>(DBGetFieldLong(result, i, 4))); // protected flag
		}

		DBFreeResult(result);
	}
	else
	{
		rcc = RCC_DB_FAILURE;
	}

   DBConnectionPoolReleaseConnection(hdb);
	response.setField(VID_RCC, rcc);
	sendMessage(response);
}

/**
 * Execute server side command on object
 */
void ClientSession::executeServerCommand(const NXCPMessage& request)
{
	NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

	uint32_t nodeId = request.getFieldAsUInt32(VID_OBJECT_ID);
	shared_ptr<NetObj> object = FindObjectById(nodeId);
	if (object != nullptr)
	{
		if (object->checkAccessRights(m_userId, OBJECT_ACCESS_CONTROL))
		{
			if ((object->getObjectClass() == OBJECT_NODE) || (object->getObjectClass() == OBJECT_CONTAINER) ||
			         (object->getObjectClass() == OBJECT_COLLECTOR) || (object->getObjectClass() == OBJECT_SERVICEROOT) ||
			         (object->getObjectClass() == OBJECT_FACILITY) || (object->getObjectClass() == OBJECT_POWERDOMAIN) ||
			         (object->getObjectClass() == OBJECT_COOLINGZONE) || (object->getObjectClass() == OBJECT_ROOM) ||
			         (object->getObjectClass() == OBJECT_SUBNET) || (object->getObjectClass() == OBJECT_CLUSTER) ||
			         (object->getObjectClass() == OBJECT_ZONE))
			{
		      unique_ptr<Alarm> alarm(FindAlarmById(request.getFieldAsUInt32(VID_ALARM_ID)));
		      if ((alarm != nullptr) && !alarm->checkContextAccess(*object, this))
		      {
		         response.setField(VID_RCC, RCC_ACCESS_DENIED);
		         sendMessage(response);
		         return;
		      }
			   shared_ptr<ServerCommandExecutor> commandExecutor = ServerCommandExecutor::createFromMessage(request, alarm.get(), this);
            uint32_t taskId = commandExecutor->getId();
			   m_serverCommands.put(taskId, commandExecutor);
			   if (commandExecutor->execute())
			   {
			      debugPrintf(5, _T("Started process executor %u for command %s, node id %d"), taskId, commandExecutor->getMaskedCommand(), nodeId);
               StringMap inputFields(request, VID_FIELD_LIST_BASE, VID_NUM_FIELDS);
               StringList maskedFields(request, VID_MASKED_FIELD_LIST_BASE, VID_NUM_MASKED_FIELDS);
               String inputFieldsLog = BuildAuditInputFieldsString(inputFields, &maskedFields);
               writeAuditLog(AUDIT_OBJECTS, true, nodeId, _T("Server command executed: %s%s"),
                     commandExecutor->getMaskedCommand(), inputFieldsLog.cstr());
               response.setField(VID_COMMAND_ID, taskId);
               response.setField(VID_RCC, RCC_SUCCESS);
			   }
			   else
			   {
	            m_serverCommands.remove(taskId);
               response.setField(VID_RCC, RCC_INTERNAL_ERROR);
			   }
			}
			else
			{
				response.setField(VID_RCC, RCC_INCOMPATIBLE_OPERATION);
			}
		}
		else
		{
			response.setField(VID_RCC, RCC_ACCESS_DENIED);
			writeAuditLog(AUDIT_OBJECTS, false, nodeId, _T("Access denied on server command execution"));
		}
	}
	else
	{
		response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
	}

	sendMessage(response);
}

/**
 * Stop server command
 */
void ClientSession::stopServerCommand(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   shared_ptr<ProcessExecutor> cmd = m_serverCommands.get(static_cast<pid_t>(request.getFieldAsUInt64(VID_COMMAND_ID)));
   if (cmd != nullptr)
   {
      cmd->stop();
      response.setField(VID_RCC, RCC_SUCCESS);
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_REQUEST);
   }

   sendMessage(response);
}

/**
 * Wait for process executor completion
 */
static void WaitForExecutorCompletion(const shared_ptr<ProcessExecutor>& executor)
{
   executor->waitForCompletion(INFINITE);
   nxlog_debug_tag(DEBUG_TAG, 5, _T("Process executor %u completed"), executor->getId());
}

/**
 * Unregister server command (expected to be called from executor itself)
 */
void ClientSession::unregisterServerCommand(pid_t taskId)
{
   shared_ptr<ProcessExecutor> executor = m_serverCommands.get(taskId);
   if (executor != nullptr)
   {
      m_serverCommands.remove(taskId);
      ThreadPoolExecuteSerialized(g_clientThreadPool, _T("UnregisterCmd"), WaitForExecutorCompletion, executor);
   }
}

/**
 * Upload file from server to agent
 */
void ClientSession::uploadFileToAgent(const NXCPMessage& request)
{
	NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

	uint32_t nodeId = request.getFieldAsUInt32(VID_OBJECT_ID);
	shared_ptr<NetObj> object = FindObjectById(nodeId);
	if (object != nullptr)
	{
		if (object->checkAccessRights(m_userId, OBJECT_ACCESS_CONTROL))
		{
			if (object->getObjectClass() == OBJECT_NODE)
			{
				TCHAR *localFile = request.getFieldAsString(VID_FILE_NAME);
				TCHAR *remoteFile = request.getFieldAsString(VID_DESTINATION_FILE_NAME);
				if (localFile != nullptr)
				{
				   uint64_t taskId = StartFileUploadToAgent(static_pointer_cast<Node>(object), localFile, remoteFile, m_userId);
               writeAuditLog(AUDIT_OBJECTS, true, nodeId, _T("File upload to node %s initiated, local=\"%s\", remote=\"%s\""), object->getName(), CHECK_NULL(localFile), CHECK_NULL(remoteFile));
               response.setField(VID_RCC, RCC_SUCCESS);
               response.setField(VID_TASK_ID, taskId);
				}
				else
				{
					response.setField(VID_RCC, RCC_INVALID_ARGUMENT);
				}
				MemFree(localFile);
				MemFree(remoteFile);
			}
			else
			{
				response.setField(VID_RCC, RCC_INCOMPATIBLE_OPERATION);
			}
		}
		else
		{
			response.setField(VID_RCC, RCC_ACCESS_DENIED);
			writeAuditLog(AUDIT_OBJECTS, false, nodeId, _T("Access denied on upload file to node %s"), object->getName());
		}
	}
	else
	{
		response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
	}

	sendMessage(response);
}

/**
 * Open server console
 */
void ClientSession::openConsole(const NXCPMessage& request)
{
	NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

	if (m_systemAccessRights & SYSTEM_ACCESS_SERVER_CONSOLE)
	{
      if (!isConsoleOpen())
      {
         InterlockedOr(&m_flags, CSF_CONSOLE_OPEN);
         m_console = new ClientSessionConsole(this);
      }
      response.setField(VID_RCC, RCC_SUCCESS);
	}
	else
	{
		response.setField(VID_RCC, RCC_ACCESS_DENIED);
	}

	sendMessage(response);
}

/**
 * Close server console
 */
void ClientSession::closeConsole(const NXCPMessage& request)
{
	NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

	if (m_systemAccessRights & SYSTEM_ACCESS_SERVER_CONSOLE)
	{
		if (isConsoleOpen())
		{
		   InterlockedAnd(&m_flags, ~CSF_CONSOLE_OPEN);
			delete_and_null(m_console);
			response.setField(VID_RCC, RCC_SUCCESS);
		}
		else
		{
			response.setField(VID_RCC, RCC_OUT_OF_STATE_REQUEST);
		}
	}
	else
	{
		response.setField(VID_RCC, RCC_ACCESS_DENIED);
	}

	sendMessage(response);
}

/**
 * Process console command
 */
void ClientSession::processConsoleCommand(const NXCPMessage& request)
{
	NXCPMessage msg(CMD_REQUEST_COMPLETED, request.getId());

	if ((m_systemAccessRights & SYSTEM_ACCESS_SERVER_CONSOLE) && isConsoleOpen())
	{
		TCHAR command[256];
		request.getFieldAsString(VID_COMMAND, command, 256);
		int rc = ProcessConsoleCommand(command, m_console);
      switch(rc)
      {
         case CMD_EXIT_SHUTDOWN:
            ThreadCreate(InitiateShutdown, ShutdownReason::FROM_REMOTE_CONSOLE);
            break;
         case CMD_EXIT_CLOSE_SESSION:
				msg.setEndOfSequence();
				break;
         default:
            break;
      }
		msg.setField(VID_RCC, RCC_SUCCESS);
	}
	else
	{
		msg.setField(VID_RCC, RCC_ACCESS_DENIED);
	}

	sendMessage(&msg);
}

/**
 * Get VLANs configured on device
 */
void ClientSession::getVlans(const NXCPMessage& request)
{
	NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

	shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID));
	if (object != nullptr)
	{
		if (object->checkAccessRights(m_userId, OBJECT_ACCESS_READ))
		{
			if (object->getObjectClass() == OBJECT_NODE)
			{
				shared_ptr<VlanList> vlans = static_cast<Node&>(*object).getVlans();
				if (vlans != nullptr)
				{
					vlans->fillMessage(&response);
					response.setField(VID_RCC, RCC_SUCCESS);
		         writeAuditLog(AUDIT_OBJECTS, true, object->getId(), _T("VLAN information read"));
				}
				else
				{
					response.setField(VID_RCC, RCC_RESOURCE_NOT_AVAILABLE);
				}
			}
			else
			{
				response.setField(VID_RCC, RCC_INCOMPATIBLE_OPERATION);
			}
		}
		else
		{
			response.setField(VID_RCC, RCC_ACCESS_DENIED);
			writeAuditLog(AUDIT_OBJECTS, false, object->getId(), _T("Access denied on reading VLAN information"));
		}
	}
	else
	{
		response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
	}

	sendMessage(response);
}

/**
 * Send to client list of files in server's file store
 */
void ClientSession::listServerFileStore(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   int length = request.getFieldAsInt32(VID_EXTENSION_COUNT);
   debugPrintf(8, _T("ClientSession::listServerFileStore: length of filter type array is %d"), length);

   uint32_t varId = VID_EXTENSION_LIST_BASE;
   StringList extensionList;
   bool soundFiles = (length > 0);
   for(int i = 0; i < length; i++)
   {
      TCHAR ext[256];
      if (request.getFieldAsString(varId++, ext, 256) == nullptr)
      {
         soundFiles = false;
         break;
      }
      if (!m_soundFileTypes.contains(ext))
         soundFiles = false;
      extensionList.add(ext);
   }

   bool mibFiles = request.getFieldAsBoolean(VID_MIB_FILE);

   if ((m_systemAccessRights & SYSTEM_ACCESS_READ_SERVER_FILES) || soundFiles)
   {
      wchar_t path[MAX_PATH];
      wcslcpy(path, g_netxmsdDataDir, MAX_PATH);
      wcslcat(path, mibFiles ? DDIR_MIBS : DDIR_FILES, MAX_PATH);
      DIRHANDLEW *dir = OpenDirW(path);
      if (dir != nullptr)
      {
         wcscat(path, FS_PATH_SEPARATOR);
         int pos = (int)_tcslen(path);

         DIRENTRYW *d;
         NX_STAT_STRUCT st;
         uint32_t count = 0, fieldId = VID_INSTANCE_LIST_BASE;
         while((d = ReadDirW(dir)) != nullptr)
         {
            if (!wcscmp(d->d_name, L".") || !wcscmp(d->d_name, L".."))
               continue;

            if (length != 0)
            {
               bool correctType = false;
               wchar_t *extension = wcsrchr(d->d_name, L'.');
               if (extension != nullptr)
               {
                  extension++;
                  for(int j = 0; j < extensionList.size(); j++)
                  {
                     if (!wcscmp(extension, extensionList.get(j)))
                     {
                        correctType = true;
                        break;
                     }
                  }
               }
               if (!correctType)
               {
                  continue;
               }
            }
            wcslcpy(&path[pos], d->d_name, MAX_PATH - pos);
            if (CALL_STAT(path, &st) == 0)
            {
               if (S_ISREG(st.st_mode))
               {
                  response.setField(fieldId++, d->d_name);
                  response.setField(fieldId++, (uint64_t)st.st_size);
                  response.setField(fieldId++, (uint64_t)st.st_mtime);
                  fieldId += 7;
                  count++;
               }
            }
         }
         CloseDirW(dir);
         response.setField(VID_INSTANCE_COUNT, count);
         response.setField(VID_RCC, RCC_SUCCESS);
      }
      else
      {
         response.setField(VID_RCC, RCC_IO_ERROR);
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }

   sendMessage(response);
}

/**
 * Receive file from client
 */
void ClientSession::receiveFile(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

	if (m_systemAccessRights & SYSTEM_ACCESS_MANAGE_SERVER_FILES)
   {
		TCHAR fileName[MAX_PATH];

      request.getFieldAsString(VID_FILE_NAME, fileName, MAX_PATH);
      const TCHAR *cleanFileName = GetCleanFileName(fileName);

      bool isMibFile = request.getFieldAsBoolean(VID_MIB_FILE);

      TCHAR fullPath[MAX_PATH];
      _tcslcpy(fullPath, g_netxmsdDataDir, MAX_PATH);
      _tcslcat(fullPath, isMibFile ? DDIR_MIBS : DDIR_FILES, MAX_PATH);
      _tcslcat(fullPath, FS_PATH_SEPARATOR, MAX_PATH);
      _tcslcat(fullPath, cleanFileName, MAX_PATH);
      if (isMibFile)
      {
         // Make sure file extension is .mib
         size_t l = _tcslen(fullPath);
         if (_tcscmp(&fullPath[l - 4], _T(".mib")))
         {
            if (!_tcscmp(&fullPath[l - 4], _T(".MIB")))
            {
               _tcslwr(&fullPath[l - 3]);
            }
            else
            {
               _tcslcat(fullPath, _T(".mib"), MAX_PATH);
            }
         }
      }

      ServerDownloadFileInfo *fInfo = new ServerDownloadFileInfo(fullPath,
         [isMibFile] (const TCHAR *name, uint32_t uploadData, bool success) -> void
         {
            if (success)
               NotifyClientSessions(NX_NOTIFY_FILE_LIST_CHANGED, isMibFile ? 1 : 0);
         },
         request.getFieldAsTime(VID_MODIFICATION_TIME));
      if (fInfo->open())
      {
         m_downloadFileMap.set(request.getId(), fInfo);
         response.setField(VID_RCC, RCC_SUCCESS);
         writeAuditLog(AUDIT_SYSCFG, true, 0, _T("Started upload of file \"%s\" to server"), fileName);
      }
      else
      {
         delete fInfo;
         response.setField(VID_RCC, RCC_IO_ERROR);
      }
   }
   else
   {
      writeAuditLog(AUDIT_SYSCFG, false, 0, _T("Access denied on upload file to server"));
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }

   sendMessage(response);
}

/**
 * Upload report definition package to reporting server
 */
void ClientSession::uploadReportDefinition(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   if (m_systemAccessRights & SYSTEM_ACCESS_REPORTING_SERVER)
   {
      TCHAR fileName[MAX_PATH];
      request.getFieldAsString(VID_FILE_NAME, fileName, MAX_PATH);
      const TCHAR *cleanFileName = GetCleanFileName(fileName);

      // Validate file extension
      size_t len = _tcslen(cleanFileName);
      if (len < 5 || (_tcsicmp(&cleanFileName[len - 4], L".jar") && _tcsicmp(&cleanFileName[len - 4], L".zip")))
      {
         response.setField(VID_RCC, RCC_INVALID_ARGUMENT);
         sendMessage(response);
         return;
      }

      // Create temp file path
      TCHAR tempPath[MAX_PATH];
      _sntprintf(tempPath, MAX_PATH, L"%s" DDIR_FILES FS_PATH_SEPARATOR L"_rpt_%u.tmp", g_netxmsdDataDir, request.getId());

      String originalName(cleanFileName);
      ServerDownloadFileInfo *fInfo = new ServerDownloadFileInfo(tempPath,
         [originalName] (const TCHAR *name, uint32_t uploadData, bool success) -> void
         {
            if (success)
            {
               String localPath(name);
               ThreadPoolExecute(g_mainThreadPool,
                  [localPath, originalName] () -> void
                  {
                     uint32_t rcc = StreamFileToReportingServer(localPath, originalName);
                     if (rcc != RCC_SUCCESS)
                        nxlog_debug_tag(L"reporting", 4, L"Failed to stream report definition \"%s\" to reporting server (RCC=%u)", originalName.cstr(), rcc);
                     else
                        nxlog_debug_tag(L"reporting", 4, L"Report definition \"%s\" successfully deployed to reporting server", originalName.cstr());
                     _tremove(localPath);
                  });
            }
            else
            {
               _tremove(name);
            }
         },
         request.getFieldAsTime(VID_MODIFICATION_TIME));

      if (fInfo->open())
      {
         m_downloadFileMap.set(request.getId(), fInfo);
         response.setField(VID_RCC, RCC_SUCCESS);
         writeAuditLog(AUDIT_SYSCFG, true, 0, L"Started upload of report definition \"%s\"", cleanFileName);
      }
      else
      {
         delete fInfo;
         response.setField(VID_RCC, RCC_IO_ERROR);
      }
   }
   else
   {
      writeAuditLog(AUDIT_SYSCFG, false, 0, L"Access denied on upload report definition");
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }

   sendMessage(response);
}

/**
 * Rename file in store
 */
void ClientSession::renameFile(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

	if (m_systemAccessRights & SYSTEM_ACCESS_MANAGE_SERVER_FILES)
   {
		TCHAR oldFileName[MAX_PATH];
      request.getFieldAsString(VID_FILE_NAME, oldFileName, MAX_PATH);

      TCHAR newFileName[MAX_PATH];
      request.getFieldAsString(VID_NEW_FILE_NAME, newFileName, MAX_PATH);

      TCHAR fullPathOld[MAX_PATH], fullPathNew[MAX_PATH];
      _tcslcpy(fullPathOld, g_netxmsdDataDir, MAX_PATH);
      _tcslcat(fullPathOld, DDIR_FILES, MAX_PATH);
      _tcslcat(fullPathOld, FS_PATH_SEPARATOR, MAX_PATH);
      _tcscpy(fullPathNew, fullPathOld);
      _tcslcat(fullPathOld, GetCleanFileName(oldFileName), MAX_PATH);
      _tcslcat(fullPathNew, GetCleanFileName(newFileName), MAX_PATH);

      if (_trename(fullPathOld, fullPathNew) == 0)
      {
         NotifyClientSessions(NX_NOTIFY_FILE_LIST_CHANGED, 0);
         response.setField(VID_RCC, RCC_SUCCESS);
      }
      else
      {
         response.setField(VID_RCC, RCC_IO_ERROR);
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }

   sendMessage(response);
}

/**
 * Delete file in store
 */
void ClientSession::deleteFile(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   if (m_systemAccessRights & SYSTEM_ACCESS_MANAGE_SERVER_FILES)
   {
      TCHAR fileName[MAX_PATH];
      request.getFieldAsString(VID_FILE_NAME, fileName, MAX_PATH);

      bool isMibFile = request.getFieldAsBoolean(VID_MIB_FILE);

      TCHAR fullPath[MAX_PATH];
      _tcslcpy(fullPath, g_netxmsdDataDir, MAX_PATH);
      _tcslcat(fullPath, isMibFile ? DDIR_MIBS : DDIR_FILES, MAX_PATH);
      _tcslcat(fullPath, FS_PATH_SEPARATOR, MAX_PATH);
      _tcslcat(fullPath, GetCleanFileName(fileName), MAX_PATH);

      if (_tremove(fullPath) == 0)
      {
         NotifyClientSessions(NX_NOTIFY_FILE_LIST_CHANGED, isMibFile ? 1 : 0);
         response.setField(VID_RCC, RCC_SUCCESS);
      }
      else
      {
         response.setField(VID_RCC, RCC_IO_ERROR);
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }

   sendMessage(response);
}

/**
 * Get network path between two nodes
 */
void ClientSession::getNetworkPath(const NXCPMessage& request)
{
	NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

	shared_ptr<NetObj> node1 = FindObjectById(request.getFieldAsUInt32(VID_SOURCE_OBJECT_ID));
	shared_ptr<NetObj> node2 = FindObjectById(request.getFieldAsUInt32(VID_DESTINATION_OBJECT_ID));

	if ((node1 != nullptr) && (node2 != nullptr))
	{
		if (node1->checkAccessRights(m_userId, OBJECT_ACCESS_READ) &&
		    node2->checkAccessRights(m_userId, OBJECT_ACCESS_READ))
		{
			if ((node1->getObjectClass() == OBJECT_NODE) && (node2->getObjectClass() == OBJECT_NODE))
			{
				shared_ptr<NetworkPath> path = TraceRoute(static_pointer_cast<Node>(node1), static_pointer_cast<Node>(node2));
				if (path != nullptr)
				{
					response.setField(VID_RCC, RCC_SUCCESS);
					path->fillMessage(&response);
				}
				else
				{
					response.setField(VID_RCC, RCC_INTERNAL_ERROR);
				}
			}
			else
			{
				response.setField(VID_RCC, RCC_INCOMPATIBLE_OPERATION);
			}
		}
		else
		{
			response.setField(VID_RCC, RCC_ACCESS_DENIED);
		}
	}
	else
	{
		response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
	}

	sendMessage(response);
}

/**
 * Get L2 network path between two nodes
 */
void ClientSession::getL2NetworkPath(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   shared_ptr<NetObj> node1 = FindObjectById(request.getFieldAsUInt32(VID_SOURCE_OBJECT_ID));
   shared_ptr<NetObj> node2 = FindObjectById(request.getFieldAsUInt32(VID_DESTINATION_OBJECT_ID));

   if ((node1 != nullptr) && (node2 != nullptr))
   {
      if (node1->checkAccessRights(m_userId, OBJECT_ACCESS_READ) &&
          node2->checkAccessRights(m_userId, OBJECT_ACCESS_READ))
      {
         if ((node1->getObjectClass() == OBJECT_NODE) && (node2->getObjectClass() == OBJECT_NODE))
         {
            shared_ptr<NetworkPath> path = TraceL2Path(static_pointer_cast<Node>(node1), static_pointer_cast<Node>(node2));
            if (path != nullptr)
            {
               response.setField(VID_RCC, RCC_SUCCESS);
               path->fillMessage(&response);
            }
            else
            {
               response.setField(VID_RCC, RCC_INTERNAL_ERROR);
            }
         }
         else
         {
            response.setField(VID_RCC, RCC_INCOMPATIBLE_OPERATION);
         }
      }
      else
      {
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   sendMessage(response);
}

/**
 * Get physical components of the node
 */
void ClientSession::getNodeComponents(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   // Get node id and check object class and access rights
   shared_ptr<NetObj> node = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID), OBJECT_NODE);
   if (node != nullptr)
   {
      if (node->checkAccessRights(m_userId, OBJECT_ACCESS_READ))
      {
			shared_ptr<ComponentTree> components = static_cast<Node&>(*node).getComponents();
			if (components != nullptr)
			{
				response.setField(VID_RCC, RCC_SUCCESS);
				components->fillMessage(&response, VID_COMPONENT_LIST_BASE);
			}
			else
			{
				response.setField(VID_RCC, RCC_NO_COMPONENT_DATA);
			}
      }
      else
      {
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
      }
   }
   else  // No object with given ID
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   sendMessage(response);
}

/**
 * Get device view for given node
 */
void ClientSession::getDeviceView(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   // Get node id and check object class and access rights
   shared_ptr<NetObj> node = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID), OBJECT_NODE);
   if (node != nullptr)
   {
      if (node->checkAccessRights(m_userId, OBJECT_ACCESS_READ))
      {
         shared_ptr<DeviceView> deviceView = static_cast<Node&>(*node).getDeviceView();
         if (deviceView != nullptr)
         {
            response.setField(VID_RCC, RCC_SUCCESS);
            deviceView->fillMessage(&response);
         }
         else
         {
            response.setField(VID_RCC, RCC_NO_DEVICE_VIEW);
         }
      }
      else
      {
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
      }
   }
   else  // No object with given ID
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   sendMessage(response);
}

/**
 * Get list of software packages installed on node
 */
void ClientSession::getNodeSoftware(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   // Get node id and check object class and access rights
   shared_ptr<NetObj> node = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID), OBJECT_NODE);
   if (node != nullptr)
   {
      if (node->checkAccessRights(m_userId, OBJECT_ACCESS_READ))
      {
         static_cast<Node&>(*node).writePackageListToMessage(&response);
      }
      else
      {
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
      }
   }
   else  // No object with given ID
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   sendMessage(response);
}

/**
 * Get list of hardware installed on node
 */
void ClientSession::getNodeHardware(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   shared_ptr<NetObj> node = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID), OBJECT_NODE);
   if (node != nullptr)
   {
      if (node->checkAccessRights(m_userId, OBJECT_ACCESS_READ))
         static_cast<Node&>(*node).writeHardwareListToMessage(&response);
      else
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   sendMessage(response);
}

/**
 * Get list of Windows performance objects supported by node
 */
void ClientSession::getWinPerfObjects(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   shared_ptr<NetObj> node = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID), OBJECT_NODE);
   if (node != nullptr)
   {
      if (node->checkAccessRights(m_userId, OBJECT_ACCESS_READ))
      {
			static_cast<Node&>(*node).writeWinPerfObjectsToMessage(&response);
      }
      else
      {
         writeAuditLog(AUDIT_OBJECTS, false, node->getId(), _T("Access denied on reading list of Windows performance counters"));
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
      }
   }
   else  // No object with given ID
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   sendMessage(response);
}

/**
 * Get list of user sessions on a node
 */
void ClientSession::getUserSessions(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   shared_ptr<NetObj> node = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID), OBJECT_NODE);
   if (node != nullptr)
   {
      if (node->checkAccessRights(m_userId, OBJECT_ACCESS_READ))
      {
         shared_ptr<AgentConnectionEx> conn = static_cast<Node&>(*node).getAgentConnection();
         if (conn != nullptr)
         {
            ObjectArray<UserSession> *sessions;
            uint32_t status = conn->getUserSessions(&sessions);
            if (status == ERR_SUCCESS)
            {
               response.setField(VID_RCC, RCC_SUCCESS);
               response.setField(VID_NUM_SESSIONS, sessions->size());

               uint32_t fieldId = VID_SESSION_DATA_BASE;
               for(int i = 0; i < sessions->size(); i++)
               {
                  sessions->get(i)->fillMessage(&response, fieldId);
                  fieldId += 64;
               }

               delete sessions;
            }
            else
            {
               response.setField(VID_RCC, AgentErrorToRCC(status));
            }
         }
         else
         {
            response.setField(VID_RCC, RCC_NO_CONNECTION_TO_AGENT);
         }
      }
      else
      {
         writeAuditLog(AUDIT_OBJECTS, false, node->getId(), _T("Access denied on reading user session list"));
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
      }
   }
   else  // No object with given ID
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   sendMessage(response);
}

/**
 * Get threshold summary for underlying data collection targets
 */
void ClientSession::getThresholdSummary(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   // Get object id and check object class and access rights
   shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID));
   if (object != nullptr)
   {
      if (object->checkAccessRights(m_userId, OBJECT_ACCESS_READ))
      {
			if (object->showThresholdSummary())
			{
				auto targets = new SharedObjectArray<DataCollectionTarget>();
				object->addChildDCTargetsToList(targets, m_userId);
				uint32_t fieldId = VID_THRESHOLD_BASE;
				for(int i = 0; i < targets->size(); i++)
				{
					if (targets->get(i)->checkAccessRights(m_userId, OBJECT_ACCESS_READ))
						fieldId = targets->get(i)->getThresholdSummary(&response, fieldId, m_userId);
				}
				delete targets;
			}
			else
			{
	         response.setField(VID_RCC, RCC_INCOMPATIBLE_OPERATION);
			}
      }
      else
      {
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
      }
   }
   else  // No object with given ID
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   sendMessage(response);
}

/**
 * List configured mapping tables
 */
void ClientSession::listMappingTables(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
	if (m_systemAccessRights & SYSTEM_ACCESS_MANAGE_MAPPING_TBLS)
	{
		response.setField(VID_RCC, ListMappingTables(&response));
	}
	else
	{
		response.setField(VID_RCC, RCC_ACCESS_DENIED);
		writeAuditLog(AUDIT_SYSCFG, false, 0, _T("Access denied on reading mapping table list"));
	}
   sendMessage(response);
}

/**
 * Get content of specific mapping table
 */
void ClientSession::getMappingTable(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
	response.setField(VID_RCC, GetMappingTable(request.getFieldAsUInt32(VID_MAPPING_TABLE_ID), &response));
   sendMessage(response);
}

/**
 * Create or update mapping table
 */
void ClientSession::updateMappingTable(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
	if (m_systemAccessRights & SYSTEM_ACCESS_MANAGE_MAPPING_TBLS)
	{
		uint32_t id;
		response.setField(VID_RCC, UpdateMappingTable(request, &id, this));
		response.setField(VID_MAPPING_TABLE_ID, id);
	}
	else
	{
		response.setField(VID_RCC, RCC_ACCESS_DENIED);
      writeAuditLog(AUDIT_SYSCFG, false, 0, _T("Access denied on updating mapping table [%d]"), request.getFieldAsInt32(VID_MAPPING_TABLE_ID));
	}
   sendMessage(response);
}

/**
 * Delete mapping table
 */
void ClientSession::deleteMappingTable(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   uint32_t tableId = request.getFieldAsUInt32(VID_MAPPING_TABLE_ID);
	if (m_systemAccessRights & SYSTEM_ACCESS_MANAGE_MAPPING_TBLS)
	{
		response.setField(VID_RCC, DeleteMappingTable(tableId, this));
	}
	else
	{
		response.setField(VID_RCC, RCC_ACCESS_DENIED);
      writeAuditLog(AUDIT_SYSCFG, false, 0, _T("Access denied on deleting mapping table [%d]"), tableId);
	}
   sendMessage(response);
}

/**
 * List DCI retention policies
 */
void ClientSession::listRetentionPolicies(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   FillRetentionPolicyListMessage(&response);
   response.setField(VID_RCC, RCC_SUCCESS);
   sendMessage(response);
}

/**
 * Create or modify DCI retention policy
 */
void ClientSession::updateRetentionPolicy(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   if (m_systemAccessRights & SYSTEM_ACCESS_SERVER_CONFIG)
   {
      uint32_t policyId = 0;
      response.setField(VID_RCC, ModifyRetentionPolicy(RetentionPolicy(request), &policyId, this));
      response.setField(VID_RETENTION_POLICY_ID, policyId);
   }
   else
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
      writeAuditLog(AUDIT_SYSCFG, false, 0, L"Access denied on modifying DCI retention policy [%u]", request.getFieldAsUInt32(VID_RETENTION_POLICY_ID));
   }
   sendMessage(response);
}

/**
 * Delete DCI retention policy
 */
void ClientSession::deleteRetentionPolicy(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   uint32_t policyId = request.getFieldAsUInt32(VID_RETENTION_POLICY_ID);
   if (m_systemAccessRights & SYSTEM_ACCESS_SERVER_CONFIG)
   {
      response.setField(VID_RCC, DeleteRetentionPolicy(policyId, this));
   }
   else
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
      writeAuditLog(AUDIT_SYSCFG, false, 0, L"Access denied on deleting DCI retention policy [%u]", policyId);
   }
   sendMessage(response);
}

/**
 * Get list of wireless stations registered on controller
 */
void ClientSession::getWirelessStations(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

	shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID), { OBJECT_NODE, OBJECT_ACCESSPOINT });
   if (object != nullptr)
   {
      if (object->checkAccessRights(m_userId, OBJECT_ACCESS_READ))
      {
         if (object->getObjectClass() == OBJECT_ACCESSPOINT)
         {
            if (static_cast<AccessPoint&>(*object).writeWsListToMessage(&response))
            {
               response.setField(VID_RCC, RCC_SUCCESS);
            }
            else
            {
               response.setField(VID_RCC, RCC_CONTROLLER_UNAVAILABLE);
            }
         }
         else if (object->getObjectClass() == OBJECT_NODE)
         {
            if (static_cast<Node&>(*object).isWirelessAccessPoint() || static_cast<Node&>(*object).isWirelessController())
            {
               static_cast<Node&>(*object).writeWsListToMessage(&response);
               response.setField(VID_RCC, RCC_SUCCESS);
            }
            else
            {
               response.setField(VID_RCC, RCC_INCOMPATIBLE_OPERATION);
            }
         }
         else
         {
            response.setField(VID_RCC, RCC_INCOMPATIBLE_OPERATION);
         }
      }
      else
      {
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
      }
   }
   else  // No object with given ID
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   sendMessage(response);
}

/**
 * Convert data collection error from DHCP information read to RCC
 */
static uint32_t RCCFromDhcpReadError(DataCollectionError e)
{
   switch(e)
   {
      case DCE_SUCCESS:
         return RCC_SUCCESS;
      case DCE_COMM_ERROR:
         return RCC_COMM_FAILURE;
      case DCE_NOT_SUPPORTED:
         return RCC_DCI_NOT_SUPPORTED;
      case DCE_NO_SUCH_INSTANCE:
         return RCC_NO_SUCH_INSTANCE;
      case DCE_ACCESS_DENIED:
         return RCC_ACCESS_DENIED;
      default:
         return RCC_AGENT_ERROR;
   }
}

/**
 * Find DHCP server node for DHCP information request. Sets RCC in response and returns nullptr on failure.
 */
shared_ptr<Node> ClientSession::findDhcpServerNode(const NXCPMessage& request, NXCPMessage *response)
{
   shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID), OBJECT_NODE);
   if (object == nullptr)
   {
      response->setField(VID_RCC, RCC_INVALID_OBJECT_ID);
      return shared_ptr<Node>();
   }
   if (!object->checkAccessRights(m_userId, OBJECT_ACCESS_READ))
   {
      response->setField(VID_RCC, RCC_ACCESS_DENIED);
      return shared_ptr<Node>();
   }
   if (!static_cast<Node&>(*object).isDHCPServer())
   {
      response->setField(VID_RCC, RCC_INCOMPATIBLE_OPERATION);
      return shared_ptr<Node>();
   }
   return static_pointer_cast<Node>(object);
}

/**
 * Get DHCP scopes from DHCP server node
 */
void ClientSession::getDhcpScopes(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   shared_ptr<Node> node = findDhcpServerNode(request, &response);
   if (node != nullptr)
   {
      ObjectArray<DhcpScopeInfo> scopes(0, 32, Ownership::True);
      uint32_t rcc = RCCFromDhcpReadError(node->getDhcpScopes(&scopes));
      if (rcc == RCC_SUCCESS)
      {
         uint32_t fieldId = VID_ELEMENT_LIST_BASE;
         for(int i = 0; i < scopes.size(); i++, fieldId += 20)
            scopes.get(i)->fillMessage(&response, fieldId);
         response.setField(VID_NUM_ELEMENTS, scopes.size());
      }
      response.setField(VID_RCC, rcc);
   }
   sendMessage(response);
}

/**
 * Get firmware platform registry (built-in platforms and platforms of imported advisory data)
 */
void ClientSession::getFirmwarePlatforms(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   StructArray<FirmwarePlatform> platforms = GetFirmwarePlatforms();
   uint32_t fieldId = VID_ELEMENT_LIST_BASE;
   for(int i = 0; i < platforms.size(); i++, fieldId += 10)
   {
      const FirmwarePlatform *p = platforms.get(i);
      response.setField(fieldId, p->id);
      response.setField(fieldId + 1, p->vendor);
      response.setField(fieldId + 2, p->name);
      response.setField(fieldId + 3, static_cast<int16_t>(p->scheme));
      response.setField(fieldId + 4, static_cast<int16_t>(p->configDialect));
   }
   response.setField(VID_NUM_ELEMENTS, static_cast<uint32_t>(platforms.size()));
   response.setField(VID_RCC, RCC_SUCCESS);
   sendMessage(response);
}

/**
 * Get DHCP leases from DHCP server node
 */
void ClientSession::getDhcpLeases(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   shared_ptr<Node> node = findDhcpServerNode(request, &response);
   if (node != nullptr)
   {
      // Leases from all scopes are requested by omitting scope ID; empty scope ID is passed on and rejected as non-existing scope
      wchar_t scopeId[256];
      const wchar_t *scopeFilter = nullptr;
      if (request.isFieldExist(VID_SCOPE_ID))
      {
         request.getFieldAsString(VID_SCOPE_ID, scopeId, 256);
         scopeFilter = scopeId;
      }
      ObjectArray<DhcpLeaseInfo> leases(0, 256, Ownership::True);
      uint32_t rcc = RCCFromDhcpReadError(node->getDhcpLeases(scopeFilter, &leases));
      if (rcc == RCC_SUCCESS)
      {
         uint32_t fieldId = VID_ELEMENT_LIST_BASE;
         for(int i = 0; i < leases.size(); i++, fieldId += 20)
            leases.get(i)->fillMessage(&response, fieldId);
         response.setField(VID_NUM_ELEMENTS, leases.size());
      }
      response.setField(VID_RCC, rcc);
   }
   sendMessage(response);
}

/**
 * Get list of configured DCI summary tables
 */
void ClientSession::getSummaryTables(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   response.setField(VID_RCC, GetSummaryTablesIntoMessage(&response, m_userId));
   sendMessage(response);
}

/**
 * Get details of DCI summary table
 */
void ClientSession::getSummaryTableDetails(const NXCPMessage& request)
{
   NXCPMessage msg(CMD_REQUEST_COMPLETED, request.getId());

	if (m_systemAccessRights & SYSTEM_ACCESS_MANAGE_SUMMARY_TBLS)
	{
      uint32_t id = request.getFieldAsUInt32(VID_SUMMARY_TABLE_ID);
      DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
      DB_STATEMENT hStmt = DBPrepare(hdb, L"SELECT menu_path,title,node_filter,flags,columns,guid,table_dci_name FROM dci_summary_tables WHERE id=?");
      if (hStmt != nullptr)
      {
         DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, id);
         DB_RESULT hResult = DBSelectPrepared(hStmt);
         if (hResult != nullptr)
         {
            if (DBGetNumRows(hResult) > 0)
            {
               TCHAR buffer[256];
               msg.setField(VID_SUMMARY_TABLE_ID, id);
               msg.setField(VID_MENU_PATH, DBGetField(hResult, 0, 0, buffer, 256));
               msg.setField(VID_TITLE, DBGetField(hResult, 0, 1, buffer, 256));
               TCHAR *tmp = DBGetField(hResult, 0, 2, nullptr, 0);
               if (tmp != nullptr)
               {
                  msg.setField(VID_FILTER, tmp);
                  free(tmp);
               }
               msg.setField(VID_FLAGS, DBGetFieldULong(hResult, 0, 3));
               tmp = DBGetField(hResult, 0, 4, nullptr, 0);
               if (tmp != nullptr)
               {
                  msg.setField(VID_COLUMNS, tmp);
                  free(tmp);
               }
               uuid guid = DBGetFieldGUID(hResult, 0, 5);
               msg.setField(VID_GUID, guid);
               msg.setField(VID_DCI_NAME, DBGetField(hResult, 0, 6, buffer, 256));

               IntegerArray<uint32_t> acl;
               GetSummaryTableACL(id, &acl);
               msg.setFieldFromInt32Array(VID_ACL, acl);
            }
            else
            {
               msg.setField(VID_RCC, RCC_INVALID_SUMMARY_TABLE_ID);
            }
            DBFreeResult(hResult);
         }
         else
         {
            msg.setField(VID_RCC, RCC_DB_FAILURE);
         }
         DBFreeStatement(hStmt);
      }
      else
      {
         msg.setField(VID_RCC, RCC_DB_FAILURE);
      }
      DBConnectionPoolReleaseConnection(hdb);
	}
	else
	{
		msg.setField(VID_RCC, RCC_ACCESS_DENIED);
	}

   // Send response
   sendMessage(&msg);
}

/**
 * Modify DCI summary table
 */
void ClientSession::modifySummaryTable(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   if (m_systemAccessRights & SYSTEM_ACCESS_MANAGE_SUMMARY_TBLS)
   {
      uint32_t id;
      uint32_t rcc = ModifySummaryTable(request, &id);
      response.setField(VID_RCC, rcc);
      response.setField(VID_SUMMARY_TABLE_ID, id);
      if (rcc == RCC_SUCCESS)
         writeAuditLog(AUDIT_SYSCFG, true, 0, _T("DCI summary table [%u] updated"), id);
   }
   else
   {
      writeAuditLog(AUDIT_SYSCFG, false, 0, _T("Access denied on updating DCI summary table [%u]"), request.getFieldAsUInt32(VID_SUMMARY_TABLE_ID));
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }

   sendMessage(response);
}

/**
 * Delete DCI summary table
 */
void ClientSession::deleteSummaryTable(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   uint32_t tableId = request.getFieldAsUInt32(VID_SUMMARY_TABLE_ID);
   if (m_systemAccessRights & SYSTEM_ACCESS_MANAGE_SUMMARY_TBLS)
   {
      uint32_t rcc = DeleteSummaryTable(tableId);
      response.setField(VID_RCC, rcc);
      if (rcc == RCC_SUCCESS)
         writeAuditLog(AUDIT_SYSCFG, true, 0, _T("DCI summary table [%u] deleted"), tableId);
   }
   else
   {
      writeAuditLog(AUDIT_SYSCFG, false, 0, _T("Access denied on deleting DCI summary table [%u]"), tableId);
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }

   sendMessage(response);
}

/**
 * Query DCI summary table
 */
void ClientSession::querySummaryTable(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   uint32_t rcc;
   Table *result = QuerySummaryTable(request.getFieldAsUInt32(VID_SUMMARY_TABLE_ID), nullptr,
         request.getFieldAsUInt32(VID_OBJECT_ID), m_userId, &rcc);
   if (result != nullptr)
   {
      debugPrintf(6, _T("querySummaryTable: %d rows in resulting table"), result->getNumRows());
      response.setField(VID_RCC, RCC_SUCCESS);
      result->fillMessage(&response, 0, -1);
      delete result;
   }
   else
   {
      response.setField(VID_RCC, rcc);
   }

   sendMessage(response);
}

/**
 * Query ad hoc DCI summary table
 */
void ClientSession::queryAdHocSummaryTable(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   SummaryTable tableDefinition(request);
   uint32_t rcc;
   Table *result = QuerySummaryTable(0, &tableDefinition, request.getFieldAsUInt32(VID_OBJECT_ID), m_userId, &rcc);
   if (result != nullptr)
   {
      debugPrintf(6, _T("queryAdHocSummaryTable: %d rows in resulting table"), result->getNumRows());
      response.setField(VID_RCC, RCC_SUCCESS);
      result->fillMessage(&response, 0, -1);
      delete result;
   }
   else
   {
      response.setField(VID_RCC, rcc);
   }

   sendMessage(response);
}

/**
 * Forward event to Reporting Server
 */
void ClientSession::forwardToReportingServer(NXCPMessage *request)
{
   NXCPMessage *msg = nullptr;

   if (checkSystemAccessRights(SYSTEM_ACCESS_REPORTING_SERVER))
   {
      TCHAR buffer[256];
	   debugPrintf(7, _T("RS: Forwarding message %s"), NXCPMessageCodeName(request->getCode(), buffer));

      request->setField(VID_USER_ID, m_userId);
	   request->setField(VID_USER_NAME, m_loginName);
	   msg = ForwardMessageToReportingServer(request, this);
	   if (msg == nullptr)
	   {
		  msg = new NXCPMessage();
		  msg->setCode(CMD_REQUEST_COMPLETED);
		  msg->setId(request->getId());
		  msg->setField(VID_RCC, RCC_COMM_FAILURE);
	   }
   }
   else
   {
	   writeAuditLog(AUDIT_SECURITY, false, 0, _T("Reporting server access denied"));
	   msg = new NXCPMessage();
	   msg->setCode(CMD_REQUEST_COMPLETED);
	   msg->setId(request->getId());
	   msg->setField(VID_RCC, RCC_ACCESS_DENIED);
   }

   sendMessage(msg);
   delete msg;
}

/**
 * Get address map for a subnet
 */
void ClientSession::getSubnetAddressMap(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   // Get node id and check object class and access rights
   shared_ptr<NetObj> subnet = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID), OBJECT_SUBNET);
   if (subnet != nullptr)
   {
      if (subnet->checkAccessRights(m_userId, OBJECT_ACCESS_READ))
      {
         int length;
         UINT32 *map = static_cast<Subnet&>(*subnet).buildAddressMap(&length);
			if (map != nullptr)
			{
				response.setField(VID_RCC, RCC_SUCCESS);
            response.setFieldFromInt32Array(VID_ADDRESS_MAP, (UINT32)length, map);
            MemFree(map);
			}
			else
			{
				response.setField(VID_RCC, RCC_INTERNAL_ERROR);
			}
      }
      else
      {
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
      }
   }
   else  // No object with given ID
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   sendMessage(response);
}

/**
 * Get effective rights for object
 */
void ClientSession::getEffectiveRights(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID));
   if (object != nullptr)
   {
      uint32_t targetUserId = request.getFieldAsUInt32(VID_USER_ID);

      // If user specified is same as current, return current user's rights
      if (targetUserId == m_userId)
      {
         response.setField(VID_EFFECTIVE_RIGHTS, object->getUserRights(m_userId));
         response.setField(VID_RCC, RCC_SUCCESS);
      }
      // Require OBJECT_ACCESS_ACL to query other users' rights
      else if (object->checkAccessRights(m_userId, OBJECT_ACCESS_ACL))
      {
         response.setField(VID_EFFECTIVE_RIGHTS, object->getUserRights(targetUserId));
         response.setField(VID_RCC, RCC_SUCCESS);
      }
      else
      {
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
      }
   }
   else  // No object with given ID
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   sendMessage(response);
}

/**
 * Get status explanation for an object
 */
void ClientSession::getStatusExplanation(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID));
   if (object != nullptr)
   {
      if (object->checkAccessRights(m_userId, OBJECT_ACCESS_READ))
      {
         json_t *json = object->buildStatusExplanation();
         char *jsonString = json_dumps(json, JSON_INDENT(2));
         response.setFieldFromUtf8String(VID_VALUE, jsonString);
         MemFree(jsonString);
         json_decref(json);
         response.setField(VID_RCC, RCC_SUCCESS);
      }
      else
      {
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   sendMessage(response);
}

/**
 * File manager control calls
 */
void ClientSession::fileManagerControl(NXCPMessage *request)
{
   NXCPMessage msg(CMD_REQUEST_COMPLETED, request->getId());
   NXCPMessage *response = nullptr, *responseMessage = &msg;
   uint32_t rcc = RCC_INTERNAL_ERROR;

   TCHAR fileName[MAX_PATH];
   request->getFieldAsString(VID_FILE_NAME, fileName, MAX_PATH);
   uint32_t objectId = request->getFieldAsUInt32(VID_OBJECT_ID);
   shared_ptr<NetObj> object = FindObjectById(objectId);
	if (object != nullptr)
	{
	   if (object->checkAccessRights(m_userId, OBJECT_ACCESS_MANAGE_FILES) ||
          ((request->getCode() == CMD_GET_FOLDER_CONTENT || request->getCode() == CMD_GET_FOLDER_SIZE) && object->checkAccessRights(m_userId, OBJECT_ACCESS_READ)) ||
          (request->getCode() == CMD_FILEMGR_GET_FILE_FINGERPRINT && object->checkAccessRights(m_userId, OBJECT_ACCESS_DOWNLOAD)))
		{
		   if (object->getObjectClass() == OBJECT_NODE)
		   {
            shared_ptr<AgentConnectionEx> conn = static_cast<Node&>(*object).createAgentConnection();
            if (conn != nullptr)
            {
               request->setId(conn->generateRequestId());
               request->setProtocolVersion(conn->getProtocolVersion());
               if ((request->getCode() == CMD_GET_FOLDER_CONTENT) && request->getFieldAsBoolean(VID_ALLOW_MULTIPART))
               {
                  debugPrintf(5, _T("Processing multipart agent folder content request"));
                  if (conn->sendMessage(request))
                  {
                     while(true)
                     {
                        response = conn->waitForMessage(CMD_REQUEST_COMPLETED, request->getId(), g_agentCommandTimeout);
                        // old agent versions do not support multipart messages for folder content
                        // and will return single request completion message without VID_ALLOW_MULTIPART set
                        if ((response == nullptr) || !response->getFieldAsBoolean(VID_ALLOW_MULTIPART))
                        {
                           if (response != nullptr)
                              debugPrintf(5, _T("Received agent response without multipart flag set"));
                           break;
                        }
                        response->setId(msg.getId());
                        response->setProtocolVersion(NXCP_VERSION);
                        sendMessage(response);
                        if (response->isEndOfSequence())
                        {
                           delete response;
                           response = conn->waitForMessage(CMD_REQUEST_COMPLETED, request->getId(), g_agentCommandTimeout);
                           break;
                        }
                        delete response;
                     }
                  }
                  else
                  {
                     response = new NXCPMessage();
                     response->setField(VID_RCC, ERR_CONNECTION_BROKEN);
                  }
               }
               else
               {
                  response = conn->customRequest(request);
               }

               if (response != nullptr)
               {
                  rcc = response->getFieldAsUInt32(VID_RCC);
                  if (rcc == ERR_SUCCESS)
                  {
                     response->setId(msg.getId());
                     response->setCode(CMD_REQUEST_COMPLETED);
                     response->setProtocolVersion(NXCP_VERSION);
                     responseMessage = response;

                     // Add line in audit log
                     switch(request->getCode())
                     {
                        case CMD_GET_FOLDER_SIZE:
                           writeAuditLog(AUDIT_OBJECTS, true, objectId, _T("Get size of directory \"%s\" on node %s"), fileName, object->getName());
                           break;
                        case CMD_GET_FOLDER_CONTENT:
                           writeAuditLog(AUDIT_OBJECTS, true, objectId, _T("Get content of directory \"%s\" on node %s"), fileName, object->getName());
                           break;
                        case CMD_FILEMGR_DELETE_FILE:
                           writeAuditLog(AUDIT_OBJECTS, true, objectId, _T("Delete file \"%s\" on node %s"), fileName, object->getName());
                           break;
                        case CMD_FILEMGR_RENAME_FILE:
                        {
                           TCHAR newFileName[MAX_PATH];
                           request->getFieldAsString(VID_NEW_FILE_NAME, newFileName, MAX_PATH);
                           writeAuditLog(AUDIT_OBJECTS, true, objectId,
                                         _T("Rename file \"%s\" to \"%s\" on node %s"), fileName, newFileName, object->getName());
                           break;
                        }
                        case CMD_FILEMGR_MOVE_FILE:
                        {
                           TCHAR newFileName[MAX_PATH];
                           request->getFieldAsString(VID_NEW_FILE_NAME, newFileName, MAX_PATH);
                           writeAuditLog(AUDIT_OBJECTS, true, objectId,
                                         _T("Move file \"%s\" to \"%s\" on node %s"), fileName, newFileName, object->getName());
                           break;
                        }
                        case CMD_FILEMGR_CREATE_FOLDER:
                        {
                           TCHAR newFileName[MAX_PATH];
                           request->getFieldAsString(VID_NEW_FILE_NAME, newFileName, MAX_PATH);
                           writeAuditLog(AUDIT_OBJECTS, true, objectId, _T("Create directory \"%s\" on node %s"), fileName, object->getName());
                           break;
                        }
                        case CMD_FILEMGR_COPY_FILE:
                        {
                           TCHAR newFileName[MAX_PATH];
                           request->getFieldAsString(VID_NEW_FILE_NAME, newFileName, MAX_PATH);
                           writeAuditLog(AUDIT_OBJECTS, true, objectId,
                                         _T("Copy file \"%s\" to \"%s\" on node %s"), fileName, newFileName, object->getName());
                           break;
                        }
                        case CMD_FILEMGR_GET_FILE_FINGERPRINT:
                        {
                           writeAuditLog(AUDIT_OBJECTS, true, objectId, _T("Get fingerprint for file \"%s\" on node %s"), fileName, object->getName());
                           break;
                        }
                     }
                  }
                  else
                  {
                     debugPrintf(6, _T("ClientSession::getAgentFolderContent: Error on agent: %d (%s)"), rcc, AgentErrorCodeToText(rcc));
                     rcc = AgentErrorToRCC(rcc);
                     msg.setField(VID_RCC, rcc);
                  }
               }
               else
               {
                  msg.setField(VID_RCC, RCC_TIMEOUT);
               }
            }
            else
            {
               msg.setField(VID_RCC, RCC_NO_CONNECTION_TO_AGENT);
            }
			}
			else
			{
				msg.setField(VID_RCC, RCC_INCOMPATIBLE_OPERATION);
			}
		}
		else
		{
			msg.setField(VID_RCC, RCC_ACCESS_DENIED);
		}
	}
	else
	{
		msg.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
	}

	if (rcc == RCC_ACCESS_DENIED)
	{
      TCHAR newFileName[MAX_PATH];
      switch(request->getCode())
      {
         case CMD_GET_FOLDER_SIZE:
            writeAuditLog(AUDIT_OBJECTS, false, objectId, _T("Access denied on reading size of directory \"%s\" on node %s"),
                     fileName, object->getName());
            break;
         case CMD_GET_FOLDER_CONTENT:
            writeAuditLog(AUDIT_OBJECTS, false, objectId, _T("Access denied on reading content of directory \"%s\" on node %s"),
                     fileName, object->getName());
            break;
         case CMD_FILEMGR_CREATE_FOLDER:
            writeAuditLog(AUDIT_OBJECTS, false, objectId, _T("Access denied on create directory \"%s\" on node %s"), fileName,
                     object->getName());
            break;
         case CMD_FILEMGR_DELETE_FILE:
            writeAuditLog(AUDIT_OBJECTS, false, objectId, _T("Access denied on delete file \"%s\" on node %s"), fileName,
                     object->getName());
            break;
         case CMD_FILEMGR_RENAME_FILE:
            request->getFieldAsString(VID_NEW_FILE_NAME, newFileName, MAX_PATH);
            writeAuditLog(AUDIT_OBJECTS, false, objectId, _T("Access denied on rename file \"%s\" to \"%s\" on node %s"), fileName,
                     newFileName, object->getName());
            break;
         case CMD_FILEMGR_MOVE_FILE:
            request->getFieldAsString(VID_NEW_FILE_NAME, newFileName, MAX_PATH);
            writeAuditLog(AUDIT_OBJECTS, false, objectId, _T("Access denied on move file \"%s\" to \"%s\" on node %s"), fileName,
                     newFileName, object->getName());
            break;
         case CMD_FILEMGR_COPY_FILE:
            request->getFieldAsString(VID_NEW_FILE_NAME, newFileName, MAX_PATH);
            writeAuditLog(AUDIT_OBJECTS, false, objectId, _T("Access denied on copy file \"%s\" to \"%s\" on node %s"), fileName,
                     newFileName, object->getName());
            break;
      }
	}

   sendMessage(responseMessage);
   delete response;
}

/**
 * Upload file provided by user directly to agent
 */
void ClientSession::uploadUserFileToAgent(NXCPMessage *request)
{
   NXCPMessage msg(CMD_REQUEST_COMPLETED, request->getId());
   NXCPMessage *response = nullptr, *responseMessage = &msg;
	uint32_t rcc = RCC_INTERNAL_ERROR;

   TCHAR fileName[MAX_PATH];
   request->getFieldAsString(VID_FILE_NAME, fileName, MAX_PATH);
   uint32_t objectId = request->getFieldAsUInt32(VID_OBJECT_ID);
	shared_ptr<NetObj> object = FindObjectById(objectId);
	if (object != nullptr)
	{
		if (object->checkAccessRights(m_userId, OBJECT_ACCESS_UPLOAD))
		{
			if (object->getObjectClass() == OBJECT_NODE)
			{
            shared_ptr<AgentConnectionEx> conn = static_cast<Node&>(*object).createAgentConnection();
            if (conn != nullptr)
            {
               request->setField(VID_ALLOW_PATH_EXPANSION, false);   // explicitly disable path expansion
               request->setProtocolVersion(conn->getProtocolVersion());

               conn->sendMessage(request);
               response = conn->waitForMessage(CMD_REQUEST_COMPLETED, request->getId(), 10000);
               if (response != nullptr)
               {
                  rcc = response->getFieldAsUInt32(VID_RCC);
                  if (rcc == ERR_SUCCESS)
                  {
                     writeAuditLog(AUDIT_OBJECTS, true, objectId, _T("Started direct upload of file \"%s\" to node %s"), fileName, object->getName());
                     response->setCode(CMD_REQUEST_COMPLETED);
                     response->setField(VID_ENABLE_COMPRESSION, conn->isCompressionAllowed());
                     response->setField(VID_REPORT_PROGRESS, true);    // Indicate that server will report transfer progress to client
                     responseMessage = response;
                     m_agentFileTransfers.put(request->getId(), make_shared<AgentFileTransfer>(m_id, request->getId(), conn, request->getFieldAsBoolean(VID_REPORT_PROGRESS)));
                  }
                  else if (rcc == ERR_FILE_APPEND_POSSIBLE)
                  {
                     response->setCode(CMD_REQUEST_COMPLETED);
                     response->setField(VID_ENABLE_COMPRESSION, conn->isCompressionAllowed());
                     response->setField(VID_RCC, RCC_FILE_APPEND_POSSIBLE);
                     responseMessage = response;
                  }
                  else
                  {
                     msg.setField(VID_RCC, AgentErrorToRCC(rcc));
                     debugPrintf(6, _T("ClientSession::getAgentFolderContent: Error on agent: %d"), rcc);
                  }
               }
               else
               {
                  msg.setField(VID_RCC, RCC_TIMEOUT);
               }
            }
            else
            {
               msg.setField(VID_RCC, RCC_NO_CONNECTION_TO_AGENT);
            }
			}
			else
			{
				msg.setField(VID_RCC, RCC_INCOMPATIBLE_OPERATION);
			}
		}
		else
		{
			msg.setField(VID_RCC, RCC_ACCESS_DENIED);
		}
	}
	else
	{
		msg.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
	}

	if (rcc == RCC_ACCESS_DENIED)
	{
      writeAuditLog(AUDIT_OBJECTS, false, objectId, _T("Access denied for direct upload of file \"%s\" to node %s"), fileName, object->getName());
	}

   sendMessage(responseMessage);
   if (response != nullptr)
      delete response;
}

/**
 * Get switch forwarding database
 */
void ClientSession::getSwitchForwardingDatabase(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   // Get node id and check object class and access rights
   shared_ptr<NetObj> node = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID), OBJECT_NODE);
   if (node != nullptr)
   {
      if (node->checkAccessRights(m_userId, OBJECT_ACCESS_READ))
      {
         shared_ptr<ForwardingDatabase> fdb = static_cast<Node&>(*node).getSwitchForwardingDatabase();
         if (fdb != nullptr)
         {
            response.setField(VID_RCC, RCC_SUCCESS);
            fdb->fillMessage(&response);
         }
         else
         {
            response.setField(VID_RCC, RCC_NO_FDB);
         }
      }
      else
      {
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
         writeAuditLog(AUDIT_OBJECTS, false, node->getId(), _T("Access denied on reading FDB"));
      }
   }
   else  // No object with given ID
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   // Send response
   sendMessage(&response);
}

/**
 * Get link layer neighbor records of a node
 */
void ClientSession::getLinkLayerNeighbors(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   shared_ptr<NetObj> node = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID), OBJECT_NODE);
   if (node != nullptr)
   {
      if (node->checkAccessRights(m_userId, OBJECT_ACCESS_READ))
      {
         shared_ptr<LinkLayerNeighbors> nbs = static_cast<Node&>(*node).getLinkLayerNeighbors();
         if (nbs != nullptr)
         {
            response.setField(VID_RCC, RCC_SUCCESS);
            nbs->fillMessage(&response, static_cast<Node&>(*node));
         }
         else
         {
            response.setField(VID_RCC, RCC_NO_L2_TOPOLOGY_SUPPORT);
         }
      }
      else
      {
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
         writeAuditLog(AUDIT_OBJECTS, false, node->getId(), L"Access denied on reading link layer neighbors");
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   sendMessage(response);
}

/**
 * Get routing table
 */
void ClientSession::getRoutingTable(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   // Get node id and check object class and access rights
   shared_ptr<NetObj> node = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID), OBJECT_NODE);
   if (node != nullptr)
   {
      if (node->checkAccessRights(m_userId, OBJECT_ACCESS_READ))
      {
         shared_ptr<RoutingTable> rt = static_cast<Node&>(*node).getRoutingTable();
         if (rt != nullptr)
         {
            response.setField(VID_RCC, RCC_SUCCESS);
            response.setField(VID_NUM_ELEMENTS, rt->size());
            uint32_t id = VID_ELEMENT_LIST_BASE;
            for(int i = 0; i < rt->size(); i++)
            {
               const ROUTE *route = rt->get(i);
               response.setField(id++, route->destination);
               response.setField(id++, route->nextHop);
               response.setField(id++, route->ifIndex);
               response.setField(id++, route->routeType);
               response.setField(id++, route->metric);
               response.setField(id++, route->protocol);
               shared_ptr<Interface> iface = static_cast<Node&>(*node).findInterfaceByIndex(route->ifIndex);
               if (iface != nullptr)
               {
                  response.setField(id++, iface->getName());
               }
               else if (route->ifIndex != 0)
               {
                  wchar_t buffer[32];
                  _sntprintf(buffer, 32, L"[%u]", route->ifIndex);
                  response.setField(id++, buffer);
               }
               else
               {
                  response.setField(id++, L"");
               }
               id += 3;
            }
         }
         else
         {
            response.setField(VID_RCC, RCC_NO_ROUTING_TABLE);
         }
      }
      else
      {
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
         WriteAuditLog(AUDIT_OBJECTS, FALSE, m_userId, m_workstation, m_id, node->getId(), L"Access denied on reading routing table");
      }
   }
   else  // No object with given ID
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   sendMessage(response);
}

/**
 * Get ARP cache
 */
void ClientSession::getArpCache(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   // Get node id and check object class and access rights
   shared_ptr<NetObj> node = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID), OBJECT_NODE);
   if (node != nullptr)
   {
      if (node->checkAccessRights(m_userId, OBJECT_ACCESS_READ))
      {
         shared_ptr<ArpCache> arpCache = static_cast<Node&>(*node).getArpCache(request.getFieldAsBoolean(VID_FORCE_RELOAD));
         if (arpCache != nullptr)
         {
            response.setField(VID_RCC, RCC_SUCCESS);

            int size = arpCache->size();
            response.setField(VID_NUM_ELEMENTS, size);
            uint32_t fieldId = VID_ELEMENT_LIST_BASE;
            for(int i = 0; i < size; i++)
            {
               const ArpEntry *e = arpCache->get(i);
               response.setField(fieldId++, e->ipAddr);
               response.setField(fieldId++, e->macAddr);
               response.setField(fieldId++, e->ifIndex);

               shared_ptr<Interface> iface = static_cast<Node&>(*node).findInterfaceByIndex(e->ifIndex);
               response.setField(fieldId++, (iface != nullptr) ? iface->getName() : _T(""));

               shared_ptr<Node> remoteNode = FindNodeByIP(static_cast<Node&>(*node).getZoneUIN(), e->ipAddr);
               if ((remoteNode != nullptr) && remoteNode->checkAccessRights(m_userId, OBJECT_ACCESS_READ))
               {
                  response.setField(fieldId++, remoteNode->getId());
                  response.setField(fieldId++, remoteNode->getName());
               }
               else
               {
                  response.setField(fieldId++, 0);
                  response.setField(fieldId++, _T(""));
               }

               fieldId += 4;
            }
         }
         else
         {
            response.setField(VID_RCC, RCC_NO_ARP_CACHE);
         }
      }
      else
      {
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
         WriteAuditLog(AUDIT_OBJECTS, FALSE, m_userId, m_workstation, m_id, node->getId(), _T("Access denied on reading routing table"));
      }
   }
   else  // No object with given ID
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   sendMessage(response);
}

/**
 * Get location history for object
 */
void ClientSession::getLocationHistory(const NXCPMessage& request)
{
   NXCPMessage msg(CMD_REQUEST_COMPLETED, request.getId());

   // Get node id and check object class and access rights
   shared_ptr<NetObj> device = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID), OBJECT_MOBILEDEVICE);
   if (device != nullptr)
   {
      if (device->checkAccessRights(m_userId, OBJECT_ACCESS_READ))
      {
         DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
         TCHAR query[256];
         _sntprintf(query, 255, _T("SELECT latitude,longitude,accuracy,start_timestamp,end_timestamp FROM gps_history_%d")
                                             _T(" WHERE start_timestamp<? AND end_timestamp>?"), request.getFieldAsUInt32(VID_OBJECT_ID));

         DB_STATEMENT hStmt = DBPrepare(hdb, query);
         if (hStmt != nullptr)
         {
            DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, (INT64)request.getFieldAsTime(VID_TIME_TO));
            DBBind(hStmt, 2, DB_SQLTYPE_INTEGER, (INT64)request.getFieldAsTime(VID_TIME_FROM));
            DB_RESULT hResult = DBSelectPrepared(hStmt);
            if (hResult != nullptr)
            {
               int base = VID_LOC_LIST_BASE;
               TCHAR buffer[32];
               msg.setField(VID_NUM_RECORDS, (UINT32)DBGetNumRows(hResult));
               for(int i = 0; i < DBGetNumRows(hResult); i++, base+=10)
               {
                  msg.setField(base, DBGetField(hResult, i, 0, buffer, 32));
                  msg.setField(base+1, DBGetField(hResult, i, 1, buffer, 32));
                  msg.setField(base+2, DBGetFieldULong(hResult, i, 2));
                  msg.setField(base+3, DBGetFieldULong(hResult, i, 3));
                  msg.setField(base+4, DBGetFieldULong(hResult, i, 4));
               }
               DBFreeResult(hResult);
            }
            else
            {
               msg.setField(VID_RCC, RCC_DB_FAILURE);
            }
            DBFreeStatement(hStmt);
         }
         else
         {
            msg.setField(VID_RCC, RCC_DB_FAILURE);
         }
         DBConnectionPoolReleaseConnection(hdb);
      }
      else
      {
         msg.setField(VID_RCC, RCC_ACCESS_DENIED);
         WriteAuditLog(AUDIT_OBJECTS, FALSE, m_userId, m_workstation, m_id, device->getId(), _T("Access denied on reading routing table"));
      }
   }
   else  // No object with given ID
   {
      msg.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   // Send response
   sendMessage(&msg);
}

/**
 * Get screenshot of object
 */
void ClientSession::getScreenshot(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   TCHAR sessionName[256] = _T("");
   request.getFieldAsString(VID_NAME, sessionName, 256);
   if (sessionName[0] == 0)
      _tcscpy(sessionName, _T("Console"));

   uint32_t objectId = request.getFieldAsUInt32(VID_NODE_ID);
	shared_ptr<NetObj> object = FindObjectById(objectId);
	if (object != nullptr)
	{
		if (object->checkAccessRights(m_userId, OBJECT_ACCESS_SCREENSHOT))
		{
			if (object->getObjectClass() == OBJECT_NODE)
			{
            shared_ptr<AgentConnectionEx> conn = static_cast<Node&>(*object).createAgentConnection();
            if (conn != nullptr)
            {
               // Screenshot transfer can take significant amount of time on slow links
               conn->setCommandTimeout(60000);

               BYTE *data = nullptr;
               size_t size;
               uint32_t rc = conn->takeScreenshot(sessionName, &data, &size);
               if (rc == ERR_SUCCESS)
               {
                  // Avoid writing screenshot audit records for same object too fast
                  if ((m_lastScreenshotObject != objectId) || (time(nullptr) - m_lastScreenshotTime > 3600))
                  {
                     writeAuditLog(AUDIT_OBJECTS, true, objectId, _T("Screenshot taken for session \"%s\""), sessionName);
                     m_lastScreenshotObject = objectId;
                     m_lastScreenshotTime = time(nullptr);
                  }
                  response.setField(VID_RCC, RCC_SUCCESS);
                  response.setField(VID_FILE_DATA, data, size);
               }
               else
               {
                  response.setField(VID_RCC, AgentErrorToRCC(rc));
               }
               MemFree(data);
            }
            else
            {
               response.setField(VID_RCC, RCC_NO_CONNECTION_TO_AGENT);
            }
			}
			else
			{
				response.setField(VID_RCC, RCC_INCOMPATIBLE_OPERATION);
			}
		}
		else
		{
		   writeAuditLog(AUDIT_OBJECTS, false, objectId, _T("Access denied on screenshot for session \"%s\""), sessionName);
			response.setField(VID_RCC, RCC_ACCESS_DENIED);
		}
	}
	else
	{
		response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
	}

   sendMessage(response);
}

/**
 * Clean configuration and collected data of DCIs on agent
 */
void ClientSession::cleanAgentDciConfiguration(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   uint32_t objectId = request.getFieldAsUInt32(VID_NODE_ID);
	shared_ptr<NetObj> object = FindObjectById(objectId);
	if (object != nullptr)
	{
      if (object->checkAccessRights(m_userId, OBJECT_ACCESS_CONTROL))
		{
			if (object->getObjectClass() == OBJECT_NODE)
			{
            shared_ptr<AgentConnectionEx> conn = static_cast<Node&>(*object).createAgentConnection();
            if (conn != nullptr)
            {
               static_cast<Node&>(*object).clearDataCollectionConfigFromAgent(conn.get());
               response.setField(VID_RCC, RCC_SUCCESS);
            }
            else
            {
               response.setField(VID_RCC, RCC_NO_CONNECTION_TO_AGENT);
            }
			}
			else
			{
				response.setField(VID_RCC, RCC_INCOMPATIBLE_OPERATION);
			}
		}
		else
		{
			response.setField(VID_RCC, RCC_ACCESS_DENIED);
		}
	}
	else
	{
      response.setField(VID_RCC, RCC_INVALID_ARGUMENT);
	}

   sendMessage(response);
}

/**
 * Triggers offline DCI configuration synchronization with node
 */
void ClientSession::resyncAgentDciConfiguration(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   uint32_t objectId = request.getFieldAsUInt32(VID_NODE_ID);
	shared_ptr<NetObj> node = FindObjectById(objectId);
   if (node != nullptr)
	{
      if (node->checkAccessRights(m_userId, OBJECT_ACCESS_CONTROL))
		{
			if (node->getObjectClass() == OBJECT_NODE)
			{
			   static_cast<Node&>(*node).scheduleDataCollectionSyncWithAgent();
				response.setField(VID_RCC, RCC_SUCCESS);
			}
			else
			{
				response.setField(VID_RCC, RCC_INCOMPATIBLE_OPERATION);
			}
		}
		else
		{
			response.setField(VID_RCC, RCC_ACCESS_DENIED);
		}
	}
	else
	{
      response.setField(VID_RCC, RCC_INVALID_ARGUMENT);
	}

   sendMessage(response);
}

/**
 * List all possible Schedule ID's
 */
void ClientSession::getSchedulerTaskHandlers(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   GetSchedulerTaskHandlers(&response, m_systemAccessRights);
   response.setField(VID_RCC, RCC_SUCCESS);
   sendMessage(response);
}

/**
 * List all existing schedules
 */
void ClientSession::getScheduledTasks(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   GetScheduledTasks(&response, m_userId, m_systemAccessRights);
   response.setField(VID_RCC, RCC_SUCCESS);
   sendMessage(response);
}

/**
 * Build scheduled task description for audit log from task handler ID and object ID
 */
static StringBuffer ScheduledTaskAuditDescription(const wchar_t *taskHandlerId, uint32_t objectId)
{
   StringBuffer description(L"with handler ");
   description.append(CHECK_NULL_EX(taskHandlerId));
   if (objectId != 0)
   {
      shared_ptr<NetObj> object = FindObjectById(objectId);
      description.append(L" for object ");
      description.append((object != nullptr) ? object->getName() : L"<unknown>");
      description.append(L" [");
      description.append(objectId);
      description.append(L"]");
   }
   return description;
}

/**
 * Build scheduled task description for audit log from create/update request
 */
static StringBuffer ScheduledTaskAuditDescription(const NXCPMessage& request)
{
   wchar_t taskHandlerId[256];
   request.getFieldAsString(VID_TASK_HANDLER, taskHandlerId, 256);
   StringBuffer description = ScheduledTaskAuditDescription(taskHandlerId, request.getFieldAsUInt32(VID_OBJECT_ID));
   if (request.isFieldExist(VID_SCHEDULE))
   {
      description.append(L" (schedule \"");
      description.appendPreallocated(request.getFieldAsString(VID_SCHEDULE));
      description.append(L"\")");
   }
   else
   {
      wchar_t timeText[64];
      description.append(L" (execution time ");
      description.append(FormatTimestamp(request.getFieldAsTime(VID_EXECUTION_TIME), timeText));
      description.append(L")");
   }
   return description;
}

/**
 * Add new schedule
 */
void ClientSession::addScheduledTask(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   uint32_t result = CreateScheduledTaskFromMsg(request, m_userId, m_systemAccessRights);
   if (result == RCC_SUCCESS)
      writeAuditLog(AUDIT_SYSCFG, true, request.getFieldAsUInt32(VID_OBJECT_ID), L"Created scheduled task %s", ScheduledTaskAuditDescription(request).cstr());
   else if (result == RCC_ACCESS_DENIED)
      writeAuditLog(AUDIT_SYSCFG, false, request.getFieldAsUInt32(VID_OBJECT_ID), L"Access denied on creating scheduled task %s", ScheduledTaskAuditDescription(request).cstr());
   response.setField(VID_RCC, result);
   sendMessage(response);
}

/**
 * Update existing schedule
 */
void ClientSession::updateScheduledTask(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   uint32_t result = UpdateScheduledTaskFromMsg(request, m_userId, m_systemAccessRights);
   if (result == RCC_SUCCESS)
      writeAuditLog(AUDIT_SYSCFG, true, request.getFieldAsUInt32(VID_OBJECT_ID), L"Updated scheduled task [" UINT64_FMT L"] %s",
            request.getFieldAsUInt64(VID_SCHEDULED_TASK_ID), ScheduledTaskAuditDescription(request).cstr());
   else if (result == RCC_ACCESS_DENIED)
      writeAuditLog(AUDIT_SYSCFG, false, request.getFieldAsUInt32(VID_OBJECT_ID), L"Access denied on updating scheduled task [" UINT64_FMT L"] %s",
            request.getFieldAsUInt64(VID_SCHEDULED_TASK_ID), ScheduledTaskAuditDescription(request).cstr());
   response.setField(VID_RCC, result);
   sendMessage(response);
}

/**
 * Remove/delete schedule
 */
void ClientSession::removeScheduledTask(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   uint64_t taskId = request.getFieldAsUInt64(VID_SCHEDULED_TASK_ID);
   SharedString taskHandlerId;
   uint32_t objectId = 0;
   uint32_t result = DeleteScheduledTask(taskId, m_userId, m_systemAccessRights, &taskHandlerId, &objectId);
   if (result == RCC_SUCCESS)
      writeAuditLog(AUDIT_SYSCFG, true, objectId, L"Deleted scheduled task [" UINT64_FMT L"] %s", taskId, ScheduledTaskAuditDescription(taskHandlerId, objectId).cstr());
   else if (result == RCC_ACCESS_DENIED)
      writeAuditLog(AUDIT_SYSCFG, false, objectId, L"Access denied on deleting scheduled task [" UINT64_FMT L"] %s", taskId, ScheduledTaskAuditDescription(taskHandlerId, objectId).cstr());
   response.setField(VID_RCC, result);
   sendMessage(response);
}

/**
 * Filter by report ID for schedule task enumeration
 */
static bool ReportingScheduledTaskFilter(const ScheduledTask *task, void *context)
{
   if (_tcscmp(task->getTaskHandlerId(), EXECUTE_REPORT_TASK_ID))
      return false;

   String data = task->getPersistentData();
   ssize_t indexStart = data.find(_T("<reportId>"));
   if (indexStart == String::npos)
      return false;

   ssize_t indexEnd = data.find(_T("</reportId>"), indexStart + 10);
   if (indexEnd == String::npos)
      return false;

   uuid reportId = uuid::parse(data.substring(indexStart + 10, indexEnd - indexStart - 10));
   return reportId.equals(*static_cast<uuid*>(context));
}

/**
 *
 * Get list of scheduled executions for given report
 */
void ClientSession::getScheduledReportingTasks(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   uuid reportId = request.getFieldAsGUID(VID_REPORT_DEFINITION);
   GetScheduledTasks(&response, m_userId, m_systemAccessRights, ReportingScheduledTaskFilter, &reportId);
   response.setField(VID_RCC, RCC_SUCCESS);
   sendMessage(response);
}

/**
 * Get list of agent tunnels
 */
void ClientSession::getAgentTunnels(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   if (m_systemAccessRights & SYSTEM_ACCESS_MANAGE_AGENT_TUNNELS)
   {
      GetAgentTunnels(&response);
      response.setField(VID_RCC, RCC_SUCCESS);
      writeAuditLog(AUDIT_SYSCFG, true, 0, _T("Read list of agent tunnels"));
   }
   else
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
      writeAuditLog(AUDIT_SYSCFG, false, 0, _T("Access denied on reading list of agent tunnels"));
   }
   sendMessage(response);
}

/**
 * Bind agent tunnel to node
 */
void ClientSession::bindAgentTunnel(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   if (m_systemAccessRights & SYSTEM_ACCESS_MANAGE_AGENT_TUNNELS)
   {
      uint32_t nodeId = request.getFieldAsUInt32(VID_NODE_ID);
      uint32_t tunnelId = request.getFieldAsUInt32(VID_TUNNEL_ID);
      int16_t mappingMethod = request.isFieldExist(VID_CERT_MAPPING_METHOD) ? request.getFieldAsInt16(VID_CERT_MAPPING_METHOD) : MAP_CERTIFICATE_BY_SUBJECT;
      uint32_t rcc;
      if ((mappingMethod >= MAP_CERTIFICATE_BY_SUBJECT) && (mappingMethod <= MAP_CERTIFICATE_BY_TEMPLATE_ID))
      {
         rcc = BindAgentTunnel(tunnelId, nodeId, m_userId, static_cast<CertificateMappingMethod>(mappingMethod));
         if (rcc == RCC_SUCCESS)
         {
            writeAuditLog(AUDIT_SYSCFG, true, nodeId, _T("Agent tunnel bound to node"));
         }
      }
      else
      {
         rcc = RCC_INVALID_ARGUMENT;
      }
      response.setField(VID_RCC, rcc);
   }
   else
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
      writeAuditLog(AUDIT_SYSCFG, false, 0, _T("Access denied on binding agent tunnel"));
   }
   sendMessage(response);
}

/**
 * Unbind agent tunnel from node
 */
void ClientSession::unbindAgentTunnel(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   if (m_systemAccessRights & SYSTEM_ACCESS_MANAGE_AGENT_TUNNELS)
   {
      uint32_t nodeId = request.getFieldAsUInt32(VID_NODE_ID);
      uint32_t rcc = UnbindAgentTunnel(nodeId, m_userId);
      response.setField(VID_RCC, rcc);
      if (rcc == RCC_SUCCESS)
      {
         writeAuditLog(AUDIT_SYSCFG, true, nodeId, _T("Agent tunnel unbound from node"));
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
      writeAuditLog(AUDIT_SYSCFG, false, 0, _T("Access denied on unbinding agent tunnel"));
   }
   sendMessage(response);
}

/**
 * Setup TCP proxy via agent
 */
void ClientSession::setupTcpProxy(const NXCPMessage& request)
{
   NXCPMessage msg(CMD_REQUEST_COMPLETED, request.getId());
   if (m_systemAccessRights & SYSTEM_ACCESS_SETUP_TCP_PROXY)
   {
      InetAddress ipAddr;
      shared_ptr<NetObj> aclObject, proxyObject;
      uint32_t proxyId = request.getFieldAsUInt32(VID_TCP_PROXY);
      if (proxyId != 0)
      {
         ipAddr = request.getFieldAsInetAddress(VID_IP_ADDRESS);
         proxyObject = FindObjectById(proxyId);
         aclObject = proxyObject;
      }
      else
      {
         shared_ptr<NetObj> targetNode = FindObjectById(request.getFieldAsUInt32(VID_NODE_ID), OBJECT_NODE);
         if (targetNode != nullptr)
         {
            ipAddr = targetNode->getPrimaryIpAddress();
            proxyId = static_cast<Node&>(*targetNode).getEffectiveTcpProxy();
            proxyObject = FindObjectById(proxyId);
            aclObject = targetNode;
         }
      }

      if ((aclObject != nullptr) && (proxyObject != nullptr))
      {
         if (aclObject->checkAccessRights(m_userId, OBJECT_ACCESS_CONTROL))
         {
            uint32_t rcc = RCC_SUCCESS;
            shared_ptr<Node> proxyNode;
            if (proxyObject->getObjectClass() == OBJECT_NODE)
            {
               proxyNode = static_pointer_cast<Node>(proxyObject);
            }
            else if (proxyObject->getObjectClass() == OBJECT_ZONE)
            {
               proxyNode = static_pointer_cast<Node>(FindObjectById(static_cast<Zone&>(*proxyObject).getProxyNodeId(nullptr, false), OBJECT_NODE));
               if (proxyNode == nullptr)
               {
                  debugPrintf(4, _T("Requested TCP proxy for zone %s but it doesn't have available proxy nodes"), proxyObject->getName());
                  rcc = RCC_RESOURCE_NOT_AVAILABLE;
               }
            }
            else
            {
               rcc = RCC_INCOMPATIBLE_OPERATION;
            }
            if (rcc == RCC_SUCCESS)
            {
               uint16_t port = request.getFieldAsUInt16(VID_PORT);
               bool enableTwoPhaseSetup = request.getFieldAsBoolean(VID_ENABLE_TWO_PHASE_SETUP);
               debugPrintf(4, _T("Setting up TCP proxy to %s:%u via node %s [%u] (two-phase-setup=%s)"), ipAddr.toString().cstr(), port, proxyNode->getName(), proxyNode->getId(), BooleanToString(enableTwoPhaseSetup));
               shared_ptr<AgentConnectionEx> conn = proxyNode->createAgentConnection();
               if (conn != nullptr)
               {
                  conn->setTcpProxyCallback(this);
                  uint32_t clientChannelId = request.getFieldAsUInt32(VID_CHANNEL_ID);
                  if (clientChannelId == 0)  // Clients before 4.5.3 will not assign channel ID
                     clientChannelId = InterlockedIncrement(&m_tcpProxyChannelId);
                  if (enableTwoPhaseSetup)
                  {
                     // Send first confirmation
                     msg.setField(VID_RCC, RCC_SUCCESS);
                     msg.setField(VID_CHANNEL_ID, clientChannelId);
                     msg.setField(VID_ENABLE_TWO_PHASE_SETUP, true);
                     sendMessage(msg);
                     msg.deleteAllFields();
                  }
                  // Record is shared with this thread, so it stays valid while setup waits for agent response
                  // even if channel is closed by client or agent connection is lost in the meantime
                  auto proxy = make_shared<TcpProxy>(conn, 0, clientChannelId, proxyNode->getId(), false);
                  m_tcpProxyLock.lock();
                  m_tcpProxyConnections.add(proxy);
                  m_tcpProxyLock.unlock();
                  rcc = conn->setupTcpProxy(ipAddr, port, &proxy->agentChannelId);
                  if (rcc == ERR_SUCCESS)
                  {
                     m_tcpProxyLock.lock();
                     bool active = m_tcpProxyConnections.contains(proxy.get());
                     m_tcpProxyLock.unlock();
                     if (!active)
                     {
                        debugPrintf(4, L"TCP proxy channel %u was closed during setup", clientChannelId);
                        rcc = ERR_CONNECTION_BROKEN;
                     }
                  }
                  if (rcc == ERR_SUCCESS)
                  {
                     msg.setField(VID_RCC, RCC_SUCCESS);
                     msg.setField(VID_CHANNEL_ID, clientChannelId);
                     writeAuditLog(AUDIT_SYSCFG, true, proxyNode->getId(), _T("Created TCP proxy to %s port %d via %s [%u] (client channel %u)"),
                           ipAddr.toString().cstr(), port, proxyNode->getName(), proxyNode->getId(), clientChannelId);
                     debugPrintf(3, _T("Created TCP proxy to %s:%d via node %s [%u] (agent channel = %u, client channel = %u)"),
                           ipAddr.toString().cstr(), port, proxyNode->getName(), proxyNode->getId(), proxy->agentChannelId, clientChannelId);
                  }
                  else
                  {
                     m_tcpProxyLock.lock();
                     m_tcpProxyConnections.remove(proxy.get());
                     m_tcpProxyLock.unlock();
                     conn->setTcpProxyCallback(nullptr);
                     msg.setField(VID_RCC, AgentErrorToRCC(rcc));
                     debugPrintf(4, _T("TCP proxy to %s:%d via node %s [%u] setup failed (%s)"), ipAddr.toString().cstr(), port, proxyNode->getName(), proxyNode->getId(), AgentErrorCodeToText(rcc));
                  }
               }
               else
               {
                  msg.setField(VID_RCC, RCC_COMM_FAILURE);
                  debugPrintf(4, _T("TCP proxy to %s:%d via node %s [%u] setup failed (no connection to agent)"), ipAddr.toString().cstr(), port, proxyNode->getName(), proxyNode->getId());
               }
            }
            else
            {
               msg.setField(VID_RCC, rcc);
            }
         }
         else
         {
            msg.setField(VID_RCC, RCC_ACCESS_DENIED);
            writeAuditLog(AUDIT_SYSCFG, false, aclObject->getId(), _T("Access denied on setting up TCP proxy"));
         }
      }
      else
      {
         msg.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
      }
   }
   else
   {
      msg.setField(VID_RCC, RCC_ACCESS_DENIED);
      writeAuditLog(AUDIT_SYSCFG, false, 0, _T("Access denied on setting up TCP proxy"));
   }
   sendMessage(msg);
}

/**
 * Setup interactive SSH terminal session to a node. SSH session is terminated on the node's SSH proxy agent
 * (ssh subagent); PTY data is relayed to the client over a regular TCP proxy channel (CMD_TCP_PROXY_DATA),
 * so client can use the same channel object as for TCP proxy.
 */
void ClientSession::setupSshTerminal(const NXCPMessage& request)
{
   NXCPMessage msg(CMD_REQUEST_COMPLETED, request.getId());

   if (!(m_systemAccessRights & SYSTEM_ACCESS_SETUP_TCP_PROXY))
   {
      msg.setField(VID_RCC, RCC_ACCESS_DENIED);
      writeAuditLog(AUDIT_SYSCFG, false, 0, L"Access denied on setting up SSH terminal");
      sendMessage(msg);
      return;
   }

   shared_ptr<Node> node = static_pointer_cast<Node>(FindObjectById(request.getFieldAsUInt32(VID_NODE_ID), OBJECT_NODE));
   if (node == nullptr)
   {
      msg.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
      sendMessage(msg);
      return;
   }

   if (!node->checkAccessRights(m_userId, OBJECT_ACCESS_CONTROL))
   {
      msg.setField(VID_RCC, RCC_ACCESS_DENIED);
      writeAuditLog(AUDIT_SYSCFG, false, node->getId(), L"Access denied on setting up SSH terminal");
      sendMessage(msg);
      return;
   }

   int columns = request.getFieldAsInt32(VID_WIDTH);
   int rows = request.getFieldAsInt32(VID_HEIGHT);
   if ((columns < 1) || (columns > 1024) || (rows < 1) || (rows > 1024))
   {
      msg.setField(VID_RCC, RCC_INVALID_ARGUMENT);
      sendMessage(msg);
      return;
   }

   uint32_t proxyId = node->getEffectiveSshProxy();
   shared_ptr<Node> proxyNode = static_pointer_cast<Node>(FindObjectById(proxyId, OBJECT_NODE));
   if (proxyNode == nullptr)
   {
      debugPrintf(4, L"Requested SSH terminal to node %s [%u] but its SSH proxy [%u] is not available", node->getName(), node->getId(), proxyId);
      msg.setField(VID_RCC, RCC_RESOURCE_NOT_AVAILABLE);
      sendMessage(msg);
      return;
   }

   // Credentials: provided by client, or stored node credentials if login is not provided
   wchar_t login[256], password[256];
   uint32_t keyId;
   if (request.isFieldExist(VID_USER_NAME))
   {
      request.getFieldAsString(VID_USER_NAME, login, 256);
      request.getFieldAsString(VID_PASSWORD, password, 256);
      keyId = request.getFieldAsUInt32(VID_SSH_KEY_ID);
   }
   else
   {
      wcslcpy(login, node->getSshLogin(), 256);
      wcslcpy(password, node->getSshPassword(), 256);
      keyId = node->getSshKeyId();
   }

   char terminalType[32];
   request.getFieldAsUtf8String(VID_TERMINAL_TYPE, terminalType, 32);
   if (terminalType[0] == 0)
   {
      SSHDriverHints hints;
      if (node->getDriver() != nullptr)
         node->getDriver()->getSSHDriverHints(&hints);
      strlcpy(terminalType, hints.terminalType, 32);
   }

   shared_ptr<AgentConnectionEx> conn = proxyNode->createAgentConnection();
   if (conn == nullptr)
   {
      debugPrintf(4, L"SSH terminal to node %s [%u] via %s [%u] setup failed (no connection to agent)", node->getName(), node->getId(), proxyNode->getName(), proxyNode->getId());
      msg.setField(VID_RCC, RCC_COMM_FAILURE);
      sendMessage(msg);
      return;
   }
   conn->setTcpProxyCallback(this);   // for agent disconnect notifications

   uint32_t clientChannelId = request.getFieldAsUInt32(VID_CHANNEL_ID);
   if (clientChannelId == 0)
      clientChannelId = InterlockedIncrement(&m_tcpProxyChannelId);

   debugPrintf(4, L"Setting up SSH terminal to %s [%u] (%s:%u, user \"%s\", key %u, term %hs, size %dx%d) via node %s [%u]",
         node->getName(), node->getId(), node->getIpAddress().toString().cstr(), node->getSshPort(), login, keyId, terminalType, columns, rows, proxyNode->getName(), proxyNode->getId());

   if (request.getFieldAsBoolean(VID_ENABLE_TWO_PHASE_SETUP))
   {
      // Send first confirmation
      msg.setField(VID_RCC, RCC_SUCCESS);
      msg.setField(VID_CHANNEL_ID, clientChannelId);
      msg.setField(VID_ENABLE_TWO_PHASE_SETUP, true);
      sendMessage(msg);
      msg.deleteAllFields();
   }

   // Proxy record and agent-side data handler are registered before channel setup so that output produced by
   // remote side right after login is not lost. Remote side may close the channel before setup completes
   // (immediate logout, banner-only devices), in which case the record is already removed by onSshTerminalData()
   // when setup call returns, so it is looked up again by client channel ID instead of being accessed directly.
   m_tcpProxyLock.lock();
   m_tcpProxyConnections.add(new TcpProxy(conn, 0, clientChannelId, proxyNode->getId(), true));
   m_tcpProxyLock.unlock();

   uint32_t agentChannelId = 0;
   uint32_t rcc = conn->openSSHChannel(node->getIpAddress(), node->getSshPort(), login, password, keyId, terminalType, columns, rows,
      [this, clientChannelId] (const BYTE *data, size_t size, bool errorIndicator)
      {
         onSshTerminalData(clientChannelId, data, size, errorIndicator);
      }, &agentChannelId);

   bool channelLost = false;
   m_tcpProxyLock.lock();
   int index = -1;
   for(int i = 0; i < m_tcpProxyConnections.size(); i++)
   {
      TcpProxy *p = m_tcpProxyConnections.get(i);
      if ((p->clientChannelId == clientChannelId) && p->sshChannel)
      {
         index = i;
         break;
      }
   }
   if (rcc == ERR_SUCCESS)
   {
      if (index != -1)
      {
         m_tcpProxyConnections.get(index)->agentChannelId = agentChannelId;
      }
      else
      {
         channelLost = true;
         rcc = ERR_REMOTE_CONNECT_FAILED;
      }
   }
   else if (index != -1)
   {
      m_tcpProxyConnections.remove(index);
   }
   m_tcpProxyLock.unlock();

   if (rcc == ERR_SUCCESS)
   {
      msg.setField(VID_RCC, RCC_SUCCESS);
      msg.setField(VID_CHANNEL_ID, clientChannelId);
      writeAuditLog(AUDIT_SYSCFG, true, node->getId(), L"Created SSH terminal session to %s port %u as user \"%s\" via %s [%u] (client channel %u)",
            node->getIpAddress().toString().cstr(), node->getSshPort(), login, proxyNode->getName(), proxyNode->getId(), clientChannelId);
      debugPrintf(3, L"Created SSH terminal session to %s [%u] via node %s [%u] (agent channel = %u, client channel = %u)",
            node->getName(), node->getId(), proxyNode->getName(), proxyNode->getId(), agentChannelId, clientChannelId);
   }
   else
   {
      conn->setTcpProxyCallback(nullptr);
      if (channelLost)
      {
         // Channel was closed (by remote side or by session shutdown) while setup was in progress
         conn->closeSSHChannel(agentChannelId);
         debugPrintf(4, L"SSH terminal to node %s [%u] via %s [%u] closed before setup completed", node->getName(), node->getId(), proxyNode->getName(), proxyNode->getId());
      }
      else
      {
         debugPrintf(4, L"SSH terminal to node %s [%u] via %s [%u] setup failed (%s)", node->getName(), node->getId(), proxyNode->getName(), proxyNode->getId(), AgentErrorCodeToText(rcc));
      }
      msg.setField(VID_RCC, AgentErrorToRCC(rcc));
   }
   sendMessage(msg);
}

/**
 * Change PTY size of interactive SSH terminal session
 */
void ClientSession::resizeSshTerminal(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   int columns = request.getFieldAsInt32(VID_WIDTH);
   int rows = request.getFieldAsInt32(VID_HEIGHT);
   if ((columns < 1) || (columns > 1024) || (rows < 1) || (rows > 1024))
   {
      response.setField(VID_RCC, RCC_INVALID_ARGUMENT);
      sendMessage(response);
      return;
   }

   uint32_t clientChannelId = request.getFieldAsUInt32(VID_CHANNEL_ID);
   shared_ptr<AgentConnectionEx> conn;
   uint32_t agentChannelId = 0;
   m_tcpProxyLock.lock();
   for(int i = 0; i < m_tcpProxyConnections.size(); i++)
   {
      TcpProxy *p = m_tcpProxyConnections.get(i);
      if ((p->clientChannelId == clientChannelId) && p->sshChannel)
      {
         conn = p->agentConnection;
         agentChannelId = p->agentChannelId;
         break;
      }
   }
   m_tcpProxyLock.unlock();

   if (conn != nullptr)
   {
      uint32_t rcc = conn->resizeSSHChannel(agentChannelId, columns, rows);
      debugPrintf(6, L"SSH terminal channel %u resized to %dx%d (%s)", clientChannelId, columns, rows, AgentErrorCodeToText(rcc));
      response.setField(VID_RCC, AgentErrorToRCC(rcc));
   }
   else
   {
      debugPrintf(5, L"Resize request for unknown SSH terminal channel %u", clientChannelId);
      response.setField(VID_RCC, RCC_INVALID_ARGUMENT);
   }
   sendMessage(response);
}

/**
 * Close TCP proxy session
 */
void ClientSession::closeTcpProxy(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   uint32_t clientChannelId = request.getFieldAsUInt32(VID_CHANNEL_ID);

   shared_ptr<AgentConnectionEx> conn;
   uint32_t agentChannelId, nodeId;
   bool sshChannel = false;
   m_tcpProxyLock.lock();
   for(int i = 0; i < m_tcpProxyConnections.size(); i++)
   {
      TcpProxy *p = m_tcpProxyConnections.get(i);
      if (p->clientChannelId == clientChannelId)
      {
         agentChannelId = p->agentChannelId;
         nodeId = p->nodeId;
         conn = p->agentConnection;
         sshChannel = p->sshChannel;
         m_tcpProxyConnections.remove(i);
         break;
      }
   }
   m_tcpProxyLock.unlock();

   if (conn != nullptr)
   {
      conn->setTcpProxyCallback(nullptr);
      if (sshChannel)
      {
         conn->closeSSHChannel(agentChannelId);
         writeAuditLog(AUDIT_SYSCFG, true, nodeId, L"Closed SSH terminal session (client channel %u)", clientChannelId);
      }
      else
      {
         conn->closeTcpProxy(agentChannelId);
         writeAuditLog(AUDIT_SYSCFG, true, nodeId, L"Closed TCP proxy channel %u", clientChannelId);
      }
   }

   sendMessage(response);
}

/**
 * Start real-time DCI read feed. Feed ID is the request ID; data is pushed as CMD_RT_DCI_DATA
 * messages with that ID until feed is stopped or session is closed.
 */
void ClientSession::startRealTimeDciRead(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID));
   if ((object != nullptr) && object->isDataCollectionTarget())
   {
      if (object->checkAccessRights(m_userId, OBJECT_ACCESS_READ))
      {
         uint32_t dciId = request.getFieldAsUInt32(VID_DCI_ID);
         shared_ptr<DCObject> dci = static_cast<DataCollectionTarget&>(*object).getDCObjectById(dciId, m_userId);
         if (dci != nullptr)
         {
            int origin = dci->getDataSource();
            if ((dci->getType() != DCO_TYPE_ITEM) || (origin == DS_PUSH_AGENT) || (origin == DS_OTLP) || (origin == DS_COMPUTED))
            {
               response.setField(VID_RCC, RCC_INCOMPATIBLE_OPERATION);
            }
            else
            {
               // Requests are processed concurrently, so checks and feed registration must be atomic
               LockGuard lockGuard(m_rtDciFeedStartLock);
               if (m_rtDciFeeds.contains(request.getId()))
               {
                  debugPrintf(4, L"startRealTimeDciRead: feed [%u] already exists", request.getId());
                  response.setField(VID_RCC, RCC_INVALID_ARGUMENT);
               }
               else if (m_rtDciFeeds.size() >= MAX_RT_DCI_FEEDS_PER_SESSION)
               {
                  debugPrintf(4, L"startRealTimeDciRead: feed limit reached");
                  response.setField(VID_RCC, RCC_RESOURCE_NOT_AVAILABLE);
               }
               else
               {
                  uint32_t interval = request.getFieldAsUInt32(VID_POLLING_INTERVAL);
                  if (interval < 1)
                     interval = 1;
                  else if (interval > 3600)
                     interval = 3600;

                  auto feed = make_shared<RealTimeDciFeed>(request.getId(), m_id, static_cast<DCItem&>(*dci), interval);
                  m_rtDciFeeds.set(request.getId(), feed);
                  RealTimeDciFeed::start(feed);
                  debugPrintf(5, L"Real-time read feed [%u] started for DCI \"%s\" [%u] on %s [%u] (interval %u s)",
                        request.getId(), dci->getDescription().cstr(), dciId, object->getName(), object->getId(), interval);
                  response.setField(VID_RCC, RCC_SUCCESS);
               }
            }
         }
         else
         {
            response.setField(VID_RCC, RCC_INVALID_DCI_ID);
         }
      }
      else
      {
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
      }
   }
   else
   {
      response.setField(VID_RCC, (object != nullptr) ? RCC_INCOMPATIBLE_OPERATION : RCC_INVALID_OBJECT_ID);
   }

   sendMessage(response);
}

/**
 * Stop real-time DCI read feed
 */
void ClientSession::stopRealTimeDciRead(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   uint32_t feedId = request.getFieldAsUInt32(VID_REQUEST_ID);
   shared_ptr<RealTimeDciFeed> feed = m_rtDciFeeds.getShared(feedId);
   if (feed != nullptr)
   {
      feed->cancel();
      m_rtDciFeeds.remove(feedId);
      debugPrintf(5, L"Real-time read feed [%u] stopped", feedId);
      response.setField(VID_RCC, RCC_SUCCESS);
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_ARGUMENT);
   }

   sendMessage(response);
}

/**
 * Process TCP proxy data (in direction from from agent to client)
 */
void ClientSession::onTcpProxyData(AgentConnectionEx *conn, uint32_t agentChannelId, const void *data, size_t size, bool errorIndicator)
{
   uint32_t clientChannelId = 0;
   m_tcpProxyLock.lock();
   for(int i = 0; i < m_tcpProxyConnections.size(); i++)
   {
      TcpProxy *p = m_tcpProxyConnections.get(i);
      if ((p->agentConnection.get() == conn) && (p->agentChannelId == agentChannelId))
      {
         clientChannelId = p->clientChannelId;
         if (size == 0) // close indicator
         {
            debugPrintf(5, L"Received TCP proxy channel %u close notification", clientChannelId);
            m_tcpProxyConnections.remove(i);
            incRefCount();   // session shutdown will not wait for this call once record is removed
         }
         break;
      }
   }
   m_tcpProxyLock.unlock();

   if (clientChannelId != 0)
   {
      if (size == 0)
         conn->setTcpProxyCallback(nullptr);   // record is removed, connection is no longer used by this session
      sendTcpProxyDataToClient(clientChannelId, data, size, errorIndicator);
      if (size == 0)
         decRefCount();
   }
}

/**
 * Process data received from interactive SSH channel used for SSH terminal session (in direction from agent to client)
 */
void ClientSession::onSshTerminalData(uint32_t clientChannelId, const void *data, size_t size, bool errorIndicator)
{
   // Message to client is queued while holding the lock: session shutdown detaches records under the same lock
   // and then waits for reference count (incremented by queueing) to drop, so a message cannot be queued for
   // a session that is already destroyed.
   shared_ptr<AgentConnectionEx> closedConnection;
   m_tcpProxyLock.lock();
   for(int i = 0; i < m_tcpProxyConnections.size(); i++)
   {
      TcpProxy *p = m_tcpProxyConnections.get(i);
      if ((p->clientChannelId == clientChannelId) && p->sshChannel)
      {
         if (size == 0) // close indicator; agent side has already released the channel
         {
            debugPrintf(5, L"Received SSH terminal channel %u close notification", clientChannelId);
            closedConnection = p->agentConnection;
            m_tcpProxyConnections.remove(i);
         }
         sendTcpProxyDataToClient(clientChannelId, data, size, errorIndicator);
         break;
      }
   }
   m_tcpProxyLock.unlock();

   // Callback is removed outside of the lock because TCP proxy callbacks acquire it while holding callback lock
   if (closedConnection != nullptr)
      closedConnection->setTcpProxyCallback(nullptr);
}

/**
 * Send data received from TCP proxy or SSH terminal channel to client (size 0 indicates end of stream)
 */
void ClientSession::sendTcpProxyDataToClient(uint32_t clientChannelId, const void *data, size_t size, bool errorIndicator)
{
   if (size > 0)
   {
      size_t msgSize = size + NXCP_HEADER_SIZE;
      if (msgSize % 8 != 0)
         msgSize += 8 - msgSize % 8;
      NXCP_MESSAGE *msg = static_cast<NXCP_MESSAGE*>(MemAlloc(msgSize));
      msg->code = htons(CMD_TCP_PROXY_DATA);
      msg->flags = htons(MF_BINARY);
      msg->id = htonl(clientChannelId);
      msg->numFields = htonl(static_cast<uint32_t>(size));
      msg->size = htonl(static_cast<uint32_t>(msgSize));
      memcpy(msg->fields, data, size);
      postRawMessageAndDelete(msg);
   }
   else
   {
      debugPrintf(5, _T("Received end-of-stream indicator on TCP proxy channel %u (%s closure)"), clientChannelId, errorIndicator ? _T("error") : _T("normal"));
      NXCPMessage msg(CMD_CLOSE_TCP_PROXY, 0);
      msg.setField(VID_CHANNEL_ID, clientChannelId);
      msg.setField(VID_RCC, errorIndicator ? RCC_REMOTE_SOCKET_READ_ERROR : RCC_SUCCESS);
      postMessage(msg);
   }
}

/**
 * Process disconnect notification from agent session used for TCP proxy
 */
void ClientSession::onTcpProxyAgentDisconnect(AgentConnectionEx *conn)
{
   IntegerArray<uint32_t> clientChannelList;
   m_tcpProxyLock.lock();
   for(int i = 0; i < m_tcpProxyConnections.size(); i++)
   {
      TcpProxy *p = m_tcpProxyConnections.get(i);
      if (p->agentConnection.get() == conn)
      {
         clientChannelList.add(p->clientChannelId);
         debugPrintf(5, _T("TCP proxy channel %u closed because of agent session disconnect"), p->clientChannelId);
         m_tcpProxyConnections.remove(i);
         i--;
      }
   }
   if (!clientChannelList.isEmpty())
      incRefCount();   // session shutdown will not wait for this call once records are removed
   m_tcpProxyLock.unlock();
   conn->setTcpProxyCallback(nullptr);

   if (!clientChannelList.isEmpty())
   {
      NXCPMessage msg(CMD_CLOSE_TCP_PROXY, 0);
      msg.setField(VID_RCC, RCC_COMM_FAILURE);
      for(int i = 0; i < clientChannelList.size(); i++)
      {
         msg.setField(VID_CHANNEL_ID, clientChannelList.get(i));
         postMessage(msg);
      }
      decRefCount();
   }
}

/**
 * Expand event processing macros
 */
void ClientSession::expandMacros(const NXCPMessage& request)
{
   NXCPMessage msg(CMD_REQUEST_COMPLETED, request.getId());

   StringMap inputFields(request, VID_INPUT_FIELD_BASE, VID_INPUT_FIELD_COUNT);

   int fieldCount = request.getFieldAsUInt32(VID_STRING_COUNT);
   uint32_t inFieldId = VID_EXPAND_STRING_BASE;
   uint32_t outFieldId = VID_EXPAND_STRING_BASE;
   for(int i = 0; i < fieldCount; i++, inFieldId += 2, outFieldId++)
   {
      TCHAR *textToExpand = request.getFieldAsString(inFieldId++);
      shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(inFieldId++));
      if (object == nullptr)
      {
         msg.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
         sendMessage(&msg);
         MemFree(textToExpand);
         return;
      }
      Alarm *alarm = FindAlarmById(request.getFieldAsUInt32(inFieldId++));
      if (!object->checkAccessRights(m_userId, OBJECT_ACCESS_READ) ||
          ((alarm != nullptr) && !alarm->checkContextAccess(*object, this)))
      {
         msg.setField(VID_RCC, RCC_ACCESS_DENIED);
         sendMessage(&msg);
         MemFree(textToExpand);
         delete alarm;
         return;
      }

      String result = object->expandText(textToExpand, alarm, nullptr, shared_ptr<DCObjectInfo>(), m_loginName, nullptr, nullptr, &inputFields, nullptr);
      msg.setField(outFieldId, result);
      debugPrintf(7, _T("ClientSession::expandMacros(): template=\"%s\", result=\"%s\""), textToExpand, (const TCHAR *)result);
      MemFree(textToExpand);
      delete alarm;
   }

   msg.setField(VID_RCC, RCC_SUCCESS);
   sendMessage(&msg);
}

/**
 * Update or create policy from message
 */
void ClientSession::updatePolicy(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   shared_ptr<NetObj> templateObject = FindObjectById(request.getFieldAsUInt32(VID_TEMPLATE_ID), OBJECT_TEMPLATE);
   if (templateObject != nullptr)
   {
      if (templateObject->checkAccessRights(m_userId, OBJECT_ACCESS_MANAGE_POLICIES))
      {
         json_t *oldValue = nullptr, *newValue = nullptr;
         uuid guid = static_cast<Template&>(*templateObject).updatePolicyFromMessage(request, &oldValue, &newValue);
         if (!guid.isNull())
         {
            response.setField(VID_GUID, guid);
            response.setField(VID_RCC, RCC_SUCCESS);
            writeAuditLogWithValues(AUDIT_OBJECTS, true, templateObject->getId(), oldValue, newValue, L"Agent policy %s [%s] %s template %s",
                  json_object_get_string(newValue, "name", L"").cstr(), guid.toString().cstr(), (oldValue == nullptr) ? L"created in" : L"modified in", templateObject->getName());
         }
         else
         {
            response.setField(VID_RCC, RCC_NO_SUCH_POLICY);
         }
         json_decref(oldValue);
         json_decref(newValue);
      }
      else
      {
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
         if (request.isFieldExist(VID_GUID))
            writeAuditLog(AUDIT_OBJECTS, false, templateObject->getId(), L"Access denied on modifying agent policy [%s] in template %s",
                  request.getFieldAsGUID(VID_GUID).toString().cstr(), templateObject->getName());
         else
            writeAuditLog(AUDIT_OBJECTS, false, templateObject->getId(), L"Access denied on creating agent policy in template %s", templateObject->getName());
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   sendMessage(response);
}

/**
 * Delete agent policy from template
 */
void ClientSession::deletePolicy(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   shared_ptr<NetObj> templateObject = FindObjectById(request.getFieldAsUInt32(VID_TEMPLATE_ID), OBJECT_TEMPLATE);
   if(templateObject != nullptr)
   {
      uuid guid = request.getFieldAsGUID(VID_GUID);
      if (templateObject->checkAccessRights(m_userId, OBJECT_ACCESS_MANAGE_POLICIES))
      {
         json_t *oldValue = nullptr;
         if (static_cast<Template&>(*templateObject).removePolicy(guid, &oldValue))
         {
            response.setField(VID_RCC, RCC_SUCCESS);
            writeAuditLogWithValues(AUDIT_OBJECTS, true, templateObject->getId(), oldValue, nullptr, L"Agent policy %s [%s] deleted from template %s",
                  json_object_get_string(oldValue, "name", L"").cstr(), guid.toString().cstr(), templateObject->getName());
         }
         else
         {
            response.setField(VID_RCC, RCC_NO_SUCH_POLICY);
         }
         json_decref(oldValue);
      }
      else
      {
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
         writeAuditLog(AUDIT_OBJECTS, false, templateObject->getId(), L"Access denied on deleting agent policy [%s] from template %s",
               guid.toString().cstr(), templateObject->getName());
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   sendMessage(response);
}

/**
 * Get policy list for template
 */
void ClientSession::getPolicyList(const NXCPMessage& request)
{
   NXCPMessage msg(CMD_REQUEST_COMPLETED, request.getId());

   shared_ptr<NetObj> templateObject = FindObjectById(request.getFieldAsUInt32(VID_TEMPLATE_ID), OBJECT_TEMPLATE);
   if (templateObject != nullptr)
   {
      if (templateObject->checkAccessRights(m_userId, OBJECT_ACCESS_MANAGE_POLICIES))
      {
         static_cast<Template&>(*templateObject).fillPolicyListMessage(&msg);
         msg.setField(VID_RCC, RCC_SUCCESS);
      }
      else
      {
         msg.setField(VID_RCC, RCC_ACCESS_DENIED);
      }
   }
   else
   {
      msg.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   sendMessage(&msg);
}

/**
 * Get policy list for template
 */
void ClientSession::getPolicy(const NXCPMessage& request)
{
   NXCPMessage msg(CMD_REQUEST_COMPLETED, request.getId());

   shared_ptr<NetObj> templateObject = FindObjectById(request.getFieldAsUInt32(VID_TEMPLATE_ID), OBJECT_TEMPLATE);
   if (templateObject != nullptr)
   {
      if (templateObject->checkAccessRights(m_userId, OBJECT_ACCESS_MANAGE_POLICIES))
      {
         uuid guid = request.getFieldAsGUID(VID_GUID);
         if (static_cast<Template&>(*templateObject).fillPolicyDetailsMessage(&msg, guid))
            msg.setField(VID_RCC, RCC_SUCCESS);
         else
            msg.setField(VID_RCC, RCC_INVALID_POLICY_ID);
      }
      else
      {
         msg.setField(VID_RCC, RCC_ACCESS_DENIED);
      }
   }
   else
   {
      msg.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   sendMessage(msg);
}

/**
 * Get policy list for template
 */
void ClientSession::onPolicyEditorClose(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   shared_ptr<Template> templateObject = static_pointer_cast<Template>(FindObjectById(request.getFieldAsUInt32(VID_TEMPLATE_ID), OBJECT_TEMPLATE));
   if(templateObject != nullptr)
   {
      ThreadPoolExecute(g_clientThreadPool, templateObject, &Template::applyPolicyChanges);
      response.setField(VID_RCC, RCC_SUCCESS);
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }
   sendMessage(response);
}

/**
 * Force apply
 */
void ClientSession::forceApplyPolicy(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   // Get source and destination
   shared_ptr<Template> templateObject = static_pointer_cast<Template>(FindObjectById(request.getFieldAsUInt32(VID_TEMPLATE_ID), OBJECT_TEMPLATE));
   if (templateObject != nullptr)
   {
      // Check access rights
      if (templateObject->checkAccessRights(m_userId, OBJECT_ACCESS_READ))
      {
         ThreadPoolExecute(g_clientThreadPool, templateObject, &Template::forceApplyPolicyChanges);
         response.setField(VID_RCC, RCC_SUCCESS);
      }
      else  // User doesn't have enough rights on object(s)
      {
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
      }
   }
   else  // No object(s) with given ID
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   sendMessage(response);
}

/**
 * Resolve object DCO's by regex, if objectNameRegex is nullptr, objectId will be used instead
 *
 * @param objectId for single object
 * @param objectNameRegex for multiple objects
 * @param dciRegex
 * @param searchByName
 * @return
 */
unique_ptr<SharedObjectArray<DCObject>> ClientSession::resolveDCOsByRegex(UINT32 objectId, const TCHAR *objectNameRegex, const TCHAR *dciRegex, bool searchByName)
{
   if (dciRegex == nullptr || dciRegex[0] == 0)
      return unique_ptr<SharedObjectArray<DCObject>>();

   unique_ptr<SharedObjectArray<DCObject>> dcoList;

   if (objectNameRegex == nullptr || objectNameRegex[0] == 0)
   {
      shared_ptr<NetObj> object = FindObjectById(objectId);
      if ((object != nullptr) && object->isDataCollectionTarget() && object->checkAccessRights(m_userId, OBJECT_ACCESS_READ))
         dcoList = static_cast<DataCollectionTarget&>(*object).getDCObjectsByRegex(dciRegex, searchByName, m_userId);
   }
   else
   {
      unique_ptr<SharedObjectArray<NetObj>> objects = FindObjectsByRegex(objectNameRegex);
      if (objects != nullptr)
      {
         dcoList = make_unique<SharedObjectArray<DCObject>>();
         for(int i = 0; i < objects->size(); i++)
         {
            NetObj *object = objects->get(i);
            if (object->isDataCollectionTarget() && object->checkAccessRights(m_userId, OBJECT_ACCESS_READ))
            {
               unique_ptr<SharedObjectArray<DCObject>> nodeDcoList = static_cast<DataCollectionTarget&>(*object).getDCObjectsByRegex(dciRegex, searchByName, m_userId);
               if (nodeDcoList != nullptr)
               {
                  for(int n = 0; n < nodeDcoList->size(); n++)
                  {
                     dcoList->add(nodeDcoList->getShared(n));
                  }
               }
            }
         }
      }
   }

   return dcoList;
}

/**
 * Get a list of dci's matched by regex
 *
 * @param request
 */
void ClientSession::getMatchingDCI(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   TCHAR objectName[MAX_OBJECT_NAME], dciName[MAX_OBJECT_NAME];
   objectName[0] = 0, dciName[0] = 0;
   uint32_t objectId = 0;

   if (request.isFieldExist(VID_OBJECT_NAME))
      request.getFieldAsString(VID_OBJECT_NAME, objectName, MAX_OBJECT_NAME);
   else
      objectId = request.getFieldAsUInt32(VID_OBJECT_ID);
   uint32_t flags = request.getFieldAsInt32(VID_FLAGS);
   request.getFieldAsString(VID_DCI_NAME, dciName, MAX_OBJECT_NAME);

   unique_ptr<SharedObjectArray<DCObject>> dcoList = resolveDCOsByRegex(objectId, objectName, dciName, (flags & DCI_RES_SEARCH_NAME));
   if (dcoList != nullptr)
   {
      uint32_t dciBase = VID_DCI_VALUES_BASE, count = 0;
      for(int i = 0; i < dcoList->size(); i++)
      {
         if (dcoList->get(i)->getType() == DCO_TYPE_ITEM)
         {
            dcoList->get(i)->fillLastValueSummaryMessage(&response, dciBase);
            dciBase += 50;
            count++;
         }
      }
      response.setField(VID_NUM_ITEMS, count);
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_ARGUMENT);
   }

   sendMessage(&response);
}

/**
 * Get list of user agent messages
 */
void ClientSession::getUserAgentNotification(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   if (m_systemAccessRights & SYSTEM_ACCESS_UA_NOTIFICATIONS)
   {
      g_userAgentNotificationListMutex.lock();
      response.setField(VID_UA_NOTIFICATION_COUNT, g_userAgentNotificationList.size());
      int base = VID_UA_NOTIFICATION_BASE;
      for(int i = 0; i < g_userAgentNotificationList.size(); i++, base+=10)
      {
         g_userAgentNotificationList.get(i)->fillMessage(base, &response);
      }
      g_userAgentNotificationListMutex.unlock();
      response.setField(VID_RCC, RCC_SUCCESS);
   }
   else
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
      writeAuditLog(AUDIT_SYSCFG, false, 0, _T("Access denied getting user support application notifications"));
   }

   sendMessage(response);
}

/**
 * Create new user agent message and send to the nodes
 */
void ClientSession::addUserAgentNotification(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   if (m_systemAccessRights & SYSTEM_ACCESS_UA_NOTIFICATIONS)
   {
      IntegerArray<uint32_t> objectList(64, 64);
      request.getFieldAsInt32Array(VID_UA_NOTIFICATION_BASE + 1, &objectList);
      uint32_t rcc = RCC_SUCCESS;
      for (int i = 0; i < objectList.size(); i++)
      {
         shared_ptr<NetObj> object = FindObjectById(objectList.get(i));
         if (object == nullptr)
         {
            rcc = RCC_INVALID_OBJECT_ID;
            break;
         }
         if (!object->checkAccessRights(m_userId, OBJECT_ACCESS_READ))
         {
            rcc = RCC_ACCESS_DENIED;
            writeAuditLog(AUDIT_SYSCFG, false, objectList.get(i), _T("Access denied on user support application notification creation"));
            break;
         }
      }
      if (rcc == RCC_SUCCESS)
      {
         TCHAR tmp[MAX_USER_AGENT_MESSAGE_SIZE];
         UserAgentNotificationItem *uan = CreateNewUserAgentNotification(request.getFieldAsString(VID_UA_NOTIFICATION_BASE, tmp, MAX_USER_AGENT_MESSAGE_SIZE),
               objectList, request.getFieldAsTime(VID_UA_NOTIFICATION_BASE + 2), request.getFieldAsTime(VID_UA_NOTIFICATION_BASE + 3),
               request.getFieldAsBoolean(VID_UA_NOTIFICATION_BASE + 4), m_userId);
         json_t *objData = uan->toJson();
         WriteAuditLogWithJsonValues(AUDIT_OBJECTS, true, m_userId, m_workstation, m_id, uan->getId(), nullptr, objData,
               _T("User support application notification %d created"), uan->getId());
         json_decref(objData);
         uan->decRefCount();
      }
      response.setField(VID_RCC, rcc);
   }
   else
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
      writeAuditLog(AUDIT_SYSCFG, false, 0, _T("Access denied on user support application notification creation"));
   }

   sendMessage(response);
}

/**
 * Recall user user message
 */
void ClientSession::recallUserAgentNotification(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   if (m_systemAccessRights & SYSTEM_ACCESS_UA_NOTIFICATIONS)
   {
      g_userAgentNotificationListMutex.lock();
      int base = VID_UA_NOTIFICATION_BASE;
      UserAgentNotificationItem *uan = nullptr;
      uint32_t objectId = request.getFieldAsUInt32(VID_OBJECT_ID);
      for(int i = 0; i < g_userAgentNotificationList.size(); i++, base+=10)
      {
         UserAgentNotificationItem *tmp = g_userAgentNotificationList.get(i);
         if(tmp->getId() == objectId)
         {
            if(!tmp->isRecalled() && (tmp->getStartTime() != 0))
            {
               tmp->recall();
               uan = tmp;
               uan->incRefCount();
            }
            break;
         }
      }
      g_userAgentNotificationListMutex.unlock();

      if (uan != nullptr)
      {
         json_t *objData = uan->toJson();
         WriteAuditLogWithJsonValues(AUDIT_OBJECTS, true, m_userId, m_workstation, m_id, uan->getId(), nullptr, objData,
            _T("User support application notification %d recalled"), uan->getId());
         json_decref(objData);
         ThreadPoolExecute(g_clientThreadPool, uan, &UserAgentNotificationItem::processUpdate);
         NotifyClientSessions(NX_NOTIFY_USER_AGENT_MESSAGE_CHANGED, (UINT32)uan->getId());
         response.setField(VID_RCC, RCC_SUCCESS);
      }
      else
      {
         response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
      writeAuditLog(AUDIT_SYSCFG, false, 0, _T("Access denied on user support application notification recall"));
   }

   sendMessage(response);
}

/**
 * Get notification channel
 */
void ClientSession::getNotificationChannels(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   if (m_systemAccessRights & SYSTEM_ACCESS_SERVER_CONFIG)
   {
      GetNotificationChannels(&response);
      response.setField(VID_RCC, RCC_SUCCESS);
   }
   else
   {
      writeAuditLog(AUDIT_SYSCFG, false, 0, _T("Access denied on reading notification channel list"));
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }
   sendMessage(response);
}

/**
 * Add notification channel
 */
void ClientSession::addNotificationChannel(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   if (m_systemAccessRights & SYSTEM_ACCESS_SERVER_CONFIG)
   {
      TCHAR name[MAX_OBJECT_NAME];
      request.getFieldAsString(VID_NAME, name, MAX_OBJECT_NAME);
      if (name[0] != 0)
      {
         TCHAR driverName[MAX_OBJECT_NAME];
         request.getFieldAsString(VID_DRIVER_NAME, driverName, MAX_OBJECT_NAME);
         if (driverName[0] != 0)
         {
            if (!IsNotificationChannelExists(name))
            {
               TCHAR description[MAX_NC_DESCRIPTION];
               request.getFieldAsString(VID_DESCRIPTION, description, MAX_NC_DESCRIPTION);
               char *configuration = request.getFieldAsMBString(VID_XML_CONFIG, nullptr, 0);
               CreateNotificationChannel(name, description, driverName, configuration);
               response.setField(VID_RCC, RCC_SUCCESS);
               NotifyClientSessions(NX_NOTIFY_NC_CHANNEL_CHANGED, 0);
               writeAuditLog(AUDIT_SYSCFG, true, 0, _T("Created new notification channel %s"), name);
            }
            else
            {
               response.setField(VID_RCC, RCC_CHANNEL_ALREADY_EXIST);
            }
         }
         else
         {
            response.setField(VID_RCC, RCC_INVALID_DRIVER_NAME);
         }
      }
      else
      {
         response.setField(VID_RCC, RCC_INVALID_CHANNEL_NAME);
      }
   }
   else
   {
      writeAuditLog(AUDIT_SYSCFG, false, 0, _T("Access denied on new notification channel creation"));
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }
   sendMessage(&response);
}

/**
 * Update notificaiton channel
 */
void ClientSession::updateNotificationChannel(const NXCPMessage& request)
{
   NXCPMessage msg;
   msg.setCode(CMD_REQUEST_COMPLETED);
   msg.setId(request.getId());
   if (m_systemAccessRights & SYSTEM_ACCESS_SERVER_CONFIG)
   {
      TCHAR name[MAX_OBJECT_NAME];
      request.getFieldAsString(VID_NAME, name, MAX_OBJECT_NAME);
      if (name[0] != 0)
      {
         TCHAR driverName[MAX_OBJECT_NAME];
         request.getFieldAsString(VID_DRIVER_NAME, driverName, MAX_OBJECT_NAME);
         if (driverName[0] != 0)
         {
            if (IsNotificationChannelExists(name))
            {
               if (!IsNotificationChannelProvidedByChatBot(name))
               {
                  TCHAR description[MAX_NC_DESCRIPTION];
                  request.getFieldAsString(VID_DESCRIPTION, description, MAX_NC_DESCRIPTION);
                  char *configuration = request.getFieldAsMBString(VID_XML_CONFIG, nullptr, 0);
                  UpdateNotificationChannel(name, description, driverName, configuration);
                  msg.setField(VID_RCC, RCC_SUCCESS);
                  NotifyClientSessions(NX_NOTIFY_NC_CHANNEL_CHANGED, 0);
                  MemFree(configuration);
                  writeAuditLog(AUDIT_SYSCFG, true, 0, _T("Updated configuration of notification channel %s"), name);
               }
               else
               {
                  msg.setField(VID_RCC, RCC_CHANNEL_PROVIDED_BY_CHAT_BOT);
               }
            }
            else
            {
               msg.setField(VID_RCC, RCC_NO_CHANNEL_NAME);
            }
         }
         else
         {
            msg.setField(VID_RCC, RCC_INVALID_DRIVER_NAME);
         }
      }
      else
      {
         msg.setField(VID_RCC, RCC_INVALID_CHANNEL_NAME);
      }
   }
   else
   {
      writeAuditLog(AUDIT_SYSCFG, false, 0, _T("Access denied on notification channel update"));
      msg.setField(VID_RCC, RCC_ACCESS_DENIED);
   }
   sendMessage(&msg);

}

/**
 * Remove notification channel
 */
void ClientSession::removeNotificationChannel(const NXCPMessage& request)
{
   NXCPMessage msg;
   msg.setCode(CMD_REQUEST_COMPLETED);
   msg.setId(request.getId());
   if (m_systemAccessRights & SYSTEM_ACCESS_SERVER_CONFIG)
   {
      TCHAR name[MAX_OBJECT_NAME];
      request.getFieldAsString(VID_NAME, name, MAX_OBJECT_NAME);
      if (IsNotificationChannelProvidedByChatBot(name))
      {
         msg.setField(VID_RCC, RCC_CHANNEL_PROVIDED_BY_CHAT_BOT);
      }
      else if (!CheckChannelIsUsedInAction(name))
      {
         if (DeleteNotificationChannel(name))
         {
            NotifyClientSessions(NX_NOTIFY_NC_CHANNEL_CHANGED, 0);
            msg.setField(VID_RCC, RCC_SUCCESS);
            writeAuditLog(AUDIT_SYSCFG, true, 0, _T("Notification channel %s deleted"), name);
         }
         else
         {
            msg.setField(VID_RCC, RCC_NO_CHANNEL_NAME);
         }
      }
      else
      {
         msg.setField(VID_RCC, RCC_CHANNEL_IN_USE);
      }
   }
   else
   {
      writeAuditLog(AUDIT_SYSCFG, false, 0, _T("Access denied on notification channel deletion"));
      msg.setField(VID_RCC, RCC_ACCESS_DENIED);
   }
   sendMessage(&msg);
}

/**
 * Rename notification channel
 */
void ClientSession::renameNotificationChannel(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   if (m_systemAccessRights & SYSTEM_ACCESS_SERVER_CONFIG)
   {
      TCHAR *name = request.getFieldAsString(VID_NAME);
      if (name[0] != 0)
      {
         if (IsNotificationChannelExists(name))
         {
            if (!IsNotificationChannelProvidedByChatBot(name))
            {
               TCHAR *newName = request.getFieldAsString(VID_NEW_NAME);
               if (!IsNotificationChannelExists(newName))
               {
                  writeAuditLog(AUDIT_SYSCFG, true, 0, _T("Notification channel %s renamed to %s"), name, newName);
                  RenameNotificationChannel(name, newName); //will release names
                  response.setField(VID_RCC, RCC_SUCCESS);
               }
               else
               {
                  MemFree(name);
                  MemFree(newName);
                  response.setField(VID_RCC, RCC_CHANNEL_ALREADY_EXIST);
               }
            }
            else
            {
               MemFree(name);
               response.setField(VID_RCC, RCC_CHANNEL_PROVIDED_BY_CHAT_BOT);
            }
         }
         else
         {
            MemFree(name);
            response.setField(VID_RCC, RCC_NO_CHANNEL_NAME);
         }
      }
      else
      {
         MemFree(name);
         response.setField(VID_RCC, RCC_INVALID_CHANNEL_NAME);
      }
   }
   else
   {
      writeAuditLog(AUDIT_SYSCFG, false, 0, _T("Access denied on notification channel rename"));
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }
   sendMessage(response);
}

/**
 * Clear notification channel queue
 */
void ClientSession::clearNotificationChannelQueue(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   if (m_systemAccessRights & SYSTEM_ACCESS_SERVER_CONFIG)
   {
      TCHAR name[MAX_OBJECT_NAME];
      request.getFieldAsString(VID_NAME, name, MAX_OBJECT_NAME);
      if (IsNotificationChannelExists(name))
      {
         response.setField(VID_RCC, ClearNotificationChannelQueue(name) ? RCC_SUCCESS : RCC_INVALID_CHANNEL_NAME);
         writeAuditLog(AUDIT_SYSCFG, true, 0, _T("Cleared notification channel \"%s\" queue"), name);
      }
      else
      {
         response.setField(VID_RCC, RCC_NO_CHANNEL_NAME);
      }
   }
   else
   {
      writeAuditLog(AUDIT_SYSCFG, false, 0, _T("Access denied on clearing notification channel queue"));
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }
   sendMessage(response);
}

/**
 * Get list of available notification drivers
 */
void ClientSession::getNotificationDrivers(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   if (m_systemAccessRights & SYSTEM_ACCESS_SERVER_CONFIG)
   {
      GetNotificationDrivers(&response);
      response.setField(VID_RCC, RCC_SUCCESS);
   }
   else
   {
      writeAuditLog(AUDIT_SYSCFG, false, 0, _T("Access denied on reading notification driver list"));
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }
   sendMessage(response);
}

/**
 * Get event forwarders
 */
void ClientSession::getEventForwarders(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   if (m_systemAccessRights & SYSTEM_ACCESS_SERVER_CONFIG)
   {
      GetEventForwarders(&response);
      response.setField(VID_RCC, RCC_SUCCESS);
   }
   else
   {
      writeAuditLog(AUDIT_SYSCFG, false, 0, _T("Access denied on reading event forwarder list"));
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }
   sendMessage(response);
}

/**
 * Add event forwarder
 */
void ClientSession::addEventForwarder(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   if (m_systemAccessRights & SYSTEM_ACCESS_SERVER_CONFIG)
   {
      wchar_t name[MAX_OBJECT_NAME];
      request.getFieldAsString(VID_NAME, name, MAX_OBJECT_NAME);
      if (name[0] != 0)
      {
         wchar_t driverName[MAX_OBJECT_NAME];
         request.getFieldAsString(VID_DRIVER_NAME, driverName, MAX_OBJECT_NAME);
         if (driverName[0] != 0)
         {
            if (!IsEventForwarderExists(name))
            {
               wchar_t description[MAX_NC_DESCRIPTION];
               request.getFieldAsString(VID_DESCRIPTION, description, MAX_NC_DESCRIPTION);
               json_t *configuration = request.getFieldAsJson(VID_XML_CONFIG);
               CreateEventForwarder(name, description, driverName, configuration);
               response.setField(VID_RCC, RCC_SUCCESS);
               NotifyClientSessions(NX_NOTIFY_EVENT_FORWARDER_CHANGED, 0);
               writeAuditLog(AUDIT_SYSCFG, true, 0, _T("Created new event forwarder %s"), name);
            }
            else
            {
               response.setField(VID_RCC, RCC_CHANNEL_ALREADY_EXIST);
            }
         }
         else
         {
            response.setField(VID_RCC, RCC_INVALID_DRIVER_NAME);
         }
      }
      else
      {
         response.setField(VID_RCC, RCC_INVALID_CHANNEL_NAME);
      }
   }
   else
   {
      writeAuditLog(AUDIT_SYSCFG, false, 0, _T("Access denied on new event forwarder creation"));
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }
   sendMessage(response);
}

/**
 * Update event forwarder
 */
void ClientSession::updateEventForwarder(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   if (m_systemAccessRights & SYSTEM_ACCESS_SERVER_CONFIG)
   {
      wchar_t name[MAX_OBJECT_NAME];
      request.getFieldAsString(VID_NAME, name, MAX_OBJECT_NAME);
      if (name[0] != 0)
      {
         wchar_t driverName[MAX_OBJECT_NAME];
         request.getFieldAsString(VID_DRIVER_NAME, driverName, MAX_OBJECT_NAME);
         if (driverName[0] != 0)
         {
            if (IsEventForwarderExists(name))
            {
               wchar_t description[MAX_NC_DESCRIPTION];
               request.getFieldAsString(VID_DESCRIPTION, description, MAX_NC_DESCRIPTION);
               json_t *configuration = request.getFieldAsJson(VID_XML_CONFIG);
               UpdateEventForwarder(name, description, driverName, configuration);
               response.setField(VID_RCC, RCC_SUCCESS);
               NotifyClientSessions(NX_NOTIFY_EVENT_FORWARDER_CHANGED, 0);
               writeAuditLog(AUDIT_SYSCFG, true, 0, _T("Updated configuration of event forwarder %s"), name);
            }
            else
            {
               response.setField(VID_RCC, RCC_NO_CHANNEL_NAME);
            }
         }
         else
         {
            response.setField(VID_RCC, RCC_INVALID_DRIVER_NAME);
         }
      }
      else
      {
         response.setField(VID_RCC, RCC_INVALID_CHANNEL_NAME);
      }
   }
   else
   {
      writeAuditLog(AUDIT_SYSCFG, false, 0, _T("Access denied on event forwarder update"));
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }
   sendMessage(response);
}

/**
 * Remove event forwarder
 */
void ClientSession::removeEventForwarder(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   if (m_systemAccessRights & SYSTEM_ACCESS_SERVER_CONFIG)
   {
      wchar_t name[MAX_OBJECT_NAME];
      request.getFieldAsString(VID_NAME, name, MAX_OBJECT_NAME);
      if (!CheckForwarderIsUsedInAction(name))
      {
         if (DeleteEventForwarder(name))
         {
            NotifyClientSessions(NX_NOTIFY_EVENT_FORWARDER_CHANGED, 0);
            response.setField(VID_RCC, RCC_SUCCESS);
            writeAuditLog(AUDIT_SYSCFG, true, 0, _T("Event forwarder %s deleted"), name);
         }
         else
         {
            response.setField(VID_RCC, RCC_NO_CHANNEL_NAME);
         }
      }
      else
      {
         response.setField(VID_RCC, RCC_CHANNEL_IN_USE);
      }
   }
   else
   {
      writeAuditLog(AUDIT_SYSCFG, false, 0, _T("Access denied on event forwarder deletion"));
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }
   sendMessage(response);
}

/**
 * Rename event forwarder
 */
void ClientSession::renameEventForwarder(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   if (m_systemAccessRights & SYSTEM_ACCESS_SERVER_CONFIG)
   {
      wchar_t *name = request.getFieldAsString(VID_NAME);
      if ((name != nullptr) && (name[0] != 0))
      {
         if (IsEventForwarderExists(name))
         {
            wchar_t *newName = request.getFieldAsString(VID_NEW_NAME);
            if (!IsEventForwarderExists(newName))
            {
               writeAuditLog(AUDIT_SYSCFG, true, 0, _T("Event forwarder %s renamed to %s"), name, newName);
               RenameEventForwarder(name, newName); // releases name and newName
               response.setField(VID_RCC, RCC_SUCCESS);
            }
            else
            {
               MemFree(name);
               MemFree(newName);
               response.setField(VID_RCC, RCC_CHANNEL_ALREADY_EXIST);
            }
         }
         else
         {
            MemFree(name);
            response.setField(VID_RCC, RCC_NO_CHANNEL_NAME);
         }
      }
      else
      {
         MemFree(name);
         response.setField(VID_RCC, RCC_INVALID_CHANNEL_NAME);
      }
   }
   else
   {
      writeAuditLog(AUDIT_SYSCFG, false, 0, _T("Access denied on event forwarder rename"));
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }
   sendMessage(response);
}

/**
 * Read chat bot user mappings from request message
 */
static void ReadChatBotUserMappings(const NXCPMessage& request, StructArray<ChatBotUserMapping> *mappings)
{
   int count = request.getFieldAsInt32(VID_NUM_RECORDS);
   uint32_t fieldId = VID_ELEMENT_LIST_BASE;
   for(int i = 0; i < count; i++)
   {
      ChatBotUserMapping *m = mappings->addPlaceholder();
      memset(m, 0, sizeof(ChatBotUserMapping));
      request.getFieldAsUtf8String(fieldId++, m->peerId, sizeof(m->peerId));
      m->userId = request.getFieldAsUInt32(fieldId++);
   }
}

/**
 * Get list of configured chat bots
 */
void ClientSession::getChatBots(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   if (m_systemAccessRights & SYSTEM_ACCESS_SERVER_CONFIG)
   {
      GetChatBots(&response);
      response.setField(VID_RCC, RCC_SUCCESS);
   }
   else
   {
      writeAuditLog(AUDIT_SYSCFG, false, 0, L"Access denied on reading chat bot list");
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }
   sendMessage(response);
}

/**
 * Create chat bot
 */
void ClientSession::createChatBot(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   if (m_systemAccessRights & SYSTEM_ACCESS_SERVER_CONFIG)
   {
      wchar_t name[MAX_OBJECT_NAME];
      request.getFieldAsString(VID_NAME, name, MAX_OBJECT_NAME);
      if (name[0] != 0)
      {
         wchar_t driverName[MAX_OBJECT_NAME];
         request.getFieldAsString(VID_DRIVER_NAME, driverName, MAX_OBJECT_NAME);
         if (driverName[0] != 0)
         {
            wchar_t description[MAX_NC_DESCRIPTION];
            request.getFieldAsString(VID_DESCRIPTION, description, MAX_NC_DESCRIPTION);
            char *configuration = request.getFieldAsUtf8String(VID_XML_CONFIG);
            uint32_t idleTimeout = request.getFieldAsUInt32(VID_TIMEOUT);
            char providerSlot[32];
            providerSlot[0] = 0;
            request.getFieldAsUtf8String(VID_AI_MODEL_SLOT, providerSlot, sizeof(providerSlot));
            StructArray<ChatBotUserMapping> mappings;
            ReadChatBotUserMappings(request, &mappings);
            uint32_t rcc = CreateChatBot(name, description, driverName, configuration, idleTimeout, providerSlot, mappings);
            response.setField(VID_RCC, rcc);
            if (rcc == RCC_SUCCESS)
               writeAuditLog(AUDIT_SYSCFG, true, 0, L"Created new chat bot %s", name);
         }
         else
         {
            response.setField(VID_RCC, RCC_INVALID_DRIVER_NAME);
         }
      }
      else
      {
         response.setField(VID_RCC, RCC_INVALID_CHANNEL_NAME);
      }
   }
   else
   {
      writeAuditLog(AUDIT_SYSCFG, false, 0, L"Access denied on new chat bot creation");
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }
   sendMessage(response);
}

/**
 * Update chat bot
 */
void ClientSession::updateChatBot(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   if (m_systemAccessRights & SYSTEM_ACCESS_SERVER_CONFIG)
   {
      wchar_t name[MAX_OBJECT_NAME];
      request.getFieldAsString(VID_NAME, name, MAX_OBJECT_NAME);
      if (name[0] != 0)
      {
         wchar_t driverName[MAX_OBJECT_NAME];
         request.getFieldAsString(VID_DRIVER_NAME, driverName, MAX_OBJECT_NAME);
         if (driverName[0] != 0)
         {
            wchar_t description[MAX_NC_DESCRIPTION];
            request.getFieldAsString(VID_DESCRIPTION, description, MAX_NC_DESCRIPTION);
            char *configuration = request.getFieldAsUtf8String(VID_XML_CONFIG);
            uint32_t idleTimeout = request.getFieldAsUInt32(VID_TIMEOUT);
            char providerSlot[32];
            providerSlot[0] = 0;
            request.getFieldAsUtf8String(VID_AI_MODEL_SLOT, providerSlot, sizeof(providerSlot));
            StructArray<ChatBotUserMapping> mappings;
            ReadChatBotUserMappings(request, &mappings);
            uint32_t rcc = UpdateChatBot(name, description, driverName, configuration, idleTimeout, providerSlot, mappings);
            response.setField(VID_RCC, rcc);
            if (rcc == RCC_SUCCESS)
               writeAuditLog(AUDIT_SYSCFG, true, 0, L"Updated configuration of chat bot %s", name);
         }
         else
         {
            response.setField(VID_RCC, RCC_INVALID_DRIVER_NAME);
         }
      }
      else
      {
         response.setField(VID_RCC, RCC_INVALID_CHANNEL_NAME);
      }
   }
   else
   {
      writeAuditLog(AUDIT_SYSCFG, false, 0, L"Access denied on chat bot update");
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }
   sendMessage(response);
}

/**
 * Delete chat bot
 */
void ClientSession::deleteChatBot(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   if (m_systemAccessRights & SYSTEM_ACCESS_SERVER_CONFIG)
   {
      wchar_t name[MAX_OBJECT_NAME];
      request.getFieldAsString(VID_NAME, name, MAX_OBJECT_NAME);
      uint32_t rcc = DeleteChatBot(name);
      response.setField(VID_RCC, rcc);
      if (rcc == RCC_SUCCESS)
         writeAuditLog(AUDIT_SYSCFG, true, 0, L"Chat bot %s deleted", name);
   }
   else
   {
      writeAuditLog(AUDIT_SYSCFG, false, 0, L"Access denied on chat bot deletion");
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }
   sendMessage(response);
}

/**
 * Rename chat bot
 */
void ClientSession::renameChatBot(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   if (m_systemAccessRights & SYSTEM_ACCESS_SERVER_CONFIG)
   {
      wchar_t name[MAX_OBJECT_NAME], newName[MAX_OBJECT_NAME];
      request.getFieldAsString(VID_NAME, name, MAX_OBJECT_NAME);
      request.getFieldAsString(VID_NEW_NAME, newName, MAX_OBJECT_NAME);
      if ((name[0] != 0) && (newName[0] != 0))
      {
         uint32_t rcc = RenameChatBot(name, newName);
         response.setField(VID_RCC, rcc);
         if (rcc == RCC_SUCCESS)
            writeAuditLog(AUDIT_SYSCFG, true, 0, L"Chat bot %s renamed to %s", name, newName);
      }
      else
      {
         response.setField(VID_RCC, RCC_INVALID_CHANNEL_NAME);
      }
   }
   else
   {
      writeAuditLog(AUDIT_SYSCFG, false, 0, L"Access denied on chat bot rename");
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }
   sendMessage(response);
}

/**
 * Get list of available chat bot drivers
 */
void ClientSession::getChatBotDrivers(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   if (m_systemAccessRights & SYSTEM_ACCESS_SERVER_CONFIG)
   {
      GetChatBotDrivers(&response);
      response.setField(VID_RCC, RCC_SUCCESS);
   }
   else
   {
      writeAuditLog(AUDIT_SYSCFG, false, 0, L"Access denied on reading chat bot driver list");
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }
   sendMessage(response);
}

/**
 * Get list of available event forwarder drivers
 */
void ClientSession::getEventForwarderDrivers(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   if (m_systemAccessRights & SYSTEM_ACCESS_SERVER_CONFIG)
   {
      GetEventForwarderDrivers(&response);
      response.setField(VID_RCC, RCC_SUCCESS);
   }
   else
   {
      writeAuditLog(AUDIT_SYSCFG, false, 0, _T("Access denied on reading event forwarder driver list"));
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }
   sendMessage(response);
}

/**
 * Start active discovery with provided range
 */
void ClientSession::startActiveDiscovery(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   if (m_systemAccessRights & SYSTEM_ACCESS_SCAN_NETWORK)
   {
      int count = request.getFieldAsInt32(VID_NUM_RECORDS);
      if (count > 0)
      {
         UINT32 fieldId = VID_ADDR_LIST_BASE;
         ObjectArray<InetAddressListElement> *addressList = new ObjectArray<InetAddressListElement>(0, 16, Ownership::True);
         StringBuffer ranges;
         for (int i = 0; i < count; i++, fieldId += 10)
         {
            if (ranges.length() > 0)
               ranges.append(_T(", "));
            InetAddressListElement *el = new InetAddressListElement(request, fieldId);
            addressList->add(el);
            ranges.append(el->toString());
         }

         ThreadPoolExecute(g_clientThreadPool, StartManualActiveDiscovery, addressList);
         WriteAuditLog(AUDIT_NETWORK, true, m_userId, m_workstation, m_id, 0, _T("Manual active discovery started for ranges: %s"), (const TCHAR *)ranges);
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
      WriteAuditLog(AUDIT_NETWORK, false, m_userId, m_workstation, m_id, 0, _T("Access denied on manual active discovery"));
   }

   sendMessage(response);
}

/**
 * Interactive network range scan. Validates the request, builds an
 * InteractiveScanContext with an NXCP-streaming emitter, and delegates to
 * ScanNetworkRangeInteractive in the discovery layer. The scan logic itself
 * is transport-agnostic so it can also be driven from the REST API.
 */
void ClientSession::scanNetworkRange(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   if (!(m_systemAccessRights & SYSTEM_ACCESS_SCAN_NETWORK))
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
      writeAuditLog(AUDIT_NETWORK, false, 0, L"Access denied on network range scan");
      sendMessage(response);
      return;
   }

   InetAddressListElement range(request, VID_IP_ADDRESS_LIST_BASE);
   if ((range.getZoneUIN() != 0) && (FindZoneByUIN(range.getZoneUIN()) == nullptr))
   {
      response.setField(VID_RCC, RCC_INVALID_ZONE_ID);
      sendMessage(response);
      return;
   }

   InetAddress start;
   InetAddress end;
   if (range.getType() == InetAddressListElement_RANGE)
   {
      start = range.getBaseAddress();
      end = range.getEndAddress();
   }
   else
   {
      start = range.getBaseAddress().getSubnetAddress();
      end = range.getBaseAddress().getSubnetBroadcast();
   }

   if (!start.isValid() || !end.isValid() || (start.getFamily() != AF_INET) || (end.getFamily() != AF_INET))
   {
      response.setField(VID_RCC, RCC_INVALID_IP_ADDR);
      response.setField(VID_ERROR_TEXT, L"Only IPv4 ranges are supported");
      sendMessage(response);
      return;
   }

   uint32_t startV4 = start.getAddressV4();
   uint32_t endV4 = end.getAddressV4();
   if ((startV4 > endV4) || end.isBroadcast() || start.isAnyLocal())
   {
      response.setField(VID_RCC, RCC_INVALID_ARGUMENT);
      response.setField(VID_ERROR_TEXT, L"Invalid address range");
      sendMessage(response);
      return;
   }

   uint32_t rangeSize = endV4 - startV4 + 1;
   static const uint32_t MAX_SCAN_RANGE = 65536;
   if (rangeSize > MAX_SCAN_RANGE)
   {
      response.setField(VID_RCC, RCC_INVALID_ARGUMENT);
      wchar_t errText[256];
      nx_swprintf(errText, 256, L"Range size %u exceeds maximum of %u addresses", rangeSize, MAX_SCAN_RANGE);
      response.setField(VID_ERROR_TEXT, errText);
      sendMessage(response);
      return;
   }

   InteractiveScanContext context;
   context.startAddress = start;
   context.endAddress = end;
   context.zoneUIN = range.getZoneUIN();
   context.flags = request.getFieldAsUInt32(VID_FLAGS);

   int portCount = request.getFieldAsInt32(VID_NUM_ELEMENTS);
   uint32_t fieldId = VID_ELEMENT_LIST_BASE;
   for(int i = 0; i < portCount; i++)
   {
      uint16_t port = static_cast<uint16_t>(request.getFieldAsUInt32(fieldId++));
      if (port != 0)
         context.tcpPorts.add(port);
   }

   uint32_t requestId = request.getId();
   context.emitter = [this, requestId](const InetAddress& addr, const InteractiveScanRecord& record)
   {
      NXCPMessage msg(CMD_RANGE_SCAN_RESULT, requestId);
      msg.setField(VID_IP_ADDRESS, addr);
      msg.setField(VID_FLAGS, record.protocolFlags);
      if (record.nodeId != 0)
         msg.setField(VID_NODE_ID, record.nodeId);
      if (record.rtt != 0)
         msg.setField(VID_RESPONSE_TIME, record.rtt);
      if (record.agentPort != 0)
         msg.setField(VID_AGENT_PORT, record.agentPort);
      if (record.snmpVersion >= 0)
         msg.setField(VID_SNMP_VERSION, record.snmpVersion);
      if (!record.openTcpPorts.isEmpty())
      {
         msg.setField(VID_NUM_ELEMENTS, record.openTcpPorts.size());
         uint32_t portField = VID_ELEMENT_LIST_BASE;
         for(int i = 0; i < record.openTcpPorts.size(); i++)
            msg.setField(portField++, record.openTcpPorts.get(i));
      }
      sendMessage(msg);
   };
   context.cancelCheck = [this]() { return isTerminated(); };

   uint32_t scanErrorRcc = RCC_SUCCESS;
   context.errorReporter = [&scanErrorRcc](uint32_t rcc) { scanErrorRcc = rcc; };

   IntegerArray<uint32_t> scanWarnings;  // (probe flag, RCC) pairs
   context.warningReporter = [&scanWarnings](uint32_t probe, uint32_t rcc)
   {
      scanWarnings.add(probe);
      scanWarnings.add(rcc);
   };

   writeAuditLog(AUDIT_NETWORK, true, 0,
         L"Network range scan started: %s - %s (zone=%d, %llu addresses, flags=0x%04x, %d TCP ports)",
         start.toString().cstr(), end.toString().cstr(), context.zoneUIN,
         static_cast<unsigned long long>(rangeSize), context.flags, context.tcpPorts.size());
   debugPrintf(4, L"Network range scan %s - %s (zone=%d, %u addresses)", start.toString().cstr(), end.toString().cstr(), context.zoneUIN, rangeSize);

   uint32_t reportedHosts = 0;
   ScanNetworkRangeInteractive(context, &reportedHosts);

   NXCPMessage terminator(CMD_RANGE_SCAN_RESULT, requestId);
   terminator.setEndOfSequence();
   sendMessage(terminator);

   if (scanErrorRcc != RCC_SUCCESS)
   {
      response.setField(VID_RCC, scanErrorRcc);
   }
   else
   {
      response.setField(VID_RCC, RCC_SUCCESS);
      response.setField(VID_NUM_RECORDS, reportedHosts);
      response.setField(VID_NUM_ELEMENTS, rangeSize);
      response.setField(VID_NUM_WARNINGS, static_cast<uint32_t>(scanWarnings.size() / 2));
      uint32_t warningFieldId = VID_WARNING_LIST_BASE;
      for(int i = 0; i < scanWarnings.size(); i += 2)
      {
         response.setField(warningFieldId++, scanWarnings.get(i));      // probe flag
         response.setField(warningFieldId++, scanWarnings.get(i + 1));  // RCC
      }
   }
   sendMessage(response);

   debugPrintf(4, L"Network range scan finished: %u hosts reported across %u addresses%s", reportedHosts, rangeSize, isTerminated() ? L" (session terminating)" : L"");
}

/**
 * Get physical links
 */
void ClientSession::getPhysicalLinks(const NXCPMessage& request)
{
   NXCPMessage msg(CMD_REQUEST_COMPLETED, request.getId());
   bool success = true;
   shared_ptr<NetObj> object = FindObjectById(request.getFieldAsInt32(VID_OBJECT_ID));
   if(request.isFieldExist(VID_OBJECT_ID)) //Field won't exist if we need full list
   {
      if (object == nullptr)
      {
         msg.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
         success = false;
      }
      else if (!object->checkAccessRights(getUserId(), OBJECT_ACCESS_READ))
      {
         WriteAuditLog(AUDIT_SYSCFG, false, m_userId, m_workstation, m_id, object->getId(), _T("Access denied on object read"));
         msg.setField(VID_RCC, RCC_ACCESS_DENIED);
         success = false;
      }
   }

   if (success)
   {
      GetObjectPhysicalLinks(object.get(), getUserId(), request.getFieldAsInt32(VID_PATCH_PANNEL_ID), &msg);
      msg.setField(VID_RCC, RCC_SUCCESS);
   }

   sendMessage(&msg);
}

/**
 * Create or modify physical link
 */
void ClientSession::updatePhysicalLink(const NXCPMessage& request)
{
   NXCPMessage msg(CMD_REQUEST_COMPLETED, request.getId());

   uint32_t rcc = AddPhysicalLink(request, getUserId());
   if (rcc == RCC_SUCCESS)
   {
      msg.setField(VID_RCC, RCC_SUCCESS);
      WriteAuditLog(AUDIT_SYSCFG, true, m_userId, m_workstation, m_id, 0, _T("Physical link [%u] updated"), request.getFieldAsUInt32(VID_OBJECT_LINKS_BASE));
   }
   else if (rcc == RCC_ACCESS_DENIED)
   {
      WriteAuditLog(AUDIT_SYSCFG, false, m_userId, m_workstation, m_id, 0, _T("Access denied on physical link [%u] update"), request.getFieldAsUInt32(VID_OBJECT_LINKS_BASE));
      msg.setField(VID_RCC, RCC_ACCESS_DENIED);
   }
   else
   {
      msg.setField(VID_RCC, rcc);
   }

   sendMessage(&msg);
}

/**
 * Delete physical link
 */
void ClientSession::deletePhysicalLink(const NXCPMessage& request)
{
   NXCPMessage msg(CMD_REQUEST_COMPLETED, request.getId());

   if (DeletePhysicalLink(request.getFieldAsUInt32(VID_PHYSICAL_LINK_ID), getUserId()))
   {
      WriteAuditLog(AUDIT_SYSCFG, true, m_userId, m_workstation, m_id, 0, _T("Physical link [%u] deleted"), request.getFieldAsUInt32(VID_PHYSICAL_LINK_ID));
      msg.setField(VID_RCC, RCC_SUCCESS);
   }
   else
   {
      WriteAuditLog(AUDIT_SYSCFG, false, m_userId, m_workstation, m_id, 0, _T("Access denied on physical link [%u] delete"), request.getFieldAsUInt32(VID_PHYSICAL_LINK_ID));
      msg.setField(VID_RCC, RCC_ACCESS_DENIED);
   }

   sendMessage(&msg);
}

/**
 * Get configured web service definitions
 */
void ClientSession::getWebServices(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   if (m_systemAccessRights & SYSTEM_ACCESS_WEB_SERVICE_DEFINITIONS)
   {
      SharedObjectArray<WebServiceDefinition> *definitions = GetWebServiceDefinitions();

      response.setField(VID_RCC, RCC_SUCCESS);
      response.setField(VID_NUM_ELEMENTS, definitions->size());
      sendMessage(&response);

      response.setCode(CMD_WEB_SERVICE_DEFINITION);
      for(int i = 0; i < definitions->size(); i++)
      {
         response.deleteAllFields();
         definitions->get(i)->fillMessage(&response);
         sendMessage(&response);
      }

      delete definitions;
   }
   else
   {
      WriteAuditLog(AUDIT_SYSCFG, false, m_userId, m_workstation, m_id, 0, _T("Access denied on reading configured web service definitions"));
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
      sendMessage(&response);
   }
}

/**
 * Modify web service definition
 */
void ClientSession::modifyWebService(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   if (m_systemAccessRights & SYSTEM_ACCESS_WEB_SERVICE_DEFINITIONS)
   {
      SharedString name = request.getFieldAsSharedString(VID_NAME);
      uint32_t rcc;
      auto existing = FindWebServiceDefinition(name);
      if (existing != nullptr && request.getFieldAsUInt32(VID_WEBSVC_ID) != existing->getId()) //Prevent new web service definition creation with the same name
      {
         rcc = RCC_NAME_ALEARDY_EXISTS;
      }
      else
      {
         auto definition = make_shared<WebServiceDefinition>(request);
         rcc = ModifyWebServiceDefinition(definition);
         if (rcc == RCC_SUCCESS)
         {
            response.setField(VID_WEBSVC_ID, definition->getId());
            WriteAuditLog(AUDIT_SYSCFG, true, m_userId, m_workstation, m_id, 0, _T("Web service definition \"%s\" [%u] modified"),
                     definition->getName(), definition->getId());
         }
      }
      response.setField(VID_RCC, rcc);
   }
   else
   {
      WriteAuditLog(AUDIT_SYSCFG, false, m_userId, m_workstation, m_id, 0, _T("Access denied on changing web service definition"));
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }

   sendMessage(&response);
}

/**
 * Delete web service definition
 */
void ClientSession::deleteWebService(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   if (m_systemAccessRights & SYSTEM_ACCESS_WEB_SERVICE_DEFINITIONS)
   {
      uint32_t id = request.getFieldAsUInt32(VID_WEBSVC_ID);
      uint32_t rcc = DeleteWebServiceDefinition(id);
      response.setField(VID_RCC, rcc);
      if (rcc == RCC_SUCCESS)
         WriteAuditLog(AUDIT_SYSCFG, true, m_userId, m_workstation, m_id, 0, _T("Web service definition [%u] deleted"), id);
   }
   else
   {
      WriteAuditLog(AUDIT_SYSCFG, false, m_userId, m_workstation, m_id, 0, _T("Access denied on deleting web service definition"));
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }

   sendMessage(response);
}

/**
 * Get NETCONF query definitions
 */
void ClientSession::getNetconfQueries(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   if (m_systemAccessRights & SYSTEM_ACCESS_WEB_SERVICE_DEFINITIONS)
   {
      SharedObjectArray<NetconfQueryDefinition> *definitions = GetNetconfQueryDefinitions();

      response.setField(VID_RCC, RCC_SUCCESS);
      response.setField(VID_NUM_ELEMENTS, definitions->size());
      sendMessage(&response);

      response.setCode(CMD_NETCONF_QUERY_DEFINITION);
      for(int i = 0; i < definitions->size(); i++)
      {
         response.deleteAllFields();
         definitions->get(i)->fillMessage(&response);
         sendMessage(&response);
      }

      delete definitions;
   }
   else
   {
      WriteAuditLog(AUDIT_SYSCFG, false, m_userId, m_workstation, m_id, 0, L"Access denied on reading configured NETCONF query definitions");
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
      sendMessage(&response);
   }
}

/**
 * Modify NETCONF query definition
 */
void ClientSession::modifyNetconfQuery(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   if (m_systemAccessRights & SYSTEM_ACCESS_WEB_SERVICE_DEFINITIONS)
   {
      SharedString name = request.getFieldAsSharedString(VID_NAME);
      uint32_t rcc;
      auto existing = FindNetconfQueryDefinition(name);
      if ((existing != nullptr) && (request.getFieldAsUInt32(VID_QUERY_ID) != existing->getId()))   // Prevent creation of query definition with duplicate name
      {
         rcc = RCC_NAME_ALEARDY_EXISTS;
      }
      else
      {
         auto definition = make_shared<NetconfQueryDefinition>(request);
         rcc = ModifyNetconfQueryDefinition(definition);
         if (rcc == RCC_SUCCESS)
         {
            response.setField(VID_QUERY_ID, definition->getId());
            WriteAuditLog(AUDIT_SYSCFG, true, m_userId, m_workstation, m_id, 0, L"NETCONF query definition \"%s\" [%u] modified",
                     definition->getName(), definition->getId());
         }
      }
      response.setField(VID_RCC, rcc);
   }
   else
   {
      WriteAuditLog(AUDIT_SYSCFG, false, m_userId, m_workstation, m_id, 0, L"Access denied on changing NETCONF query definition");
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }

   sendMessage(&response);
}

/**
 * Delete NETCONF query definition
 */
void ClientSession::deleteNetconfQuery(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   if (m_systemAccessRights & SYSTEM_ACCESS_WEB_SERVICE_DEFINITIONS)
   {
      uint32_t id = request.getFieldAsUInt32(VID_QUERY_ID);
      uint32_t rcc = DeleteNetconfQueryDefinition(id);
      response.setField(VID_RCC, rcc);
      if (rcc == RCC_SUCCESS)
         WriteAuditLog(AUDIT_SYSCFG, true, m_userId, m_workstation, m_id, 0, L"NETCONF query definition [%u] deleted", id);
   }
   else
   {
      WriteAuditLog(AUDIT_SYSCFG, false, m_userId, m_workstation, m_id, 0, L"Access denied on deleting NETCONF query definition");
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }

   sendMessage(response);
}

/**
 * Get configured object categories
 */
void ClientSession::getObjectCategories(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   ObjectCategoriesToMessage(&response);
   response.setField(VID_RCC, RCC_SUCCESS);
   sendMessage(&response);
}

/**
 * Modify object category
 */
void ClientSession::modifyObjectCategory(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   if (m_systemAccessRights & SYSTEM_ACCESS_OBJECT_CATEGORIES)
   {
      uint32_t categoryId;
      uint32_t rcc = ModifyObjectCategory(request, &categoryId);
      if (rcc == RCC_SUCCESS)
      {
         response.setField(VID_CATEGORY_ID, categoryId);
         shared_ptr<ObjectCategory> category = GetObjectCategory(categoryId);
         writeAuditLog(AUDIT_SYSCFG, true, 0, L"Object category \"%s\" [%u] modified",
                  (category != nullptr) ? category->getName() : L"<unknown>", categoryId);
      }
      response.setField(VID_RCC, rcc);
   }
   else
   {
      writeAuditLog(AUDIT_SYSCFG, false, 0, L"Access denied on changing object category");
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }

   sendMessage(&response);
}

/**
 * Delete object category
 */
void ClientSession::deleteObjectCategory(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   if (m_systemAccessRights & SYSTEM_ACCESS_OBJECT_CATEGORIES)
   {
      uint32_t id = request.getFieldAsUInt32(VID_CATEGORY_ID);
      uint32_t rcc = DeleteObjectCategory(id, request.getFieldAsBoolean(VID_FORCE_DELETE));
      response.setField(VID_RCC, rcc);
      if (rcc == RCC_SUCCESS)
         writeAuditLog(AUDIT_SYSCFG, true, 0, L"Object category [%u] deleted", id);
   }
   else
   {
      writeAuditLog(AUDIT_SYSCFG, false, 0, L"Access denied on deleting object category");
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }

   sendMessage(&response);
}

/**
 * Get configured geo areas
 */
void ClientSession::getGeoAreas(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   GeoAreasToMessage(&response);
   response.setField(VID_RCC, RCC_SUCCESS);
   sendMessage(&response);
}

/**
 * Modify geo area
 */
void ClientSession::modifyGeoArea(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   if (m_systemAccessRights & SYSTEM_ACCESS_MANAGE_GEO_AREAS)
   {
      uint32_t areaId;
      uint32_t rcc = ModifyGeoArea(request, &areaId);
      if (rcc == RCC_SUCCESS)
      {
         response.setField(VID_AREA_ID, areaId);
         shared_ptr<GeoArea> area = GetGeoArea(areaId);
         writeAuditLog(AUDIT_SYSCFG, true, 0, L"Geo area \"%s\" [%u] modified",
                  (area != nullptr) ? area->getName() : L"<unknown>", areaId);
      }
      response.setField(VID_RCC, rcc);
   }
   else
   {
      writeAuditLog(AUDIT_SYSCFG, false, 0, L"Access denied on changing geo area");
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }

   sendMessage(&response);
}

/**
 * Delete geo area
 */
void ClientSession::deleteGeoArea(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   if (m_systemAccessRights & SYSTEM_ACCESS_MANAGE_GEO_AREAS)
   {
      uint32_t id = request.getFieldAsUInt32(VID_AREA_ID);
      uint32_t rcc = DeleteGeoArea(id, request.getFieldAsBoolean(VID_FORCE_DELETE));
      response.setField(VID_RCC, rcc);
      if (rcc == RCC_SUCCESS)
         writeAuditLog(AUDIT_SYSCFG, true, 0, L"Geo area [%u] deleted", id);
   }
   else
   {
      writeAuditLog(AUDIT_SYSCFG, false, 0, L"Access denied on deleting geo area");
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }

   sendMessage(&response);
}

/**
 * Get configured network credentials
 */
void ClientSession::getNetworkCredentials(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   if (request.isFieldExist(VID_ZONE_UIN)) // specific zone
   {
      int32_t zoneUIN = request.getFieldAsInt32(VID_ZONE_UIN);
      shared_ptr<Zone> zone;
      if (zoneUIN != ALL_ZONES)
         zone = FindZoneByUIN(zoneUIN);
      if ((zoneUIN == ALL_ZONES) || (zone != nullptr))
      {
         // Credentials can be read only by users who can change them; well known ports are not secret
         uint64_t requiredAccess = (request.getCode() == CMD_GET_WELL_KNOWN_PORT_LIST) ? OBJECT_ACCESS_READ : OBJECT_ACCESS_MODIFY;
         if (((zoneUIN == ALL_ZONES) && (m_systemAccessRights & SYSTEM_ACCESS_SERVER_CONFIG)) ||
             ((zone != nullptr) && zone->checkAccessRights(m_userId, requiredAccess)))
         {
            TCHAR tag[16];
            switch(request.getCode())
            {
               case CMD_GET_COMMUNITY_LIST:
                  ZoneCommunityListToMessage(zoneUIN, &response);
                  break;
               case CMD_GET_USM_CREDENTIALS:
                  ZoneUsmCredentialsListToMessage(zoneUIN, &response);
                  break;
               case CMD_GET_WELL_KNOWN_PORT_LIST:
                  request.getFieldAsString(VID_TAG, tag, 16);
                  ZoneWellKnownPortListToMessage(tag, zoneUIN, &response);
                  break;
               case CMD_GET_SHARED_SECRET_LIST:
                  ZoneAgentSecretListToMessage(zoneUIN, &response);
                  break;
               case CMD_GET_SSH_CREDENTIALS:
                  ZoneSSHCredentialsListToMessage(zoneUIN, &response);
                  break;
            }
         }
         else
         {
            response.setField(VID_RCC, RCC_ACCESS_DENIED);
            if (zone != nullptr)
               writeAuditLog(AUDIT_OBJECTS, false, zone->getId(), L"Access denied on reading network credentials of zone %s", zone->getName());
         }
      }
      else
      {
         response.setField(VID_RCC, RCC_INVALID_ZONE_ID);
      }
   }
   else  // All zones
   {
      if (m_systemAccessRights & SYSTEM_ACCESS_SERVER_CONFIG)
      {
         TCHAR tag[16];
         switch (request.getCode())
         {
            case CMD_GET_SHARED_SECRET_LIST:
               FullAgentSecretListToMessage(m_userId, &response);
               break;
            case CMD_GET_SSH_CREDENTIALS:
               FullSSHCredentialsListToMessage(m_userId, &response);
               break;
            case CMD_GET_COMMUNITY_LIST:
               FullCommunityListToMessage(m_userId, &response);
               break;
            case CMD_GET_USM_CREDENTIALS:
               FullUsmCredentialsListToMessage(m_userId, &response);
               break;
            case CMD_GET_WELL_KNOWN_PORT_LIST:
               request.getFieldAsString(VID_TAG, tag, 16);
               FullWellKnownPortListToMessage(tag, m_userId, &response);
               break;
         }
      }
      else
      {
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
      }
   }

   sendMessage(response);
}

/**
 * Update SNMP community list
 */
void ClientSession::updateCommunityList(const NXCPMessage& request)
{
   int32_t zoneUIN = request.getFieldAsInt32(VID_ZONE_UIN);
   shared_ptr<Zone> zone;
   if (zoneUIN != ALL_ZONES)
      zone = FindZoneByUIN(zoneUIN);

   uint32_t rcc;
   if ((zoneUIN == ALL_ZONES) || (zone != nullptr))
   {
      if (((zoneUIN == ALL_ZONES) && (m_systemAccessRights & SYSTEM_ACCESS_SERVER_CONFIG)) ||
          ((zone != nullptr) && zone->checkAccessRights(m_userId, OBJECT_ACCESS_MODIFY)))
      {
         rcc = UpdateCommunityList(request, zoneUIN);
         if (rcc == RCC_SUCCESS)
            writeAuditLog(AUDIT_SYSCFG, true, (zone != nullptr) ? zone->getId() : 0, L"Updated list of well-known SNMP community strings");
      }
      else
      {
         writeAuditLog(AUDIT_SYSCFG, false, (zone != nullptr) ? zone->getId() : 0, L"Access denied on updating list of well-known SNMP community strings");
         rcc = RCC_ACCESS_DENIED;
      }
   }
   else
   {
      rcc = RCC_INVALID_ZONE_ID;
   }

   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   response.setField(VID_RCC, rcc);
   sendMessage(response);
}

/**
 * Update SNMP v3 USM credentials
 */
void ClientSession::updateUsmCredentials(const NXCPMessage& request)
{
   int32_t zoneUIN = request.getFieldAsInt32(VID_ZONE_UIN);
   shared_ptr<Zone> zone;
   if (zoneUIN != ALL_ZONES)
      zone = FindZoneByUIN(zoneUIN);

   uint32_t rcc;
   if ((zoneUIN == ALL_ZONES) || (zone != nullptr))
   {
      if (((zoneUIN == ALL_ZONES) && (m_systemAccessRights & SYSTEM_ACCESS_SERVER_CONFIG)) ||
          ((zone != nullptr) && zone->checkAccessRights(m_userId, OBJECT_ACCESS_MODIFY)))
      {
         rcc = UpdateUsmCredentialsList(request, zoneUIN);
         if (rcc == RCC_SUCCESS)
            writeAuditLog(AUDIT_SYSCFG, true, (zone != nullptr) ? zone->getId() : 0, L"Updated list of well-known SNMPv3 USM credentials");
      }
      else
      {
         writeAuditLog(AUDIT_SYSCFG, false, (zone != nullptr) ? zone->getId() : 0, L"Access denied on updating list of well-known SNMPv3 USM credentials");
         rcc = RCC_ACCESS_DENIED;
      }
   }
   else
   {
      rcc = RCC_INVALID_ZONE_ID;
   }

   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   response.setField(VID_RCC, rcc);
   sendMessage(response);
}

/**
 * Update shared secret list
 */
void ClientSession::updateSharedSecretList(const NXCPMessage& request)
{
   int32_t zoneUIN = request.getFieldAsInt32(VID_ZONE_UIN);
   shared_ptr<Zone> zone;
   if (zoneUIN != ALL_ZONES)
      zone = FindZoneByUIN(zoneUIN);

   uint32_t rcc;
   if ((zoneUIN == ALL_ZONES) || (zone != nullptr))
   {
      if (((zoneUIN == ALL_ZONES) && (m_systemAccessRights & SYSTEM_ACCESS_SERVER_CONFIG)) ||
          ((zone != nullptr) && zone->checkAccessRights(m_userId, OBJECT_ACCESS_MODIFY)))
      {
         rcc = UpdateAgentSecretList(request, zoneUIN);
         if (rcc == RCC_SUCCESS)
            writeAuditLog(AUDIT_SYSCFG, true, (zone != nullptr) ? zone->getId() : 0, L"Updated list of well-known agent shared secrets");
      }
      else
      {
         writeAuditLog(AUDIT_SYSCFG, false, (zone != nullptr) ? zone->getId() : 0, L"Access denied on updating list of well-known agent shared secrets");
         rcc = RCC_ACCESS_DENIED;
      }
   }
   else
   {
      rcc = RCC_INVALID_ZONE_ID;
   }

   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   response.setField(VID_RCC, rcc);
   sendMessage(response);
}

/**
 * Update list of well-known SSH credentials. Existing list will be replaced by provided one.
 *
 * Called by:
 * CMD_UPDATE_SSH_CREDENTIALS
 *
 * Expected input parameters:
 * VID_ZONE_UIN            Zone UIN (unique identification number)
 * VID_NUM_RECORDS         Number of SSH credentials
 * VID_ELEMENT_LIST_BASE   Base element of SSH credentials list
 *
 * Return values:
 * VID_RCC                          Request completion code
 */
void ClientSession::updateSshCredentials(const NXCPMessage& request)
{
   int32_t zoneUIN = request.getFieldAsInt32(VID_ZONE_UIN);
   shared_ptr<Zone> zone;
   if (zoneUIN != ALL_ZONES)
      zone = FindZoneByUIN(zoneUIN);

   uint32_t rcc;
   if ((zoneUIN == ALL_ZONES) || (zone != nullptr))
   {
      if (((zoneUIN == ALL_ZONES) && (m_systemAccessRights & SYSTEM_ACCESS_SERVER_CONFIG)) ||
          ((zone != nullptr) && zone->checkAccessRights(m_userId, OBJECT_ACCESS_MODIFY)))
      {
         rcc = UpdateSSHCredentials(request, zoneUIN);
         if (rcc == RCC_SUCCESS)
            writeAuditLog(AUDIT_SYSCFG, true, (zone != nullptr) ? zone->getId() : 0, L"Updated list of well-known SSH credentials");
      }
      else
      {
         writeAuditLog(AUDIT_SYSCFG, false, (zone != nullptr) ? zone->getId() : 0, L"Access denied on updating list of well-known SSH credentials");
         rcc = RCC_ACCESS_DENIED;
      }
   }
   else
   {
      rcc = RCC_INVALID_ZONE_ID;
   }

   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   response.setField(VID_RCC, rcc);
   sendMessage(response);
}

/**
 * Update SNMP port list
 */
void ClientSession::updateWellKnownPortList(const NXCPMessage& request)
{
   int32_t zoneUIN = request.getFieldAsInt32(VID_ZONE_UIN);
   shared_ptr<Zone> zone;
   if (zoneUIN != ALL_ZONES)
      zone = FindZoneByUIN(zoneUIN);

   uint32_t rcc;
   if ((zoneUIN == ALL_ZONES) || (zone != nullptr))
   {
      if (((zoneUIN == ALL_ZONES) && (m_systemAccessRights & SYSTEM_ACCESS_SERVER_CONFIG)) ||
          ((zone != nullptr) && zone->checkAccessRights(m_userId, OBJECT_ACCESS_MODIFY)))
      {
         TCHAR tag[16];
         request.getFieldAsString(VID_TAG, tag, 16);
         rcc = UpdateWellKnownPortList(request, tag, zoneUIN);
         if (rcc == RCC_SUCCESS)
            writeAuditLog(AUDIT_SYSCFG, true, (zone != nullptr) ? zone->getId() : 0, L"Updated list of well-known ports");
      }
      else
      {
         writeAuditLog(AUDIT_SYSCFG, false, (zone != nullptr) ? zone->getId() : 0, L"Access denied on updating list of well-known ports");
         rcc = RCC_ACCESS_DENIED;
      }
   }
   else
   {
      rcc = RCC_INVALID_ZONE_ID;
   }

   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   response.setField(VID_RCC, rcc);
   sendMessage(response);
}

/**
 * Find proxy for node
 */
void ClientSession::findProxyForNode(const NXCPMessage& request)
{
   NXCPMessage msg(CMD_REQUEST_COMPLETED, request.getId());

   shared_ptr<Node> node = static_pointer_cast<Node>(FindObjectById(request.getFieldAsUInt32(VID_NODE_ID), OBJECT_NODE));
   if (node != nullptr)
   {
      if (node->checkAccessRights(m_userId, OBJECT_ACCESS_READ))
      {
         msg.setField(VID_AGENT_PROXY, node->getEffectiveAgentProxy());
         msg.setField(VID_RCC, RCC_SUCCESS);
      }
      else
      {
         msg.setField(VID_RCC, RCC_ACCESS_DENIED);
      }
   }
   else
   {
      msg.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   sendMessage(&msg);
}

/**
 * Get SSH key list
 */
void ClientSession::getSshKeys(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   FillMessageWithSshKeys(&response, request.getFieldAsBoolean(VID_INCLUDE_PUBLIC_KEY));
   response.setField(VID_RCC, RCC_SUCCESS);
   sendMessage(response);
}

/**
 * Delete ssh key data
 */
void ClientSession::deleteSshKey(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   uint32_t keyId = request.getFieldAsInt32(VID_SSH_KEY_ID);
   if (m_systemAccessRights & SYSTEM_ACCESS_SSH_KEY_CONFIGURATION)
   {
      SharedObjectArray<NetObj> *references = nullptr;
      uint32_t rcc = DeleteSshKey(keyId, request.getFieldAsBoolean(VID_FORCE_DELETE), &references);
      response.setField(VID_RCC, rcc);
      if (rcc == RCC_SUCCESS)
      {
         writeAuditLog(AUDIT_SYSCFG, true, 0, L"SSH key [%u] deleted", keyId);
      }
      else if ((rcc == RCC_SSH_KEY_IN_USE) && (references != nullptr))
      {
         IntegerArray<uint32_t> ids;
         for (int i = 0; i < references->size(); i ++)
            ids.add(references->get(i)->getId());
         response.setFieldFromInt32Array(VID_OBJECT_LIST, ids);
      }
      delete references;
   }
   else
   {
      writeAuditLog(AUDIT_SYSCFG, false, 0, L"Access denied on delete SSH key [%u]", keyId);
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }
   sendMessage(response);
}

/**
 * Update or create ssh key data entry
 */
void ClientSession::updateSshKey(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   if (m_systemAccessRights & SYSTEM_ACCESS_SSH_KEY_CONFIGURATION)
   {
      uint32_t keyId = 0;
      uint32_t rcc = CreateOrEditSshKey(request, &keyId);
      response.setField(VID_RCC, rcc);
      if (rcc == RCC_SUCCESS)
      {
         writeAuditLog(AUDIT_SYSCFG, true, 0, (request.getFieldAsUInt32(VID_SSH_KEY_ID) == 0) ? L"SSH key [%u] created" : L"SSH key [%u] updated", keyId);
      }
   }
   else
   {
      writeAuditLog(AUDIT_SYSCFG, false, 0, L"Access denied on update SSH key");
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }
   sendMessage(response);
}

/**
 * Generate new SSH key
 */
void ClientSession::generateSshKey(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   if (m_systemAccessRights & SYSTEM_ACCESS_SSH_KEY_CONFIGURATION)
   {
      String name = request.getFieldAsSharedString(VID_NAME);
      uint32_t keyId = 0;
      uint32_t rcc = GenerateSshKey(name, &keyId);
      response.setField(VID_RCC, rcc);
      if (rcc == RCC_SUCCESS)
      {
         writeAuditLog(AUDIT_SYSCFG, true, 0, L"SSH key [%u] created", keyId);
      }
   }
   else
   {
      writeAuditLog(AUDIT_SYSCFG, false, 0, L"Access denied on generate SSH key");
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }
   sendMessage(response);
}

/**
 * Get notification driver names
 */
void ClientSession::get2FADrivers(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   if (m_systemAccessRights & SYSTEM_ACCESS_MANAGE_2FA_METHODS)
   {
      Get2FADrivers(&response);
      response.setField(VID_RCC, RCC_SUCCESS);
   }
   else
   {
      writeAuditLog(AUDIT_SYSCFG, false, 0, L"Access denied on reading two-factor authentication driver list");
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }
   sendMessage(response);
}

/**
 * Returns list of configured 2FA methods with method name, description and method loading status
 */
void ClientSession::get2FAMethods(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   Get2FAMethods(&response);
   response.setField(VID_RCC, RCC_SUCCESS);
   sendMessage(response);
}

/**
 * API call for creating or modifying 2FA method
 */
void ClientSession::modify2FAMethod(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   if (m_systemAccessRights & SYSTEM_ACCESS_MANAGE_2FA_METHODS)
   {
      TCHAR name[MAX_OBJECT_NAME], driver[MAX_OBJECT_NAME], description[MAX_2FA_DESCRIPTION];
      request.getFieldAsString(VID_NAME, name, MAX_OBJECT_NAME);
      request.getFieldAsString(VID_DRIVER_NAME, driver, MAX_OBJECT_NAME);
      request.getFieldAsString(VID_DESCRIPTION, description, MAX_2FA_DESCRIPTION);
      char *config = request.getFieldAsUtf8String(VID_CONFIG_FILE_DATA); // will be freed by Modify2FAMethod
      uint32_t rcc = Modify2FAMethod(name, driver, description, config);
      response.setField(VID_RCC, rcc);
   }
   else
   {
      writeAuditLog(AUDIT_SYSCFG, false, 0, L"Access denied on modify 2FA method");
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }
   sendMessage(response);
}

/**
 * Rename two-factor authentication method
 */
void ClientSession::rename2FAMethod(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   if (m_systemAccessRights & SYSTEM_ACCESS_MANAGE_2FA_METHODS)
   {
      TCHAR *name = request.getFieldAsString(VID_NAME);
      if ((name != nullptr) && (name[0] != 0))
      {
         if (Is2FAMethodExists(name))
         {
            TCHAR *newName = request.getFieldAsString(VID_NEW_NAME);
            if ((newName != nullptr) && (newName[0] != 0) && !Is2FAMethodExists(newName))
            {
               writeAuditLog(AUDIT_SYSCFG, true, 0, L"Two-factor authentication method \"%s\" renamed to \"%s\"", name, newName);
               Rename2FAMethod(name, newName);
               response.setField(VID_RCC, RCC_SUCCESS);
            }
            else
            {
               response.setField(VID_RCC, RCC_CHANNEL_ALREADY_EXIST);
            }
            MemFree(newName);
         }
         else
         {
            response.setField(VID_RCC, RCC_NO_CHANNEL_NAME);
         }
      }
      else
      {
         response.setField(VID_RCC, RCC_INVALID_CHANNEL_NAME);
      }
      MemFree(name);
   }
   else
   {
      writeAuditLog(AUDIT_SYSCFG, false, 0, L"Access denied on two-factor authentication method rename");
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }
   sendMessage(response);
}

/**
 * Delete 2FA method
 */
void ClientSession::delete2FAMethod(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   if (m_systemAccessRights & SYSTEM_ACCESS_MANAGE_2FA_METHODS)
   {
      TCHAR name[MAX_OBJECT_NAME];
      request.getFieldAsString(VID_NAME, name, MAX_OBJECT_NAME);
      response.setField(VID_RCC, Delete2FAMethod(name));
   }
   else
   {
      writeAuditLog(AUDIT_SYSCFG, false, 0, L"Access denied on deleting 2FA method");
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }
   sendMessage(response);
}

/**
 * Returns list of configured 2FA method bindings with method name and configuration
 */
void ClientSession::getUser2FABindings(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   uint32_t userId = request.getFieldAsUInt32(VID_USER_ID);
   if ((userId == m_userId) || (m_systemAccessRights & SYSTEM_ACCESS_MANAGE_USERS))
   {
      FillUser2FAMethodBindingInfo(userId, &response);
      response.setField(VID_RCC, RCC_SUCCESS);
   }
   else
   {
      writeAuditLog(AUDIT_SECURITY, false, 0, L"Access denied on getting 2FA method bindings");
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }
   sendMessage(response);
}

/**
 * API call for creating or modifying 2FA method binding
 */
void ClientSession::modifyUser2FABinding(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   TCHAR buffer[MAX_USER_NAME];
   uint32_t userId = request.getFieldAsUInt32(VID_USER_ID);
   if ((userId == m_userId) || (m_systemAccessRights & SYSTEM_ACCESS_MANAGE_USERS))
   {
      TCHAR methodName[MAX_OBJECT_NAME];
      request.getFieldAsString(VID_2FA_METHOD, methodName, MAX_OBJECT_NAME);
      StringMap configuration(request, VID_2FA_METHOD_LIST_BASE, VID_2FA_METHOD_COUNT);
      uint32_t rcc = ModifyUser2FAMethodBinding(userId, methodName, configuration);
      response.setField(VID_RCC, rcc);
      if (rcc == RCC_SUCCESS)
      {
         writeAuditLog(AUDIT_SECURITY, true, 0, L"2FA method \"%s\" binding configuration updated for user \"%s\"", methodName, ResolveUserId(userId, buffer, true));
      }
   }
   else
   {
      writeAuditLog(AUDIT_SECURITY, false, 0, L"Access denied on modify 2FA method binding for user \"%s\"", ResolveUserId(userId, buffer, true));
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }
   sendMessage(response);
}

/**
 * Delete 2FA method
 */
void ClientSession::deleteUser2FABinding(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   uint32_t userId = request.getFieldAsUInt32(VID_USER_ID);
   if ((userId == m_userId) || (m_systemAccessRights & SYSTEM_ACCESS_MANAGE_USERS))
   {
      TCHAR name[MAX_OBJECT_NAME];
      request.getFieldAsString(VID_2FA_RESPONSE, name, MAX_OBJECT_NAME);
      uint32_t rcc = DeleteUser2FAMethodBinding(userId, name, *this);
      if (rcc == RCC_SUCCESS)
      {
         TCHAR buffer[MAX_USER_NAME];
         writeAuditLog(AUDIT_SECURITY, true, 0, L"2FA method \"%s\" binding deleted for user \"%s\"", name, ResolveUserId(userId, buffer, true));
      }
      else if (rcc == RCC_ACCESS_DENIED)
      {
         TCHAR buffer[MAX_USER_NAME];
         writeAuditLog(AUDIT_SECURITY, false, 0, L"Access denied on deleting last 2FA method binding \"%s\" for user \"%s\" (two-factor authentication is enforced)", name, ResolveUserId(userId, buffer, true));
      }
      response.setField(VID_RCC, rcc);
   }
   else
   {
      TCHAR buffer[MAX_USER_NAME];
      writeAuditLog(AUDIT_SECURITY, false, 0, L"Access denied on deleting 2FA method for user \"%s\"", ResolveUserId(userId, buffer, true));
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }
   sendMessage(response);
}

/**
 * Get business service check list
 * Expected input parameters:
 * VID_OBJECT_ID                     ID of business service
 *
 * Return values:
 * VID_CHECK_COUNT                   Number of checks. List offset is 10.
 * VID_CHECK_LIST_BASE + offset      Id of business service check
 * VID_CHECK_LIST_BASE + offset + 1  Business service check violation reason
 * VID_CHECK_LIST_BASE + offset + 2  Related data collection item id in related data collection target object
 * VID_CHECK_LIST_BASE + offset + 3  Related NetObj object id
 * VID_CHECK_LIST_BASE + offset + 4  Threshold for object check and DCI check
 * VID_CHECK_LIST_BASE + offset + 5  Business service check name
 * VID_CHECK_LIST_BASE + offset + 6  Script text for script check
 * VID_RCC                           Request Completion Code
 */
void ClientSession::getBusinessServiceCheckList(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID));
   if (object != nullptr)
   {
      if ((object->getObjectClass() == OBJECT_BUSINESSSERVICE) || (object->getObjectClass() == OBJECT_BUSINESSSERVICEPROTO))
      {
         if (object->checkAccessRights(m_userId, OBJECT_ACCESS_READ))
         {
            unique_ptr<SharedObjectArray<BusinessServiceCheck>> checks = static_cast<BaseBusinessService&>(*object).getChecks();
            uint32_t fieldId = VID_CHECK_LIST_BASE;
            for (const shared_ptr<BusinessServiceCheck>& check : *checks)
            {
               check->fillMessage(&response, fieldId);
               fieldId += 100;
            }
            response.setField(VID_CHECK_COUNT, checks->size());
            response.setField(VID_RCC, RCC_SUCCESS);
         }
         else
         {
            writeAuditLog(AUDIT_OBJECTS, false, object->getId(), L"Access denied on reading business service check list");
            response.setField(VID_RCC, RCC_ACCESS_DENIED);
         }
      }
      else
      {
         response.setField(VID_RCC, RCC_INCOMPATIBLE_OPERATION);
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }
   sendMessage(response);
}

/**
 * Modify business service check
 * Expected input parameters:
 * VID_OBJECT_ID         ID of business service
 * VID_CHECK_ID          ID of business service check
 * VID_CHECK_TYPE        Business service check type. Object = 0, Script = 1, DCI = 2
 * VID_RELATED_OBJECT    Related NetObj object id. Mandatory in object and DCI checks, optional in script check
 * VID_RELATED_DCI       Related data collection item id in related data collection target object. Mandatory in DCI checks
 * VID_SCRIPT            Script text for script check. Optional, without it script check just do nothing and stays in NORMAL state.
 * VID_DESCRIPTION       Business service check description
 * VID_THRESHOLD         Threshold for object check and DCI check. If not set, default threshold will be used instead
 *
 * Return values:
 * VID_RCC                       Request Completion Code
 */
void ClientSession::modifyBusinessServiceCheck(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID));
   if (object != nullptr)
   {
      if ((object->getObjectClass() == OBJECT_BUSINESSSERVICE) || (object->getObjectClass() == OBJECT_BUSINESSSERVICEPROTO))
      {
         if (object->checkAccessRights(m_userId, OBJECT_ACCESS_MODIFY))
         {
            writeAuditLog(AUDIT_OBJECTS, true, object->getId(), L"Business service check modified");
            response.setField(VID_RCC, static_cast<BaseBusinessService&>(*object).modifyCheckFromMessage(request));
         }
         else
         {
            writeAuditLog(AUDIT_OBJECTS, false, object->getId(), L"Access denied on modifying business service check");
            response.setField(VID_RCC, RCC_ACCESS_DENIED);
         }
      }
      else
      {
         response.setField(VID_RCC, RCC_INCOMPATIBLE_OPERATION);
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }
   sendMessage(response);
}

/**
 * Delete business service check from business service
 * Expected input parameters:
 * VID_OBJECT_ID  id of business service
 * VID_CHECK_ID   id of business service check
 *
 * Return values:
 * VID_RCC                       Request Completion Code
 */
void ClientSession::deleteBusinessServiceCheck(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID));
   if (object != nullptr)
   {
      if ((object->getObjectClass() == OBJECT_BUSINESSSERVICE) || (object->getObjectClass() == OBJECT_BUSINESSSERVICEPROTO))
      {
         if (object->checkAccessRights(m_userId, OBJECT_ACCESS_MODIFY))
         {
            writeAuditLog(AUDIT_OBJECTS, true, object->getId(), L"Business service check deleted");
            response.setField(VID_RCC, static_cast<BaseBusinessService&>(*object).deleteCheck(request.getFieldAsUInt32(VID_CHECK_ID)));
         }
         else
         {
            writeAuditLog(AUDIT_OBJECTS, false, object->getId(), L"Access denied on deleting business service check");
            response.setField(VID_RCC, RCC_ACCESS_DENIED);
         }
      }
      else
      {
         response.setField(VID_RCC, RCC_INCOMPATIBLE_OPERATION);
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }
   sendMessage(response);
}

/**
 * Get business service uptime
 * Expected input parameters:
 * VID_OBJECT_ID                 id of business service
 * VID_TIME_FROM                 Make uptime calculation from this time. Seconds since the Epoch.
 * VID_TIME_TO                   Make uptime calculation to this time. Seconds since the Epoch.
 *
 * Return values:
 * VID_BUSINESS_SERVICE_UPTIME   Business service uptime in percents. Double.
 * VID_RCC                       Request Completion Code
 */
void ClientSession::getBusinessServiceUptime(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID), OBJECT_BUSINESSSERVICE);
   if (object != nullptr)
   {
      if (object->checkAccessRights(m_userId, OBJECT_ACCESS_READ))
      {
         time_t from = 0;
         if (request.isFieldExist(VID_TIME_FROM))
         {
            from = request.getFieldAsUInt64(VID_TIME_FROM);
         }
         time_t to = time(nullptr);
         if (request.isFieldExist(VID_TIME_TO))
         {
            to = request.getFieldAsUInt64(VID_TIME_TO);
         }

         double uptime = GetServiceUptime(object->getId(), from, to);
         if (uptime >= 0)
         {
            response.setField(VID_BUSINESS_SERVICE_UPTIME, uptime);
            response.setField(VID_RCC, RCC_SUCCESS);
         }
         else
         {
            response.setField(VID_RCC, RCC_DB_FAILURE);
         }
      }
      else
      {
         writeAuditLog(AUDIT_OBJECTS, false, object->getId(), L"Access denied on reading business service uptime");
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }
   sendMessage(response);
}

/**
 * Get business service tickets list for business service
 * Expected input parameters:
 * VID_OBJECT_ID                 Id of business service
 * VID_TIME_FROM                 Get valid tickets from this time. Seconds since the Epoch.
 * VID_TIME_TO                   Get valid tickets to this time. Seconds since the Epoch.
 *
 * Return values:
 * VID_TICKET_COUNT                  Number of tickets. List offset is 10.
 * VID_TICKET_LIST_BASE + offset     Id of business service ticket
 * VID_TICKET_LIST_BASE + offset + 1 Id of business service
 * VID_TICKET_LIST_BASE + offset + 2 Id of business service check
 * VID_TICKET_LIST_BASE + offset + 3 Ticket creation timestamp
 * VID_TICKET_LIST_BASE + offset + 4 Ticket closing timestamp
 * VID_TICKET_LIST_BASE + offset + 5 Reason
 * VID_TICKET_LIST_BASE + offset + 6 Business service check description
 * VID_RCC                           Request Completion Code
 */
void ClientSession::getBusinessServiceTickets(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID), OBJECT_BUSINESSSERVICE);
   if (object != nullptr)
   {
      if (object->checkAccessRights(m_userId, OBJECT_ACCESS_READ))
      {
         time_t from = 0;
         if (request.isFieldExist(VID_TIME_FROM))
         {
            from = request.getFieldAsUInt64(VID_TIME_FROM);
         }
         time_t to = time(nullptr);
         if (request.isFieldExist(VID_TIME_TO))
         {
            to = request.getFieldAsUInt64(VID_TIME_TO);
         }
         GetServiceTickets(object->getId(), from, to, &response);
         response.setField(VID_RCC, RCC_SUCCESS);
      }
      else
      {
         writeAuditLog(AUDIT_OBJECTS, false, object->getId(), L"Access denied on reading business service tickets");
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }
   sendMessage(response);
}

/**
 * Execute SSH command on agent
 * Expected input parameters:
 * VID_OBJECT_ID                 Id of target object (node, interface, sensor, or access point)
 * VID_COMMAND                   Command to execute
 * VID_RECEIVE_OUTPUT            Boolean flag for sending output of command.
 *
 * When the target object is an interface, sensor, or access point, macro expansion uses that
 * source object while the SSH session is opened against the owning node (parent node for
 * interface, gateway node for sensor, controller for access point).
 *
 * Return values:
 * VID_RCC                           Request Completion Code
 */
void ClientSession::executeSshCommand(const NXCPMessage& request)
{
   NXCPMessage msg(CMD_REQUEST_COMPLETED, request.getId());
   shared_ptr<NetObj> sourceObject = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID));
   if (sourceObject == nullptr)
   {
      msg.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
      sendMessage(&msg);
      return;
   }

   shared_ptr<Node> node = GetParentNodeForObjectTool(sourceObject);
   if (node == nullptr)
   {
      // Unsupported object class, or standalone access point / sensor without gateway node
      msg.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
      sendMessage(&msg);
      return;
   }

   Alarm *alarm = FindAlarmById(request.getFieldAsUInt32(VID_ALARM_ID));
   if ((alarm != nullptr) && !alarm->checkContextAccess(*sourceObject, this))
   {
      msg.setField(VID_RCC, RCC_ACCESS_DENIED);
      sendMessage(msg);
      delete alarm;
      return;
   }
   StringMap inputFields;
   int count = request.getFieldAsInt16(VID_NUM_FIELDS);
   if (count > 0)
   {
      uint32_t fieldId = VID_FIELD_LIST_BASE;
      for(int i = 0; i < count; i++)
      {
         TCHAR *name = request.getFieldAsString(fieldId++);
         TCHAR *value = request.getFieldAsString(fieldId++);
         inputFields.setPreallocated(name, value);
      }
   }

   TCHAR *originalActionString = request.getFieldAsString(VID_COMMAND);

   if (sourceObject->checkAccessRights(m_userId, OBJECT_ACCESS_READ) && node->checkAccessRights(m_userId, OBJECT_ACCESS_CONTROL))
   {
      StringBuffer command = sourceObject->expandText(originalActionString, alarm, nullptr, shared_ptr<DCObjectInfo>(), m_loginName, nullptr, nullptr, &inputFields, nullptr);
      uint32_t proxyId = node->getEffectiveSshProxy();
      shared_ptr<Node> proxy = static_pointer_cast<Node>(FindObjectById(proxyId, OBJECT_NODE));
      if (proxy != nullptr)
      {
         shared_ptr<AgentConnectionEx> conn = proxy->createAgentConnection();
         if (conn != nullptr)
         {
            StringList args;
            wchar_t ipAddr[64];
            args.add(node->getIpAddress().toString(ipAddr));
            args.add(node->getSshPort());
            args.add(node->getSshLogin());
            args.add(node->getSshPassword());
            args.add(command);
            args.add(node->getSshKeyId());

            uint32_t rcc;
            bool withOutput = request.getFieldAsBoolean(VID_RECEIVE_OUTPUT);
            if (withOutput)
            {
               ActionExecutionData data(this, request.getId());
               rcc = conn->executeCommand(L"SSH.Command", args, true, ActionExecuteCallback, &data, true);
               if (data.m_streamStarted)
                  data.sendEndOfOutputMarker(rcc);
            }
            else
            {
               rcc = conn->executeCommand(L"SSH.Command", args);
            }
            debugPrintf(4, L"executeSshCommand: rcc=%d", rcc);

            msg.setField(VID_RCC, AgentErrorToRCC(rcc));
            if (rcc == ERR_SUCCESS)
            {
               if (request.getFieldAsInt32(VID_NUM_MASKED_FIELDS) > 0)
               {
                  StringList maskedFields(request, VID_MASKED_FIELD_LIST_BASE, VID_NUM_MASKED_FIELDS);
                  for (int i = 0; i < maskedFields.size(); i++)
                  {
                     inputFields.set(maskedFields.get(i), L"******");
                  }
                  command = sourceObject->expandText(originalActionString, alarm, nullptr, shared_ptr<DCObjectInfo>(), m_loginName, nullptr, nullptr, &inputFields, nullptr);
               }
               // inputFields was already overwritten with ****** for masked entries above (when any are present),
               // so we don't need to pass a separate masked-fields list to BuildAuditInputFieldsString here.
               String inputFieldsLog = BuildAuditInputFieldsString(inputFields, nullptr);
               if (sourceObject->getId() != node->getId())
               {
                  writeAuditLog(AUDIT_OBJECTS, true, node->getId(), L"Executed SSH command \"%s\" on %s:%u as %s (context: %s [%u])%s",
                        command.cstr(), node->getIpAddress().toString(ipAddr), node->getSshPort(), node->getSshLogin().cstr(),
                        sourceObject->getName(), sourceObject->getId(), inputFieldsLog.cstr());
               }
               else
               {
                  writeAuditLog(AUDIT_OBJECTS, true, node->getId(), L"Executed SSH command \"%s\" on %s:%u as %s%s",
                        command.cstr(), node->getIpAddress().toString(ipAddr), node->getSshPort(), node->getSshLogin().cstr(),
                        inputFieldsLog.cstr());
               }
            }
         }
         else
         {
            msg.setField(VID_RCC, RCC_COMM_FAILURE);
         }
      }
      else
      {
         msg.setField(VID_RCC, RCC_INVALID_SSH_PROXY_ID);
      }
   }
   else
   {
      msg.setField(VID_RCC, RCC_ACCESS_DENIED);
      writeAuditLog(AUDIT_OBJECTS, false, node->getId(), L"Access denied on executing SSH command %s", CHECK_NULL_EX(originalActionString));
   }
   delete alarm;
   MemFree(originalActionString);

   // Send response
   sendMessage(&msg);
}

/**
 * Find DCI by given parameters
 * Expected input parameters:
 * VID_OBJECT_ID                 Root object id
 * VID_SEARCH_PATTERN            Search string
 *
 * Return values:
 * VID_NUM_ITEMS                 Number of found DCIs
 * VID_DCI_VALUES_BASE           DCI last value summaries, 50 fields per DCI
 * VID_RCC                       Request Completion Code
 */
void ClientSession::findDci(const NXCPMessage &request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   shared_ptr<NetObj> rootObject = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID));
   if (rootObject != nullptr)
   {
      if (rootObject->checkAccessRights(m_userId, OBJECT_ACCESS_READ))
      {
         SearchQuery query(request.getFieldAsSharedString(VID_SEARCH_PATTERN));
         SharedObjectArray<DCObject> result(0, 64);

         SharedObjectArray<DataCollectionTarget> targets;
         if (rootObject->isDataCollectionTarget())
         {
            targets.add(static_pointer_cast<DataCollectionTarget>(rootObject));
         }
         rootObject->addChildDCTargetsToList(&targets, m_userId);
         for(int i = 0; i < targets.size(); i++)
         {
            if (targets.get(i)->checkAccessRights(m_userId, OBJECT_ACCESS_READ))
               targets.get(i)->findDcis(query, m_userId, &result);
         }

         uint32_t fieldId = VID_DCI_VALUES_BASE;
         uint32_t count = 0;
         for(const shared_ptr<DCObject>& dci : result)
         {
            dci->fillLastValueSummaryMessage(&response, fieldId);
            fieldId += 50;
            count++;
         }
         response.setField(VID_NUM_ITEMS, count);
      }
      else
      {
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
      }
   }
   else  // No object with given ID
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   sendMessage(response);
}

/**
 * Start export of DCI history (tagged DCIs under root object, or explicit DCI list) as background task. Export can
 * also include event log records of selected objects, which requires access to event log.
 *
 * Called by:
 * CMD_EXPORT_DCI_DATA
 */
void ClientSession::exportDciData(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   DataExportRequest exportRequest(request);
   int64_t now = GetCurrentTimeMs();
   if (exportRequest.timeTo > now)
      exportRequest.timeTo = now;   // History cannot extend into the future; also keeps chunked reading bounded
   shared_ptr<NetObj> rootObject = FindObjectById(exportRequest.rootObjectId);
   if ((rootObject == nullptr) && exportRequest.dciList.empty())
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }
   else if ((rootObject != nullptr) && !rootObject->checkAccessRights(m_userId, OBJECT_ACCESS_READ))
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
      writeAuditLog(AUDIT_OBJECTS, false, rootObject->getId(), L"Access denied on DCI data export");
   }
   else if (exportRequest.includeEvents && !(m_systemAccessRights & SYSTEM_ACCESS_VIEW_EVENT_LOG))
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
      writeAuditLog(AUDIT_OBJECTS, false, (rootObject != nullptr) ? rootObject->getId() : 0, L"Access denied on event export (no access to event log)");
   }
   else if ((exportRequest.timeFrom < 0) || (exportRequest.timeTo <= exportRequest.timeFrom) ||
            ((exportRequest.tier != DCI_TIER_RAW) && (exportRequest.tier != DCI_TIER_HOURLY) && (exportRequest.tier != DCI_TIER_DAILY)) ||
            (exportRequest.format != DATA_EXPORT_FORMAT_CSV))
   {
      response.setField(VID_RCC, RCC_INVALID_ARGUMENT);
   }
   else
   {
      shared_ptr<BackgroundTask> task = StartDataExport(exportRequest, m_userId);
      if (task != nullptr)
      {
         wchar_t timeFrom[64], timeTo[64];
         wchar_t *patterns = exportRequest.tagPatterns.join(L" ");
         writeAuditLog(AUDIT_OBJECTS, true, (rootObject != nullptr) ? rootObject->getId() : 0,
            L"DCI data export started (task " UINT64_FMT L"): root object \"%s\", %d explicit DCIs, tag patterns \"%s\", period %s - %s, tier %d%s%s",
            task->getId(), (rootObject != nullptr) ? rootObject->getName() : L"", static_cast<int>(exportRequest.dciList.size()), patterns,
            FormatTimestampMs(exportRequest.timeFrom, timeFrom), FormatTimestampMs(exportRequest.timeTo, timeTo),
            static_cast<int>(exportRequest.tier), exportRequest.includeEvents ? L", with events" : L"", exportRequest.anonymize ? L", anonymized" : L"");
         MemFree(patterns);
         response.setField(VID_TASK_ID, task->getId());
         response.setField(VID_RCC, RCC_SUCCESS);
      }
      else
      {
         response.setField(VID_RCC, RCC_INTERNAL_ERROR);
      }
   }

   sendMessage(response);
}

/**
 * Resolve metrics that an export request would select (preview before export).
 *
 * Called by:
 * CMD_GET_DCI_DATA_EXPORT_METRICS
 */
void ClientSession::getDciDataExportMetrics(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   DataExportRequest exportRequest(request);
   shared_ptr<NetObj> rootObject = FindObjectById(exportRequest.rootObjectId);
   if ((rootObject == nullptr) && exportRequest.dciList.empty())
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }
   else if ((rootObject != nullptr) && !rootObject->checkAccessRights(m_userId, OBJECT_ACCESS_READ))
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }
   else
   {
      std::vector<DataExportMetricInfo> metrics;
      uint32_t skipped;
      ResolveDataExportSelection(exportRequest, m_userId, metrics, &skipped);
      uint32_t fieldId = VID_ITEM_LIST;
      for(const DataExportMetricInfo& m : metrics)
      {
         m.fillMessage(&response, fieldId);
         fieldId += 10;
      }
      response.setField(VID_NUM_ITEMS, static_cast<uint32_t>(metrics.size()));
      response.setField(VID_NUM_RECORDS, skipped);
      response.setField(VID_RCC, RCC_SUCCESS);
   }

   sendMessage(response);
}

/**
 * Send file produced by completed DCI data export to client. Response with RCC and export statistics is sent first,
 * followed by file data under the same request ID.
 *
 * Called by:
 * CMD_GET_DCI_DATA_EXPORT_FILE
 */
void ClientSession::getDciDataExportFile(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   uint64_t taskId = request.getFieldAsUInt64(VID_TASK_ID);
   int fileType = request.getFieldAsInt16(VID_FILE_TYPE);

   DataExportInfo info;
   shared_ptr<BackgroundTask> task = GetBackgroundTask(taskId);
   if ((task == nullptr) || !GetDataExportInfo(taskId, &info))
   {
      response.setField(VID_RCC, RCC_INVALID_TASK_ID);
      sendMessage(response);
      return;
   }

   if (info.userId != m_userId)
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
      writeAuditLog(AUDIT_OBJECTS, false, 0, L"Access denied on downloading DCI data export produced by another user (task " UINT64_FMT L")", taskId);
      sendMessage(response);
      return;
   }

   const String& fileName = (fileType == DATA_EXPORT_FILE_MAPPING) ? info.mappingFile : info.archiveFile;
   if ((task->getState() != BackgroundTaskState::COMPLETED) || fileName.isEmpty() || (_waccess(fileName, 0) != 0))
   {
      response.setField(VID_RCC, RCC_INCOMPATIBLE_OPERATION);
      sendMessage(response);
      return;
   }

   response.setField(VID_RCC, RCC_SUCCESS);
   response.setField(VID_NUM_ITEMS, info.metricCount);
   response.setField(VID_NUM_RECORDS, info.sampleCount);
   response.setField(VID_NUM_EVENTS, info.eventCount);
   response.setField(VID_FILE_SIZE, static_cast<uint64_t>(FileSize(fileName)));
   sendMessage(response);

   if (sendFile(fileName, request.getId(), 0))
   {
      debugPrintf(5, L"getDciDataExportFile: file %s sent (task " UINT64_FMT L")", fileName.cstr(), taskId);
      MarkDataExportFileDownloaded(taskId, fileType);
   }
   else
   {
      debugPrintf(5, L"getDciDataExportFile: cannot send file %s (task " UINT64_FMT L")", fileName.cstr(), taskId);
   }
}

/**
 * Collect information about objects that are using the event and send it back to client.
 */
void ClientSession::getEventRefences(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   if (checkSystemAccessRights(SYSTEM_ACCESS_VIEW_EVENT_DB) ||
       checkSystemAccessRights(SYSTEM_ACCESS_EDIT_EVENT_DB) ||
       checkSystemAccessRights(SYSTEM_ACCESS_EPP))
   {
      uint32_t eventCode = request.getFieldAsInt32(VID_EVENT_CODE);
      unique_ptr<ObjectArray<EventReference>> eventReferences = GetAllEventReferences(eventCode);

      response.setField(VID_NUM_ELEMENTS, eventReferences->size());
      uint32_t fieldId = VID_ELEMENT_LIST_BASE;
      for (int i = 0; i < eventReferences->size(); i++, fieldId += 100)
         eventReferences->get(i)->fillMessage(&response, fieldId);

      response.setField(VID_RCC, RCC_SUCCESS);
   }
   else
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
      writeAuditLog(AUDIT_SYSCFG, false, 0, L"Access denied getting event references");
   }

   sendMessage(response);
}

/**
 * Get all maintenance journal entries for the given object
 *
 * Called by:
 * CMD_READ_MAINTENANCE_JOURNAL
 *
 * Expected input parameters:
 * VID_OBJECT_ID               Journal owner (source) ID
 * VID_MAX_RECORDS             Maximum numer of entries to get
 *
 * Return values:
 * VID_NUM_ELEMENTS            Number of maintenance entries
 * VID_RCC                     Request completion code
 * VID_ELEMENT_LIST_BASE - 1   Flag for the case that not all available entries are sent back bun only last 1000
 * VID_ELEMENT_LIST_BASE       Base for maintenance entry list. Also first maintenance entry ID
 * VID_ELEMENT_LIST_BASE + 1   Journal ID = journal owner (source) ID
 * VID_ELEMENT_LIST_BASE + 2   author
 * VID_ELEMENT_LIST_BASE + 3   lastEditedBy
 * VID_ELEMENT_LIST_BASE + 4   description
 * VID_ELEMENT_LIST_BASE + 5   creationTime
 * VID_ELEMENT_LIST_BASE + 6   modificationTime
 *
 * Second maintenance entry starts from VID_ELEMENT_LIST_BASE + 10
 */
void ClientSession::readMaintenanceJournal(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID));
   if (object != nullptr)
   {
      if (object->checkAccessRights(m_userId, OBJECT_ACCESS_READ))
      {
         unique_ptr<SharedObjectArray<NetObj>> sources = object->getAllChildren(false);
         SharedPtrIterator<NetObj> it = sources->begin();
         while (it.hasNext())
         {
            if (!it.next()->checkAccessRights(m_userId, OBJECT_ACCESS_READ))
               it.remove();
         }
         sources->add(object);

         uint32_t rcc = ReadMaintenanceJournal(*sources, &response, request.getFieldAsUInt32(VID_MAX_RECORDS));
         if (rcc == RCC_SUCCESS)
         {
            writeAuditLog(AUDIT_OBJECTS, true, object->getId(), L"Maintenance journal read successfully");
            debugPrintf(6, L"Maintenance journal for object %s [%u] read successfully", object->getName(), object->getId());
         }
         response.setField(VID_RCC, rcc);
      }
      else
      {
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
         writeAuditLog(AUDIT_OBJECTS, false, object->getId(), L"Maintenance journal read failed: access denied");
         debugPrintf(6, L"Maintenance journal read for object %s [%u] failed: access denied", object->getName(), object->getId());
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
      debugPrintf(6, L"Maintenance journal read for object [%u] failed: invalid object ID", request.getFieldAsUInt32(VID_OBJECT_ID));
   }

   sendMessage(response);
}

/**
 * Create new entry in the maintenance journal
 *
 * Called by:
 * CMD_WRITE_MAINTENANCE_JOURNAL
 *
 * Expected input parameters:
 * VID_OBJECT_ID     Journal owner (source) ID
 * VID_DESCRIPTION   Maintenance entry description
 *
 * Return values:
 * VID_RCC                          Request completion code
 *
 * NX_NOTIFY_MAINTENANCE_JOURNAL_CHANGED notification with source object ID is generated
 */
void ClientSession::writeMaintenanceJournal(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID));
   if (object != nullptr)
   {
      if (object->checkAccessRights(m_userId, OBJECT_ACCESS_WRITE_MJOURNAL))
      {
         uint32_t rcc = AddMaintenanceJournalRecord(request, m_userId);
         if (rcc == RCC_SUCCESS)
         {
            writeAuditLog(AUDIT_OBJECTS, true, object->getId(), L"New maintenance journal entry created successfully");
            debugPrintf(6, L"New maintenance journal entry for object %d created successfully for object %d", object->getId());
         }
         response.setField(VID_RCC, rcc);
      }
      else
      {
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
         writeAuditLog(AUDIT_OBJECTS, false, object->getId(), L"New maintenance journal entry create failed: access denied");
         debugPrintf(6, L"New maintenance journal entry create for object %d failed: access denied", object->getId());
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
      debugPrintf(6, L"New maintenance journal entry create for object %d failed: invalid object ID", request.getFieldAsUInt32(VID_OBJECT_ID));
   }

   sendMessage(response);
}

/**
 * Update given maintenance journal entry
 *
 * Called by:
 * CMD_UPDATE_MAINTENANCE_JOURNAL
 *
 * Expected input parameters:
 * VID_OBJECT_ID     Journal owner (source) ID
 * VID_RECORD_ID      Maintenance entry ID
 * VID_DESCRIPTION   Maintenance entry description
 *
 * Return values:
 * VID_RCC                          Request completion code
 *
 * NX_NOTIFY_MAINTENANCE_JOURNAL_CHANGED notification with source object ID is generated
 */
void ClientSession::updateMaintenanceJournal(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   uint32_t entryId = request.getFieldAsUInt32(VID_RECORD_ID);
   shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID));
   if (object != nullptr)
   {
      if (object->checkAccessRights(m_userId, OBJECT_ACCESS_WRITE_MJOURNAL))
      {
         uint32_t rcc = UpdateMaintenanceJournalRecord(request, m_userId);
         if (rcc == RCC_SUCCESS)
         {
            writeAuditLog(AUDIT_OBJECTS, true, object->getId(), L"Maintenance journal entry %d edited successfully", entryId);
            debugPrintf(6, L"Maintenance journal entry %d edited succsessfully for object %d", entryId, object->getId());
         }
         else if (rcc == RCC_NO_SUCH_RECORD)
         {
            debugPrintf(6, L"Maintenance journal entry %u edit failed: entry does not belong to object %s [%u]", entryId, object->getName(), object->getId());
         }
         response.setField(VID_RCC, rcc);
      }
      else
      {
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
         writeAuditLog(AUDIT_OBJECTS, false, object->getId(), L"Access denied on update of maintenance journal entry %u", entryId);
         debugPrintf(6, L"Maintenance journal entry %u for object %s [%u] failed: access denied", entryId, object->getName(), object->getId());
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
      debugPrintf(6, L"Maintenance journal entry %u edit failed: invalid object ID %u", entryId, request.getFieldAsUInt32(VID_OBJECT_ID));
   }

   sendMessage(response);
}

/**
 * Clone network map
 */
void ClientSession::cloneNetworkMap(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   shared_ptr<NetObj> map = FindObjectById(request.getFieldAsUInt32(VID_MAP_ID), OBJECT_NETWORKMAP);
   if (map != nullptr)
   {
      // Clone is placed under first parent of source map
      unique_ptr<SharedObjectArray<NetObj>> parents = map->getParents();
      shared_ptr<NetObj> parent = !parents->isEmpty() ? parents->getShared(0) : shared_ptr<NetObj>();
      if (parent == nullptr)
      {
         response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
      }
      else if (map->checkAccessRights(m_userId, OBJECT_ACCESS_READ) && parent->checkAccessRights(m_userId, OBJECT_ACCESS_CREATE))
      {
         SharedString name = request.getFieldAsSharedString(VID_NAME);
         SharedString alias = request.getFieldAsSharedString(VID_ALIAS);
         static_cast<NetworkMap&>(*map).clone(name, alias, parent);
         writeAuditLog(AUDIT_OBJECTS, true, map->getId(), L"Network map cloned successfully");
         response.setField(VID_RCC, RCC_SUCCESS);
      }
      else
      {
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
         writeAuditLog(AUDIT_OBJECTS, false, map->getId(), L"Access denied on clone network map");
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   sendMessage(response);
}

/**
 * Find vendor by MAC address
 */
void ClientSession::findVendorByMac(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   FindVendorByMacList(request, &response);
   response.setField(VID_RCC, RCC_SUCCESS);
   sendMessage(response);
}

/**
 * Get OSPF data for given node
 */
void ClientSession::getOspfData(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   shared_ptr<NetObj> node = FindObjectById(request.getFieldAsUInt32(VID_NODE_ID), OBJECT_NODE);
   if (node != nullptr)
   {
      if (node->checkAccessRights(m_userId, OBJECT_ACCESS_READ))
      {
         if (static_cast<Node&>(*node).isOSPFSupported())
         {
            static_cast<Node&>(*node).writeOSPFDataToMessage(&response);
            response.setField(VID_RCC, RCC_SUCCESS);
         }
         else
         {
            response.setField(VID_RCC, RCC_INCOMPATIBLE_OPERATION);
         }
      }
      else
      {
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
         writeAuditLog(AUDIT_OBJECTS, false, node->getId(), L"Access denied on reading OSPF information");
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   sendMessage(response);
}

/**
 * Get asset management schema
 *
 * Called by:
 * CMD_GET_ASSET_MANAGEMENT_SCHEMA
 *
 * Return values:
 * VID_RCC                             Request completion code
 * VID_NUM_ASSET_ATTRIBUTES            Number of attributes
 * VID_AM_ATTRIBUTES_BASE              Base for assert management entries entry list. Also first assert management entries name
 * VID_AM_ATTRIBUTES_BASE + 1          Display name
 * VID_AM_ATTRIBUTES_BASE + 2          Data type
 * VID_AM_ATTRIBUTES_BASE + 3          If it is mandatory
 * VID_AM_ATTRIBUTES_BASE + 4          If it should be uinque
 * VID_AM_ATTRIBUTES_BASE + 5          Auto fill script
 * VID_AM_ATTRIBUTES_BASE + 6          Minimal range
 * VID_AM_ATTRIBUTES_BASE + 7          Maximal range
 * VID_AM_ATTRIBUTES_BASE + 8          System tag
 * VID_AM_ATTRIBUTES_BASE + 9          Enum mapping count
 * VID_AM_ATTRIBUTES_BASE + 10 + n*2   n enum key
 * VID_AM_ATTRIBUTES_BASE + 11 + n*2   n enum value
 *
 * Second attribute starts at VID_AM_ATTRIBUTES_BASE + 256
 */
void ClientSession::getAssetManagementSchema(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   AssetManagementSchemaToMessage(&response);
   response.setField(VID_RCC, RCC_SUCCESS);
   sendMessage(response);
}

/**
 * Create new assert attribute
 *
 * Called by:
 * CMD_CREATE_ASSET_ATTRIBUTE
 *
 * Expected input parameters:
 * VID_NAME             attribute name
 * VID_DISPLAY_NAME     display name
 * VID_DATA_TYPE        data type AMDataType
 * VID_IS_MANDATORY     if this attribute is mandatory for filling
 * VID_IS_UNIQUE        if this attribute should be unique
 * VID_SCRIPT           auto fill script
 * VID_RANGE_MIN        min range
 * VID_RANGE_MAX        max range
 * VID_SYSTEM_TYPE      system type AMSystemType
 * VID_ENUM_COUNT       number of items in enum list
 * VID_AM_ENUM_MAP_BASE enum list base (key, value) one by one
 *
 * Return values:
 * VID_RCC                          Request completion code
 */
void ClientSession::createAssetAttribute(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   if (checkSystemAccessRights(SYSTEM_ACCESS_MANAGE_AM_SCHEMA))
   {
      response.setField(VID_RCC, CreateAssetAttribute(request, *this));
   }
   else
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
      writeAuditLog(AUDIT_SYSCFG, false, 0, L"Access denied on creating asset attribute");
   }
   sendMessage(response);
}

/**
 * Update existing asset attribute
 *
 * Called by:
 * CMD_UPDATE_ASSET_ATTRIBUTE
 *
 * Expected input parameters:
 * VID_NAME             assert management attribute name
 * VID_DISPLAY_NAME     display name
 * VID_DATA_TYPE        data type AMDataType
 * VID_IS_MANDATORY     if this attribute is mandatory for filling
 * VID_IS_UNIQUE        if this attribute should be unique
 * VID_SCRIPT           auto fill script
 * VID_RANGE_MIN        min range
 * VID_RANGE_MAX        max range
 * VID_SYSTEM_TYPE      system type AMSystemType
 * VID_ENUM_COUNT       number of items in enum list
 * VID_AM_ENUM_MAP_BASE enum list base (key, value) one by one
 *
 * Return values:
 * VID_RCC                          Request completion code
 */
void ClientSession::updateAssetAttribute(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   if (checkSystemAccessRights(SYSTEM_ACCESS_MANAGE_AM_SCHEMA))
   {
      response.setField(VID_RCC, UpdateAssetAttribute(request, *this));
   }
   else
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
      writeAuditLog(AUDIT_SYSCFG, false, 0, L"Access denied on updating asset attribute");
   }
   sendMessage(response);
}

/**
 * Delete asset attribute
 *
 * Called by:
 * CMD_DELETE_ASSET_ATTRIBUTE
 *
 * Expected input parameters:
 * VID_NAME     attribute name
 *
 * Return values:
 * VID_RCC                          Request completion code
 */
void ClientSession::deleteAssetAttribute(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   if (checkSystemAccessRights(SYSTEM_ACCESS_MANAGE_AM_SCHEMA))
   {
      response.setField(VID_RCC, DeleteAssetAttribute(request, *this));
   }
   else
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
      writeAuditLog(AUDIT_SYSCFG, false, 0, L"Access denied on deleting asset attribute");
   }
   sendMessage(response);
}

/**
 * Set asset property
 *
 * Called by:
 * CMD_SET_ASSET_PROPERTY
 *
 * Expected input parameters:
 * VID_OBJECT_ID     object id
 * VID_NAME          attribute name
 * VID_VALUE         value
 *
 * Return values:
 * VID_RCC                          Request completion code
 * VID_ERROR_TEXT                   Error text if result is not success
 */
void ClientSession::setAssetProperty(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID));
   if (object != nullptr)
   {
      SharedString name = request.getFieldAsSharedString(VID_NAME);
      if (object->checkAccessRights(m_userId, OBJECT_ACCESS_MODIFY))
      {
         if (object->getObjectClass() == OBJECT_ASSET)
         {
            json_t *oldObjectValues = object->toJson(OBJECT_JSON_SERVER_SIDE_ATTRIBUTES);
            SharedString value = request.getFieldAsSharedString(VID_VALUE);
            SharedString oldValue = static_cast<Asset&>(*object).getProperty(name);
            std::pair<uint32_t, String> result = static_cast<Asset&>(*object).setProperty(name, value, m_userId);
            if (result.first == RCC_SUCCESS)
            {
               json_t *newObjectValues = object->toJson(OBJECT_JSON_SERVER_SIDE_ATTRIBUTES);
               writeAuditLogWithValues(AUDIT_OBJECTS, true, object->getId(), oldObjectValues, newObjectValues, L"Asset property %s changed", name.cstr());
               json_decref(newObjectValues);
            }
            else
            {
               response.setField(VID_ERROR_TEXT, result.second);
            }
            json_decref(oldObjectValues);
            response.setField(VID_RCC, result.first);
         }
         else
         {
            response.setField(VID_RCC, RCC_INCOMPATIBLE_OPERATION);
         }
      }
      else
      {
         writeAuditLog(AUDIT_OBJECTS, false, object->getId(), L"Access denied on setting asset property %s", name.cstr());
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   sendMessage(response);
}

/**
 * Delete asset property
 *
 * Called by:
 * CMD_DELETE_ASSET_PROPERTY
 *
 * Expected input parameters:
 * VID_OBJECT_ID     object id
 * VID_NAME          attribute name
 *
 * Return values:
 * VID_RCC                          Request completion code
 */
void ClientSession::deleteAssetProperty(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID));
   if (object != nullptr)
   {
      SharedString name = request.getFieldAsSharedString(VID_NAME);
      if (object->checkAccessRights(m_userId, OBJECT_ACCESS_MODIFY))
      {
         if (object->getObjectClass() == OBJECT_ASSET)
         {
            json_t *oldValue = object->toJson(OBJECT_JSON_SERVER_SIDE_ATTRIBUTES);
            uint32_t result = static_cast<Asset&>(*object).deleteProperty(name, m_userId);
            if (result == RCC_SUCCESS)
            {
               json_t *newValue = object->toJson(OBJECT_JSON_SERVER_SIDE_ATTRIBUTES);
               writeAuditLogWithValues(AUDIT_OBJECTS, true, object->getId(), oldValue, newValue, L"Asset property %s deleted", name.cstr());
               json_decref(newValue);
            }
            else
            {
               response.setField(VID_ERROR_TEXT, L"Attribute is mandatory");
            }
            json_decref(oldValue);
            response.setField(VID_RCC, result);
         }
         else
         {
            response.setField(VID_RCC, RCC_INCOMPATIBLE_OPERATION);
         }
      }
      else
      {
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
         writeAuditLog(AUDIT_OBJECTS, false, object->getId(), L"Access denied on deleting asset property %s", name.cstr());
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   sendMessage(response);
}

/**
 * Link asset with another object
 *
 * Called by:
 * CMD_LINK_ASSET
 *
 * Expected input parameters:
 * VID_ASSET_ID               asset object id
 * VID_OBJECT_ID              other object id
 * VID_SERIAL_NUMBER          optional serial number of object's component to link asset to (object must be a node)
 * VID_UPDATE_IDENTIFICATION  if set, asset identification properties (serial number or MAC address) will be updated from object
 *
 * Return values:
 * VID_RCC                          Request completion code
 * VID_ERROR_TEXT                   Error details (optional)
 */
void ClientSession::linkAsset(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   shared_ptr<Asset> asset = static_pointer_cast<Asset>(FindObjectById(request.getFieldAsUInt32(VID_ASSET_ID), OBJECT_ASSET));
   shared_ptr<NetObj> target = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID));
   if ((asset != nullptr) && (target != nullptr))
   {
      wchar_t componentSerial[64];
      request.getFieldAsString(VID_SERIAL_NUMBER, componentSerial, 64);
      std::pair<uint32_t, String> result = LinkAssetFromClient(asset.get(), target.get(), componentSerial, request.getFieldAsBoolean(VID_UPDATE_IDENTIFICATION), this);
      response.setField(VID_RCC, result.first);
      if (!result.second.isEmpty())
         response.setField(VID_ERROR_TEXT, result.second);
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   sendMessage(response);
}

/**
 * Remove asset's link with another object
 *
 * Called by:
 * CMD_UNLINK_ASSET
 *
 * Expected input parameters:
 * VID_ASSET_ID      asset object id
 *
 * Return values:
 * VID_RCC                          Request completion code
 */
void ClientSession::unlinkAsset(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   shared_ptr<Asset> asset = static_pointer_cast<Asset>(FindObjectById(request.getFieldAsUInt32(VID_ASSET_ID), OBJECT_ASSET));
   if (asset != nullptr)
   {
      response.setField(VID_RCC, UnlinkAssetFromClient(asset.get(), this));
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   sendMessage(response);
}

/**
 * Update network map element location
 */
void ClientSession::updateNetworkMapElementLocaiton(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   shared_ptr<NetworkMap> networkMap = static_pointer_cast<NetworkMap>(FindObjectById(request.getFieldAsUInt32(VID_MAP_ID), OBJECT_NETWORKMAP));
   if (networkMap != nullptr)
   {
      if (networkMap->checkAccessRights(m_userId, OBJECT_ACCESS_MODIFY))
      {
         json_t *oldValue = networkMap->toJson(OBJECT_JSON_SERVER_SIDE_ATTRIBUTES);
         networkMap->updateObjectLocation(request);
         json_t *newValue = networkMap->toJson(OBJECT_JSON_SERVER_SIDE_ATTRIBUTES);
         writeAuditLogWithValues(AUDIT_OBJECTS, true, networkMap->getId(), oldValue, newValue, L"Object %s modified from client", networkMap->getName());
         json_decref(oldValue);
         json_decref(newValue);
         response.setField(VID_RCC, RCC_SUCCESS);
      }
      else
      {
         writeAuditLog(AUDIT_OBJECTS, false, networkMap->getId(), L"Access denied on \"%s\" [%u] network map object location update", networkMap->getName(), networkMap->getId());
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   sendMessage(response);
}

/**
 * Compile mib files
 */
void ClientSession::compileMibs(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   if (checkSystemAccessRights(SYSTEM_ACCESS_MANAGE_SERVER_FILES))
   {
      uint32_t result = CompileMibFiles(this, request.getId());
      if (result == RCC_SUCCESS)
      {
         writeAuditLog(AUDIT_SYSCFG, true, 0, L"MIB compilation started");
      }
      else
      {
         response.setField(VID_RCC, result);
         sendMessage(response);
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
      writeAuditLog(AUDIT_SYSCFG, false, 0, L"Access denied on compiling MIB files");
      sendMessage(response);
   }
}

/**
 * Update peer interface
 *
 * Called by:
 * CMD_UPDATE_PEER_INTERFACE
 *
 * Expected input parameters:
 * VID_LOCAL_INTERFACE_ID      local interface
 * VID_PEER_INTERFACE_ID       peer interface
 *
 * Return values:
 * VID_RCC                          Request completion code
 */
void ClientSession::updatePeerInterface(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   shared_ptr<Interface> localInterface = static_pointer_cast<Interface>(FindObjectById(request.getFieldAsUInt32(VID_LOCAL_INTERFACE_ID), OBJECT_INTERFACE));
   shared_ptr<Interface> peerInterface = static_pointer_cast<Interface>(FindObjectById(request.getFieldAsUInt32(VID_PEER_INTERFACE_ID), OBJECT_INTERFACE));
   if (localInterface != nullptr && peerInterface != nullptr)
   {
      if (localInterface->checkAccessRights(m_userId, OBJECT_ACCESS_MODIFY) && peerInterface->checkAccessRights(m_userId, OBJECT_ACCESS_MODIFY))
      {
         if (LinkInterfaces(localInterface.get(), peerInterface.get()))
         {
            response.setField(VID_RCC, RCC_SUCCESS);
            writeAuditLog(AUDIT_OBJECTS, true, localInterface->getId(), L"Peer interface set to %s [%u]", peerInterface->getName(), peerInterface->getId());
            writeAuditLog(AUDIT_OBJECTS, true, peerInterface->getId(), L"Peer interface set to %s [%u]", localInterface->getName(), localInterface->getId());
         }
         else
         {
            response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
         }
      }
      else
      {
         writeAuditLog(AUDIT_OBJECTS, false, localInterface->getId(), L"Access denied on setting peer interface");
         writeAuditLog(AUDIT_OBJECTS, false, peerInterface->getId(), L"Access denied on setting peer interface");
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   sendMessage(response);
}

/**
 * Clear peer interface
 *
 * Called by:
 * CMD_UPDATE_PEER_INTERFACE
 *
 * Expected input parameters:
 * VID_INTERFACE_ID      interface ID to clear peer from
 *
 * Return values:
 * VID_RCC                          Request completion code
 */
void ClientSession::clearPeerInterface(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   shared_ptr<Interface> iface = static_pointer_cast<Interface>(FindObjectById(request.getFieldAsUInt32(VID_INTERFACE_ID), OBJECT_INTERFACE));
   if (iface != nullptr)
   {
      if (iface->checkAccessRights(m_userId, OBJECT_ACCESS_MODIFY))
      {
         if (iface->getPeerInterfaceId() != 0)
         {
            ClearPeer(iface->getPeerInterfaceId());
            ClearPeer(iface->getId());
         }
         writeAuditLog(AUDIT_OBJECTS, true, iface->getId(), L"Interface peer information cleared");
      }
      else
      {
         writeAuditLog(AUDIT_OBJECTS, false, iface->getId(), L"Access denied on clearing interface peer");
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   sendMessage(response);
}

/**
 * Query AI assistant
 */
void ClientSession::queryAiAssistant(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   if (!checkSystemAccessRights(SYSTEM_ACCESS_USE_AI_ASSISTANT))
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
      sendMessage(response);
      return;
   }

   uint32_t chatId = request.getFieldAsUInt32(VID_CHAT_ID);
   char *userMessage = request.getFieldAsUtf8String(VID_MESSAGE);
   uint32_t rcc;
   shared_ptr<Chat> chat = GetAIAssistantChat(chatId, m_userId, &rcc);
   if (chat != nullptr)
   {
      char *context = request.getFieldAsUtf8String(VID_AI_QUESTION_CONTEXT);
      char *answer = chat->sendRequest(userMessage, context);
      if (answer != nullptr)
      {
         response.setField(VID_RCC, RCC_SUCCESS);
         response.setFieldFromUtf8String(VID_MESSAGE, answer);
         chat->getContextUsage().fillMessage(&response);
         MemFree(answer);
      }
      else
      {
         response.setField(VID_RCC, RCC_SYSTEM_FAILURE);
      }
      MemFree(context);
   }
   else
   {
      response.setField(VID_RCC, rcc);
   }
   MemFree(userMessage);

   sendMessage(response);
}

/**
 * Create new AI assistant chat
 *
 * Called by:
 * CMD_CREATE_AI_ASSISTANT_CHAT
 *
 * Expected input parameters:
 * VID_INCIDENT_ID  (optional) Incident ID to bind chat to
 *
 * Return values:
 * VID_RCC                          Request completion code
 * VID_CHAT_ID                      Created chat ID
 * VID_INCIDENT_ID                  Bound incident ID (if specified)
 */
void ClientSession::createAiAssistantChat(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   if (!checkSystemAccessRights(SYSTEM_ACCESS_USE_AI_ASSISTANT))
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
      sendMessage(response);
      return;
   }

   // Get optional incident ID
   uint32_t incidentId = request.getFieldAsUInt32(VID_INCIDENT_ID);

   uint32_t rcc = RCC_SUCCESS;
   shared_ptr<Chat> chat = nullptr;

   // If incident specified, verify access rights
   if (incidentId != 0)
   {
      shared_ptr<Incident> incident = LoadIncidentById(incidentId);
      if (incident != nullptr)
      {
         shared_ptr<NetObj> sourceObject = FindObjectById(incident->getSourceObjectId());
         if ((sourceObject == nullptr) || !sourceObject->checkAccessRights(m_userId, OBJECT_ACCESS_READ))
         {
            rcc = RCC_ACCESS_DENIED;
         }
         else
         {
            chat = CreateAIAssistantChat(m_userId, incidentId, true, &rcc);
         }
      }
      else
      {
         rcc = RCC_INVALID_INCIDENT_ID;
      }
   }
   else
   {
      chat = CreateAIAssistantChat(m_userId, 0, true, &rcc);
   }

   if (chat != nullptr)
   {
      response.setField(VID_RCC, RCC_SUCCESS);
      response.setField(VID_CHAT_ID, chat->getId());
      if (incidentId != 0)
      {
         response.setField(VID_INCIDENT_ID, incidentId);
      }
   }
   else
   {
      response.setField(VID_RCC, rcc);
   }

   sendMessage(response);
}

/**
 * Clear AI assistant chat history
 *
 * Called by:
 * CMD_CLEAR_AI_ASSISTANT_CHAT
 *
 * Expected input parameters:
 * VID_CHAT_ID     Chat ID
 *
 * Return values:
 * VID_RCC                          Request completion code
 */
void ClientSession::clearAiAssistantChat(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   if (!checkSystemAccessRights(SYSTEM_ACCESS_USE_AI_ASSISTANT))
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
      sendMessage(response);
      return;
   }
   uint32_t chatId = request.getFieldAsUInt32(VID_CHAT_ID);
   response.setField(VID_RCC, ClearAIAssistantChat(chatId, m_userId));
   sendMessage(response);
}

/**
 * Delete AI assistant chat
 *
 * Called by:
 * CMD_DELETE_AI_ASSISTANT_CHAT
 *
 * Expected input parameters:
 * VID_CHAT_ID     Chat ID
 *
 * Return values:
 * VID_RCC                          Request completion code
 */
void ClientSession::deleteAiAssistantChat(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   if (!checkSystemAccessRights(SYSTEM_ACCESS_USE_AI_ASSISTANT))
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
      sendMessage(response);
      return;
   }
   uint32_t chatId = request.getFieldAsUInt32(VID_CHAT_ID);
   response.setField(VID_RCC, DeleteAIAssistantChat(chatId, m_userId));
   sendMessage(response);
}

/**
 * Get saved AI assistant chats of current user
 *
 * Called by:
 * CMD_GET_AI_ASSISTANT_CHATS
 *
 * Return values:
 * VID_RCC                          Request completion code
 * VID_NUM_ELEMENTS                 Number of chats
 * VID_ELEMENT_LIST_BASE            Chat list (10 fields per chat)
 */
void ClientSession::getAiAssistantChats(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   if (!checkSystemAccessRights(SYSTEM_ACCESS_USE_AI_ASSISTANT))
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
      sendMessage(response);
      return;
   }

   std::vector<AIChatSummary> chats;
   uint32_t rcc = GetAIAssistantChats(m_userId, &chats);
   if (rcc == RCC_SUCCESS)
   {
      uint32_t fieldId = VID_ELEMENT_LIST_BASE;
      for(const AIChatSummary& c : chats)
      {
         c.fillMessage(&response, fieldId);
         fieldId += 10;
      }
      response.setField(VID_NUM_ELEMENTS, static_cast<uint32_t>(chats.size()));
   }
   response.setField(VID_RCC, rcc);
   sendMessage(response);
}

/**
 * Get history of saved AI assistant chat
 *
 * Called by:
 * CMD_GET_AI_ASSISTANT_CHAT_HISTORY
 *
 * Expected input parameters:
 * VID_CHAT_ID     Chat ID
 *
 * Return values:
 * VID_RCC                          Request completion code
 * VID_ELEMENT_LIST_BASE            Chat summary (10 fields)
 * VID_NUM_ELEMENTS                 Number of messages
 * VID_ELEMENT_LIST_BASE + 10       Messages (10 fields per message)
 */
void ClientSession::getAiAssistantChatHistory(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   if (!checkSystemAccessRights(SYSTEM_ACCESS_USE_AI_ASSISTANT))
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
      sendMessage(response);
      return;
   }

   AIChatSummary summary;
   std::vector<AIChatHistoryMessage> messages;
   uint32_t rcc = GetAIAssistantChatHistory(request.getFieldAsUInt32(VID_CHAT_ID), m_userId, &summary, &messages);
   if (rcc == RCC_SUCCESS)
   {
      summary.fillMessage(&response, VID_ELEMENT_LIST_BASE);
      uint32_t fieldId = VID_ELEMENT_LIST_BASE + 10;
      for(const AIChatHistoryMessage& m : messages)
      {
         response.setFieldFromTime(fieldId, m.timestamp);
         response.setField(fieldId + 1, m.prompt);
         response.setFieldFromUtf8String(fieldId + 2, m.text.c_str());
         fieldId += 10;
      }
      response.setField(VID_NUM_ELEMENTS, static_cast<uint32_t>(messages.size()));
   }
   response.setField(VID_RCC, rcc);
   sendMessage(response);
}

/**
 * Update title or pinned flag of saved AI assistant chat
 *
 * Called by:
 * CMD_UPDATE_AI_ASSISTANT_CHAT
 *
 * Expected input parameters:
 * VID_CHAT_ID     Chat ID
 * VID_TITLE       (optional) New title
 * VID_IS_PINNED   (optional) New pinned flag
 *
 * Return values:
 * VID_RCC                          Request completion code
 */
void ClientSession::updateAiAssistantChat(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   if (!checkSystemAccessRights(SYSTEM_ACCESS_USE_AI_ASSISTANT))
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
      sendMessage(response);
      return;
   }

   uint32_t chatId = request.getFieldAsUInt32(VID_CHAT_ID);
   uint32_t rcc = RCC_SUCCESS;
   if (request.isFieldExist(VID_TITLE))
   {
      wchar_t title[256];
      request.getFieldAsString(VID_TITLE, title, 256);
      TrimW(title);
      rcc = RenameAIAssistantChat(chatId, m_userId, title);
   }
   if ((rcc == RCC_SUCCESS) && request.isFieldExist(VID_IS_PINNED))
   {
      rcc = SetAIAssistantChatPinned(chatId, m_userId, request.getFieldAsBoolean(VID_IS_PINNED));
   }
   response.setField(VID_RCC, rcc);
   sendMessage(response);
}

/**
 * Request AI assistant comment for given alarm
 *
 * Called by:
 * CMD_REQUEST_AI_ASSISTANT_COMMENT
 *
 * Expected input parameters:
 * VID_ALARM_ID     Alarm ID
 *
 * Return values:
 * VID_RCC                          Request completion code
 * VID_MESSAGE                      Comment text if request completed successfully
 */
void ClientSession::requestAiAssistantComment(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   if (!checkSystemAccessRights(SYSTEM_ACCESS_USE_AI_ASSISTANT))
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
      sendMessage(response);
      return;
   }

   uint32_t alarmId = request.getFieldAsUInt32(VID_ALARM_ID);
   Alarm *alarm = FindAlarmById(alarmId);
   if (alarm != nullptr)
   {
      shared_ptr<NetObj> object = FindObjectById(alarm->getSourceObject());
      if ((object != nullptr) && object->checkAccessRights(m_userId, OBJECT_ACCESS_READ | OBJECT_ACCESS_READ_ALARMS) &&
          alarm->checkCategoryAccess(this))
      {
         String text = alarm->requestAIAssistantComment(m_userId);
         if (!text.isEmpty())
         {
            response.setField(VID_RCC, RCC_SUCCESS);
            response.setField(VID_MESSAGE, text);
         }
         else
         {
            response.setField(VID_RCC, RCC_RESOURCE_NOT_AVAILABLE);
         }
      }
      else
      {
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
      }
      delete alarm; // FindAlarmById() creates copy of alarm
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_ALARM_ID);
   }

   sendMessage(response);
}

/**
 * Get list of AI skills and tools (with disabled status)
 */
void ClientSession::getAiSkillsAndTools(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   if (checkSystemAccessRights(SYSTEM_ACCESS_MANAGE_AI_SKILLS) || checkSystemAccessRights(SYSTEM_ACCESS_USE_AI_ASSISTANT))
   {
      FillAISkillsAndToolsMessage(&response);
      response.setField(VID_RCC, RCC_SUCCESS);
   }
   else
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }
   sendMessage(response);
}

/**
 * Modify AI disabled list (add/remove items)
 */
void ClientSession::modifyAiDisabledList(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   if (checkSystemAccessRights(SYSTEM_ACCESS_MANAGE_AI_SKILLS))
   {
      bool add = !request.getFieldAsBoolean(VID_IS_DELETED);
      TCHAR typeStr[2];
      request.getFieldAsString(VID_ITEM_TYPE, typeStr, 2);
      char name[128];
      request.getFieldAsUtf8String(VID_NAME, name, 128);

      bool success;
      if (add)
         success = AddAIDisabledItem(static_cast<char>(typeStr[0]), name);
      else
         success = RemoveAIDisabledItem(static_cast<char>(typeStr[0]), name);

      if (success)
      {
         response.setField(VID_RCC, RCC_SUCCESS);
         writeAuditLog(AUDIT_SYSCFG, true, 0, L"AI %s \"%hs\" %s disabled list",
            (typeStr[0] == 'S') ? L"skill" : L"function", name,
            add ? L"added to" : L"removed from");
      }
      else
      {
         response.setField(VID_RCC, RCC_DB_FAILURE);
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }
   sendMessage(response);
}

/**
 * Get AI tasks
 */
void ClientSession::getAiTasks(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   FillAITaskListMessage(&response, m_userId);
   response.setField(VID_RCC, RCC_SUCCESS);
   sendMessage(response);
}

/**
 * Delete AI task
 */
void ClientSession::deleteAiTask(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   uint32_t taskId = request.getFieldAsUInt32(VID_TASK_ID);
   uint32_t rcc = DeleteAITask(taskId, m_userId);
   response.setField(VID_RCC, rcc);
   if (rcc == RCC_SUCCESS)
   {
      writeAuditLog(AUDIT_SYSCFG, true, 0, L"AI task %u deleted", taskId);
   }
   else if (rcc == RCC_ACCESS_DENIED)
   {
      writeAuditLog(AUDIT_SYSCFG, false, 0, L"Access denied on deleting AI task %u", taskId);
   }
   sendMessage(response);
}

/**
 * Add AI task
 */
void ClientSession::addAiTask(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   if (checkSystemAccessRights(SYSTEM_ACCESS_USE_AI_ASSISTANT) || checkSystemAccessRights(SYSTEM_ACCESS_MANAGE_AI_TASKS))
   {
      wchar_t *description = request.getFieldAsString(VID_DESCRIPTION);
      wchar_t *prompt = request.getFieldAsString(VID_PROMPT);
      if ((description != nullptr) && (prompt != nullptr) && (description[0] != 0) && (prompt[0] != 0))
      {
         uint32_t taskId = RegisterAITask(description, m_userId, prompt);
         response.setField(VID_RCC, RCC_SUCCESS);
         response.setField(VID_TASK_ID, taskId);
         writeAuditLog(AUDIT_SYSCFG, true, 0, L"AI task %u added", taskId);
      }
      else
      {
         response.setField(VID_RCC, RCC_INVALID_ARGUMENT);
      }
      MemFree(description);
      MemFree(prompt);
   }
   else
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
      writeAuditLog(AUDIT_SYSCFG, false, 0, L"Access denied on adding AI task");
   }
   sendMessage(response);
}

/**
 * Handle AI assistant question response from client
 *
 * Called by:
 * CMD_AI_ASSISTANT_RESPONSE
 *
 * Expected input parameters:
 * VID_CHAT_ID              Chat ID
 * VID_AI_QUESTION_ID       Question ID
 * VID_AI_RESPONSE_POSITIVE Response for binary questions (true/false)
 * VID_AI_RESPONSE_OPTION   Selected option index for multiple choice (-1 if not applicable)
 *
 * Return values:
 * VID_RCC                  Request completion code
 */
void ClientSession::handleAiQuestionResponse(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   if (checkSystemAccessRights(SYSTEM_ACCESS_USE_AI_ASSISTANT))
   {
      uint32_t chatId = request.getFieldAsUInt32(VID_CHAT_ID);
      uint32_t rcc;
      shared_ptr<Chat> chat = GetAIAssistantChat(chatId, m_userId, &rcc);
      if (chat != nullptr)
      {
         uint64_t questionId = request.getFieldAsUInt64(VID_AI_QUESTION_ID);
         bool positive = request.getFieldAsBoolean(VID_AI_RESPONSE_POSITIVE);
         int32_t selectedOption = request.getFieldAsInt32(VID_AI_RESPONSE_OPTION);
         chat->handleQuestionResponse(questionId, positive, selectedOption);
         response.setField(VID_RCC, RCC_SUCCESS);
      }
      else
      {
         response.setField(VID_RCC, rcc);
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }

   sendMessage(response);
}

/**
 * Get AI messages for current user
 *
 * Called by:
 * CMD_GET_AI_MESSAGES
 */
void ClientSession::getAIMessages(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   unique_ptr<SharedObjectArray<AIMessage>> messages = GetAIMessagesForUser(m_userId);
   response.setField(VID_NUM_ELEMENTS, static_cast<uint32_t>(messages->size()));
   uint32_t fieldId = VID_ELEMENT_LIST_BASE;
   for (int i = 0; i < messages->size(); i++)
   {
      messages->get(i)->fillMessage(&response, fieldId, m_userId);
      fieldId += 20;
   }
   response.setField(VID_RCC, RCC_SUCCESS);

   sendMessage(response);
}

/**
 * Set AI message status (read, approve, reject)
 *
 * Called by:
 * CMD_SET_AI_MESSAGE_STATUS
 *
 * Expected input parameters:
 * VID_AI_MESSAGE_ID    Message ID
 * VID_AI_MESSAGE_STATUS New status (1=read, 2=approved, 3=rejected)
 */
void ClientSession::setAIMessageStatus(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   uint32_t messageId = request.getFieldAsUInt32(VID_AI_MESSAGE_ID);
   AIMessageStatus newStatus = AIMessageStatusFromInt(request.getFieldAsInt32(VID_AI_MESSAGE_STATUS));

   uint32_t rcc;
   switch (newStatus)
   {
      case AI_MSG_STATUS_READ:
         rcc = MarkAIMessageAsRead(messageId, m_userId);
         break;
      case AI_MSG_STATUS_APPROVED:
         rcc = ApproveAIMessage(messageId, m_userId);
         break;
      case AI_MSG_STATUS_REJECTED:
         rcc = RejectAIMessage(messageId, m_userId);
         break;
      default:
         rcc = RCC_INVALID_ARGUMENT;
         break;
   }

   response.setField(VID_RCC, rcc);
   sendMessage(response);
}

/**
 * Delete AI message
 *
 * Called by:
 * CMD_DELETE_AI_MESSAGE
 *
 * Expected input parameters:
 * VID_AI_MESSAGE_ID    Message ID
 */
void ClientSession::deleteAIMessage(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   uint32_t messageId = request.getFieldAsUInt32(VID_AI_MESSAGE_ID);
   uint32_t rcc = DeleteAIMessage(messageId, m_userId);

   response.setField(VID_RCC, rcc);
   sendMessage(response);
}

/**
 * Get AI memory entries readable by current user
 *
 * Called by:
 * CMD_GET_AI_MEMORY
 */
void ClientSession::getAiMemory(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   FillAIMemoryListMessage(&response, m_userId);
   response.setField(VID_RCC, RCC_SUCCESS);
   sendMessage(response);
}

/**
 * Create or modify AI memory entry. Access is checked by the memory store based on entry scope and user rights.
 *
 * Called by:
 * CMD_MODIFY_AI_MEMORY_ENTRY
 *
 * Expected input parameters:
 * VID_RECORD_ID      Entry ID (0 to create new entry)
 * VID_MEMORY_SCOPE   Scope (create only): 0 = environment, 1 = user, 2 = object
 * VID_SCOPE_ID       Scope ID (create only): user ID or object ID
 * VID_TITLE          Title (optional on modify)
 * VID_MESSAGE        Content (optional on modify)
 * VID_LOCKED         Locked flag (optional on modify)
 */
void ClientSession::modifyAiMemoryEntry(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   uint32_t entryId = request.getFieldAsUInt32(VID_RECORD_ID);
   char *title = request.isFieldExist(VID_TITLE) ? request.getFieldAsUtf8String(VID_TITLE) : nullptr;
   char *content = request.isFieldExist(VID_MESSAGE) ? request.getFieldAsUtf8String(VID_MESSAGE) : nullptr;

   uint32_t rcc;
   std::string errorText;
   if (entryId == 0)
   {
      int scope = request.getFieldAsInt16(VID_MEMORY_SCOPE);
      if ((scope >= 0) && (scope <= 2))
      {
         rcc = CreateAIMemoryEntry(static_cast<AIMemoryScope>(scope), request.getFieldAsUInt32(VID_SCOPE_ID), CHECK_NULL_EX_A(title), CHECK_NULL_EX_A(content),
            request.getFieldAsBoolean(VID_LOCKED), false, m_userId, &entryId, &errorText);
      }
      else
      {
         rcc = RCC_INVALID_ARGUMENT;
      }
   }
   else
   {
      json_t *changes = json_object();
      if (title != nullptr)
         json_object_set_new(changes, "title", json_string(title));
      if (content != nullptr)
         json_object_set_new(changes, "content", json_string(content));
      if (request.isFieldExist(VID_LOCKED))
         json_object_set_new(changes, "locked", json_boolean(request.getFieldAsBoolean(VID_LOCKED)));
      rcc = ModifyAIMemoryEntry(entryId, changes, false, m_userId, &errorText);
      json_decref(changes);
   }

   response.setField(VID_RCC, rcc);
   if (rcc == RCC_SUCCESS)
   {
      response.setField(VID_RECORD_ID, entryId);
      writeAuditLog(AUDIT_AI, true, 0, L"AI memory entry [%u] %s", entryId, (request.getFieldAsUInt32(VID_RECORD_ID) == 0) ? L"created" : L"modified");
   }
   else
   {
      if (!errorText.empty())
         response.setFieldFromUtf8String(VID_ERROR_TEXT, errorText.c_str());
      if (rcc == RCC_ACCESS_DENIED)
         writeAuditLog(AUDIT_AI, false, 0, L"Access denied on changing AI memory entry [%u]", entryId);
   }
   MemFree(title);
   MemFree(content);
   sendMessage(response);
}

/**
 * Delete AI memory entry
 *
 * Called by:
 * CMD_DELETE_AI_MEMORY_ENTRY
 *
 * Expected input parameters:
 * VID_RECORD_ID   Entry ID
 */
void ClientSession::deleteAiMemoryEntry(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   uint32_t entryId = request.getFieldAsUInt32(VID_RECORD_ID);
   uint32_t rcc = DeleteAIMemoryEntry(entryId, false, m_userId);
   response.setField(VID_RCC, rcc);
   if (rcc == RCC_SUCCESS)
      writeAuditLog(AUDIT_AI, true, 0, L"AI memory entry [%u] deleted", entryId);
   else if (rcc == RCC_ACCESS_DENIED)
      writeAuditLog(AUDIT_AI, false, 0, L"Access denied on deleting AI memory entry [%u]", entryId);
   sendMessage(response);
}

/**
 * Get AI operator instances
 *
 * Called by:
 * CMD_GET_AI_OPERATORS
 */
void ClientSession::getAiOperators(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   if (checkSystemAccessRights(SYSTEM_ACCESS_MANAGE_AI_OPERATORS))
   {
      FillAIOperatorListMessage(&response);
      response.setField(VID_RCC, RCC_SUCCESS);
   }
   else
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }
   sendMessage(response);
}

/**
 * Create or modify AI operator instance
 *
 * Called by:
 * CMD_MODIFY_AI_OPERATOR
 *
 * Expected input parameters:
 * VID_AI_OPERATOR_ID   Instance ID (0 to create new instance)
 * VID_NAME             Instance name (optional on modify)
 * VID_DESCRIPTION      Description (optional)
 * VID_ENABLED          Enable flag (optional)
 * VID_FILTER           Scope filter (optional)
 * VID_AI_MODEL_SLOT    Model slot name (optional)
 * VID_MIN_INTERVAL     Minimum execution interval in seconds (optional)
 * VID_MAX_INTERVAL     Maximum execution interval in seconds (optional)
 * VID_AI_TOKEN_BUDGET  Daily LLM token budget, 0 = unlimited (optional)
 * VID_PROMPT           Persona prompt (optional)
 * VID_RETENTION_TIME   Observation retention days, 0 = server default (optional)
 * VID_MAX_RECORDS      Observation record cap, 0 = server default (optional)
 * VID_INSTRUCTIONS     Standing instructions (optional)
 * VID_LOCKED           Standing instructions lock flag (optional)
 * VID_USER_ID          Owner user ID - account the instance executes as (optional, defaults to AI operator account on create)
 *
 * Return values:
 * VID_RCC              Request completion code
 * VID_AI_OPERATOR_ID   Instance ID (on success)
 */
void ClientSession::modifyAiOperator(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   if (checkSystemAccessRights(SYSTEM_ACCESS_MANAGE_AI_OPERATORS))
   {
      json_t *config = json_object();

      static const struct { uint32_t fieldId; const char *tag; } stringFields[] =
      {
         { VID_NAME, "name" },
         { VID_DESCRIPTION, "description" },
         { VID_FILTER, "scopeFilter" },
         { VID_AI_MODEL_SLOT, "modelSlot" },
         { VID_PROMPT, "personaPrompt" },
         { VID_INSTRUCTIONS, "instructions" },
         { 0, nullptr }
      };
      for(int i = 0; stringFields[i].tag != nullptr; i++)
      {
         if (request.isFieldExist(stringFields[i].fieldId))
         {
            char *value = request.getFieldAsUtf8String(stringFields[i].fieldId);
            json_object_set_new(config, stringFields[i].tag, json_string(CHECK_NULL_EX_A(value)));
            MemFree(value);
         }
      }

      if (request.isFieldExist(VID_ENABLED))
         json_object_set_new(config, "enabled", json_boolean(request.getFieldAsBoolean(VID_ENABLED)));
      if (request.isFieldExist(VID_LOCKED))
         json_object_set_new(config, "instructionsLocked", json_boolean(request.getFieldAsBoolean(VID_LOCKED)));
      if (request.isFieldExist(VID_MIN_INTERVAL))
         json_object_set_new(config, "minInterval", json_integer(request.getFieldAsUInt32(VID_MIN_INTERVAL)));
      if (request.isFieldExist(VID_MAX_INTERVAL))
         json_object_set_new(config, "maxInterval", json_integer(request.getFieldAsUInt32(VID_MAX_INTERVAL)));
      if (request.isFieldExist(VID_AI_TOKEN_BUDGET))
         json_object_set_new(config, "dailyTokenBudget", json_integer(request.getFieldAsUInt32(VID_AI_TOKEN_BUDGET)));
      if (request.isFieldExist(VID_RETENTION_TIME))
         json_object_set_new(config, "observationRetentionDays", json_integer(request.getFieldAsUInt32(VID_RETENTION_TIME)));
      if (request.isFieldExist(VID_MAX_RECORDS))
         json_object_set_new(config, "observationMaxRecords", json_integer(request.getFieldAsUInt32(VID_MAX_RECORDS)));
      bool ownerGiven = request.isFieldExist(VID_USER_ID);
      if (ownerGiven)
         json_object_set_new(config, "ownerUserId", json_integer(request.getFieldAsUInt32(VID_USER_ID)));

      uint32_t instanceId = request.getFieldAsUInt32(VID_AI_OPERATOR_ID);
      bool create = (instanceId == 0);
      bool ownerDenied = false;
      uint32_t rcc = create ? CreateAIOperatorInstance(config, m_userId, &instanceId) : ModifyAIOperatorInstance(instanceId, config, m_userId, &ownerDenied);
      json_decref(config);
      response.setField(VID_RCC, rcc);
      if (rcc == RCC_SUCCESS)
      {
         response.setField(VID_AI_OPERATOR_ID, instanceId);
         writeAuditLog(AUDIT_SYSCFG, true, 0, L"AI operator instance [%u] %s", instanceId, create ? L"created" : L"modified");
         if (ownerGiven)
            writeAuditLog(AUDIT_SYSCFG, true, 0, L"AI operator instance [%u] owner set to user [%u]", instanceId, request.getFieldAsUInt32(VID_USER_ID));
      }
      else if (rcc == RCC_ACCESS_DENIED)
      {
         if (create)   // Creation can only be denied because of owner selection
            writeAuditLog(AUDIT_SYSCFG, false, 0, L"Access denied on setting user [%u] as owner of new AI operator instance", request.getFieldAsUInt32(VID_USER_ID));
         else if (ownerDenied)
            writeAuditLog(AUDIT_SYSCFG, false, 0, L"Access denied on setting user [%u] as owner of AI operator instance [%u]", request.getFieldAsUInt32(VID_USER_ID), instanceId);
         else
            writeAuditLog(AUDIT_SYSCFG, false, 0, L"Access denied on changing AI operator instance [%u]", instanceId);
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
      writeAuditLog(AUDIT_SYSCFG, false, 0, L"Access denied on changing AI operator instance");
   }
   sendMessage(response);
}

/**
 * Delete AI operator instance
 *
 * Called by:
 * CMD_DELETE_AI_OPERATOR
 *
 * Expected input parameters:
 * VID_AI_OPERATOR_ID   Instance ID
 */
void ClientSession::deleteAiOperator(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   uint32_t instanceId = request.getFieldAsUInt32(VID_AI_OPERATOR_ID);
   if (checkSystemAccessRights(SYSTEM_ACCESS_MANAGE_AI_OPERATORS))
   {
      uint32_t rcc = DeleteAIOperatorInstance(instanceId, m_userId);
      response.setField(VID_RCC, rcc);
      if (rcc == RCC_SUCCESS)
         writeAuditLog(AUDIT_SYSCFG, true, 0, L"AI operator instance [%u] deleted", instanceId);
      else if (rcc == RCC_ACCESS_DENIED)
         writeAuditLog(AUDIT_SYSCFG, false, 0, L"Access denied on deleting AI operator instance [%u]", instanceId);
   }
   else
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
      writeAuditLog(AUDIT_SYSCFG, false, 0, L"Access denied on deleting AI operator instance [%u]", instanceId);
   }
   sendMessage(response);
}

/**
 * Reset AI operator instance accumulated state (memento, focus, watch list, cycle counter)
 *
 * Called by:
 * CMD_RESET_AI_OPERATOR
 *
 * Expected input parameters:
 * VID_AI_OPERATOR_ID   Instance ID
 */
void ClientSession::resetAiOperator(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   uint32_t instanceId = request.getFieldAsUInt32(VID_AI_OPERATOR_ID);
   if (checkSystemAccessRights(SYSTEM_ACCESS_MANAGE_AI_OPERATORS))
   {
      uint32_t rcc = ResetAIOperatorInstanceMemento(instanceId, m_userId);
      response.setField(VID_RCC, rcc);
      if (rcc == RCC_SUCCESS)
         writeAuditLog(AUDIT_SYSCFG, true, 0, L"AI operator instance [%u] accumulated state reset", instanceId);
      else if (rcc == RCC_ACCESS_DENIED)
         writeAuditLog(AUDIT_SYSCFG, false, 0, L"Access denied on resetting AI operator instance [%u]", instanceId);
   }
   else
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
      writeAuditLog(AUDIT_SYSCFG, false, 0, L"Access denied on resetting AI operator instance [%u]", instanceId);
   }
   sendMessage(response);
}

/**
 * Set AI operator observation state (acknowledge/dismiss)
 *
 * Called by:
 * CMD_SET_AI_OBSERVATION_STATE
 *
 * Expected input parameters:
 * VID_AI_OBSERVATION_ID   Observation ID
 * VID_STATE               New state (0=new, 1=acknowledged, 2=dismissed)
 */
void ClientSession::setAiObservationState(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   int state = request.getFieldAsInt32(VID_STATE);
   if ((state >= 0) && (state <= 2))
   {
      int64_t observationId = request.getFieldAsInt64(VID_AI_OBSERVATION_ID);
      AIObservationState newState = static_cast<AIObservationState>(state);

      // Access control (per-object, or AI operator management right for server-level observations)
      // is enforced inside UpdateAIOperatorObservationState()
      uint32_t objectId = 0;
      uint32_t rcc = UpdateAIOperatorObservationState(observationId, newState, m_userId, &objectId);
      if (rcc == RCC_SUCCESS)
         writeAuditLog(AUDIT_OBJECTS, true, objectId, L"AI operator observation [" INT64_FMT L"] state changed to %s", observationId,
            (newState == AIObservationState::ACKNOWLEDGED) ? L"acknowledged" : ((newState == AIObservationState::DISMISSED) ? L"dismissed" : L"new"));
      else if (rcc == RCC_ACCESS_DENIED)
         writeAuditLog(AUDIT_OBJECTS, false, objectId, L"Access denied on changing state of AI operator observation [" INT64_FMT L"]", observationId);
      response.setField(VID_RCC, rcc);
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_ARGUMENT);
   }
   sendMessage(response);
}

/**
 * Get standing checks of AI operator instance
 *
 * Called by:
 * CMD_GET_AI_OPERATOR_CHECKS
 *
 * Expected input parameters:
 * VID_AI_OPERATOR_ID   Instance ID
 */
void ClientSession::getAiOperatorChecks(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   if (checkSystemAccessRights(SYSTEM_ACCESS_MANAGE_AI_OPERATORS))
   {
      response.setField(VID_RCC, FillAIOperatorCheckListMessage(request.getFieldAsUInt32(VID_AI_OPERATOR_ID), &response));
   }
   else
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }
   sendMessage(response);
}

/**
 * Create or modify standing check of AI operator instance
 *
 * Called by:
 * CMD_MODIFY_AI_OPERATOR_CHECK
 *
 * Expected input parameters:
 * VID_AI_OPERATOR_ID     Instance ID
 * VID_CHECK_ID           Check ID (0 to create new check)
 * VID_NAME               Check name (optional on modify)
 * VID_DESCRIPTION        Description (optional)
 * VID_ENABLED            Enable flag (optional)
 * VID_LOCKED             Lock flag (optional)
 * VID_SCRIPT             NXSL source (optional on modify)
 * VID_POLLING_INTERVAL   Run interval in seconds (optional)
 * VID_OBJECT_ID          Bound object ID, 0 = none (optional)
 * VID_ACTION_TYPE        Action: 0 = wake, 1 = observe (optional)
 * VID_COOLDOWN           Cooldown in seconds (optional)
 * VID_RENOTIFY_INTERVAL  Renotify interval in seconds (optional)
 *
 * Return values:
 * VID_RCC                Request completion code
 * VID_CHECK_ID           Check ID (on success)
 * VID_ERROR_TEXT         Diagnostic message (on validation or compilation failure)
 */
void ClientSession::modifyAiOperatorCheck(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   uint32_t instanceId = request.getFieldAsUInt32(VID_AI_OPERATOR_ID);
   uint32_t checkId = request.getFieldAsUInt32(VID_CHECK_ID);
   if (checkSystemAccessRights(SYSTEM_ACCESS_MANAGE_AI_OPERATORS))
   {
      json_t *config = json_object();

      static const struct { uint32_t fieldId; const char *tag; } stringFields[] =
      {
         { VID_NAME, "name" },
         { VID_DESCRIPTION, "description" },
         { VID_SCRIPT, "source" },
         { 0, nullptr }
      };
      for(int i = 0; stringFields[i].tag != nullptr; i++)
      {
         if (request.isFieldExist(stringFields[i].fieldId))
         {
            char *value = request.getFieldAsUtf8String(stringFields[i].fieldId);
            json_object_set_new(config, stringFields[i].tag, json_string(CHECK_NULL_EX_A(value)));
            MemFree(value);
         }
      }

      static const struct { uint32_t fieldId; const char *tag; } integerFields[] =
      {
         { VID_POLLING_INTERVAL, "interval" },
         { VID_OBJECT_ID, "objectId" },
         { VID_ACTION_TYPE, "action" },
         { VID_COOLDOWN, "cooldown" },
         { VID_RENOTIFY_INTERVAL, "renotifyInterval" },
         { 0, nullptr }
      };
      for(int i = 0; integerFields[i].tag != nullptr; i++)
      {
         if (request.isFieldExist(integerFields[i].fieldId))
            json_object_set_new(config, integerFields[i].tag, json_integer(request.getFieldAsUInt32(integerFields[i].fieldId)));
      }

      if (request.isFieldExist(VID_ENABLED))
         json_object_set_new(config, "enabled", json_boolean(request.getFieldAsBoolean(VID_ENABLED)));
      if (request.isFieldExist(VID_LOCKED))
         json_object_set_new(config, "locked", json_boolean(request.getFieldAsBoolean(VID_LOCKED)));

      bool create = (checkId == 0);
      MutableString errorText;
      uint32_t rcc = create ?
         CreateAIOperatorCheck(instanceId, config, m_userId, &checkId, &errorText) :
         ModifyAIOperatorCheck(instanceId, checkId, config, m_userId, &errorText);
      json_decref(config);
      response.setField(VID_RCC, rcc);
      if (rcc == RCC_SUCCESS)
      {
         response.setField(VID_CHECK_ID, checkId);
         writeAuditLog(AUDIT_SYSCFG, true, 0, L"Standing check [%u] of AI operator instance [%u] %s", checkId, instanceId, create ? L"created" : L"modified");
      }
      else if (rcc == RCC_ACCESS_DENIED)
      {
         writeAuditLog(AUDIT_SYSCFG, false, 0, L"Access denied on changing standing check of AI operator instance [%u]", instanceId);
      }
      else if (!errorText.isEmpty())
      {
         response.setField(VID_ERROR_TEXT, errorText);
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
      writeAuditLog(AUDIT_SYSCFG, false, 0, L"Access denied on changing standing check of AI operator instance [%u]", instanceId);
   }
   sendMessage(response);
}

/**
 * Delete standing check of AI operator instance
 *
 * Called by:
 * CMD_DELETE_AI_OPERATOR_CHECK
 *
 * Expected input parameters:
 * VID_AI_OPERATOR_ID   Instance ID
 * VID_CHECK_ID         Check ID
 */
void ClientSession::deleteAiOperatorCheck(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   uint32_t instanceId = request.getFieldAsUInt32(VID_AI_OPERATOR_ID);
   uint32_t checkId = request.getFieldAsUInt32(VID_CHECK_ID);
   if (checkSystemAccessRights(SYSTEM_ACCESS_MANAGE_AI_OPERATORS))
   {
      uint32_t rcc = DeleteAIOperatorCheck(instanceId, checkId, m_userId);
      response.setField(VID_RCC, rcc);
      if (rcc == RCC_SUCCESS)
         writeAuditLog(AUDIT_SYSCFG, true, 0, L"Standing check [%u] of AI operator instance [%u] deleted", checkId, instanceId);
      else if (rcc == RCC_ACCESS_DENIED)
         writeAuditLog(AUDIT_SYSCFG, false, 0, L"Access denied on deleting standing check [%u] of AI operator instance [%u]", checkId, instanceId);
   }
   else
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
      writeAuditLog(AUDIT_SYSCFG, false, 0, L"Access denied on deleting standing check [%u] of AI operator instance [%u]", checkId, instanceId);
   }
   sendMessage(response);
}

/**
 * Get standing instructions history of AI operator instance
 *
 * Called by:
 * CMD_GET_AI_OPERATOR_INSTR_HISTORY
 *
 * Expected input parameters:
 * VID_AI_OPERATOR_ID   Instance ID
 *
 * Return values:
 * VID_RCC              Request completion code
 * VID_NUM_ELEMENTS     Number of history records
 * Records starting at VID_ELEMENT_LIST_BASE with stride 10: record ID, iteration, timestamp, previous text
 */
void ClientSession::getAiOperatorInstructionsHistory(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   if (checkSystemAccessRights(SYSTEM_ACCESS_MANAGE_AI_OPERATORS))
   {
      response.setField(VID_RCC, FillAIOperatorInstructionsHistoryMessage(request.getFieldAsUInt32(VID_AI_OPERATOR_ID), &response));
   }
   else
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }
   sendMessage(response);
}

/**
 * Get list of SM-CLP parameters supported by given node
 */
void ClientSession::getSmclpProperties(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID));
   if (object != nullptr)
   {
      if (object->checkAccessRights(m_userId, OBJECT_ACCESS_READ))
      {
         // Same source selection as for agent metric lists: templates and clusters get merged list from all nodes
         StringSet metrics;
         shared_ptr<Node> node;
         switch(GetMetricListSource(*object, &node))
         {
            case MetricListSource::NODE:
               response.setField(VID_RCC, RCC_SUCCESS);
               if (node != nullptr)
                  node->getSmclpMetrics(&metrics);
               break;
            case MetricListSource::ALL_NODES:
               response.setField(VID_RCC, RCC_SUCCESS);
               g_idxNodeById.forEach(
                  [&metrics] (NetObj *object)
                  {
                     static_cast<Node*>(object)->getSmclpMetrics(&metrics);
                     return _CONTINUE;
                  });
               break;
            default:
               response.setField(VID_RCC, RCC_INCOMPATIBLE_OPERATION);
               break;
         }
         response.setField(VID_PROPERTIES, metrics);
      }
      else
      {
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   sendMessage(response);
}

/**
 * Get list of objects of BACnet device of given node or sensor (sensor's device is read through its gateway node)
 */
void ClientSession::getBACnetDeviceObjects(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID));
   if (object == nullptr)
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
      sendMessage(response);
      return;
   }

   if (!object->checkAccessRights(m_userId, OBJECT_ACCESS_READ_AGENT))
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
      sendMessage(response);
      return;
   }

   ObjectArray<BACnetObjectInfo> objects(64, 64, Ownership::True);
   uint32_t rcc = ReadBACnetDeviceObjects(*object, &objects);
   response.setField(VID_RCC, rcc);
   if (rcc == RCC_SUCCESS)
   {
      response.setField(VID_NUM_ELEMENTS, objects.size());
      uint32_t fieldId = VID_ELEMENT_LIST_BASE;
      for(int i = 0; i < objects.size(); i++, fieldId += 10)
      {
         BACnetObjectInfo *o = objects.get(i);
         response.setField(fieldId, o->id.type);
         response.setField(fieldId + 1, o->id.instance);
         response.setField(fieldId + 2, o->id.toString());
         const wchar_t *typeName = BACnetObjectTypeName(o->id.type);
         response.setField(fieldId + 3, CHECK_NULL_EX(typeName));
         response.setField(fieldId + 4, o->name);
         response.setField(fieldId + 5, o->description);
         response.setField(fieldId + 6, o->units);
         const wchar_t *unitsName = (o->units >= 0) ? BACnetEngineeringUnitsName(o->units) : nullptr;
         response.setField(fieldId + 7, CHECK_NULL_EX(unitsName));
         response.setField(fieldId + 8, o->presentValue);
         response.setField(fieldId + 9, static_cast<int16_t>(GetBACnetObjectDataType(o->id.type)));
      }
   }
   sendMessage(response);
}

/**
 * Set to message traffic and utilization DCIs and it's units
 */
static void GetInterfaceTrafficDcis(shared_ptr<Node> node, uint32_t interfaceId, NXCPMessage *response)
{
   bool foundElements[6] = {false, false, false, false, false, false};
   uint32_t dciId[4] = { 0, 0, 0, 0 };
   StringBuffer units[4];

   node->getDCObjectByFilter([interfaceId, &foundElements, &dciId, &units] (DCObject *obj)
      {
         const int IN_BITS = 0;
         const int OUT_BITS = 1;
         const int IN_UTIL = 2;
         const int OUT_UTIL = 3;
         const int IN_BYTES = 4;
         const int OUT_BYTES = 5;

         if ((obj->getType() != DCO_TYPE_ITEM) || (obj->getRelatedObject() != interfaceId))
            return false;

         String tag = obj->getSystemTag();
         if (foundElements[IN_BITS] && foundElements[OUT_BITS] && foundElements[IN_UTIL] && foundElements[OUT_UTIL])
            return true;

         if (!foundElements[IN_BITS] && tag.equals(L"iface.inbound.bits"))
         {
            dciId[IN_BITS] = obj->getId();
            units[IN_BITS] = static_cast<DCItem *>(obj)->getUnitName();
            foundElements[IN_BITS] = true;
            return false;
         }
         if ((!foundElements[IN_BITS] || !foundElements[IN_BYTES]) && tag.equals(L"iface.inbound.bytes"))
         {
            dciId[IN_BITS] = obj->getId();
            units[IN_BITS] = static_cast<DCItem *>(obj)->getUnitName();
            foundElements[IN_BYTES] = true;
            return false;
         }

         if (!foundElements[OUT_BITS] && tag.equals(L"iface.outbound.bits"))
         {
            dciId[OUT_BITS] = obj->getId();
            units[OUT_BITS] = static_cast<DCItem *>(obj)->getUnitName();
            foundElements[OUT_BITS] = true;
            return false;
         }
         if ((!foundElements[OUT_BITS] || !foundElements[OUT_BYTES]) && tag.equals(L"iface.outbound.bytes"))
         {
            dciId[OUT_BITS] = obj->getId();
            units[OUT_BITS] = static_cast<DCItem *>(obj)->getUnitName();
            foundElements[OUT_BYTES] = true;
            return false;
         }

         if (!foundElements[IN_UTIL] && tag.equals(L"iface.inbound.util"))
         {
            dciId[IN_UTIL] = obj->getId();
            units[IN_UTIL] = static_cast<DCItem *>(obj)->getUnitName();
            foundElements[IN_UTIL] = true;
            return false;
         }
         if (!foundElements[OUT_UTIL] && tag.equals(L"iface.outbound.util"))
         {
            dciId[OUT_UTIL] = obj->getId();
            units[OUT_UTIL] = static_cast<DCItem *>(obj)->getUnitName();
            foundElements[OUT_UTIL] = true;
            return false;
         }
         return false;
      });

   response->setFieldFromInt32Array(VID_DCI_IDS, 4, dciId);
   uint32_t base = VID_UNIT_NAMES_BASE;
   for (int i = 0; i < 4; i++)
   {
      response->setField(base++, units[i]);
   }
}

/**
 * Get interface related DCI list with traffic and utilization
 */
void ClientSession::getInterfaceTrafficDcis(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   uint32_t interfaceId = request.getFieldAsInt32(VID_INTERFACE_ID);
   shared_ptr<NetObj> iface = FindObjectById(interfaceId, OBJECT_INTERFACE);
   if (iface != nullptr)
   {
      if (iface->checkAccessRights(m_userId, OBJECT_ACCESS_READ))
      {
         shared_ptr<Node> node = static_cast<Interface&>(*iface).getParentNode();
         if (node != nullptr)
         {
            if (node->checkAccessRights(m_userId, OBJECT_ACCESS_READ) || node->checkAccessRights(m_userId, OBJECT_ACCESS_DELEGATED_READ))
            {
               GetInterfaceTrafficDcis(node, interfaceId, &response);
               response.setField(VID_RCC, RCC_SUCCESS);
            }
            else
            {
               response.setField(VID_RCC, RCC_ACCESS_DENIED);
            }
         }
         else
         {
            debugPrintf(5, L"ClientSession::getInterfaceTrafficDcis: cannot find parent node for interface \"%s\" [%u]", iface->getName(), iface->getId());
            response.setField(VID_RCC, RCC_INVALID_REQUEST);
         }
      }
      else
      {
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   sendMessage(response);
}

/**
 * Autoconnect network map nodes based on topology information
 */
void ClientSession::autoConnectNetworkMapNodes(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   shared_ptr<NetObj> map = FindObjectById(request.getFieldAsUInt32(VID_MAP_ID), OBJECT_NETWORKMAP);
   if (map != nullptr)
   {
      if (map->checkAccessRights(m_userId, OBJECT_ACCESS_MODIFY))
      {
         IntegerArray<uint32_t> nodeList;
         request.getFieldAsInt32Array(VID_NODE_LIST, &nodeList);
         static_cast<NetworkMap&>(*map).autoConnectNodes(nodeList);
         writeAuditLog(AUDIT_OBJECTS, true, map->getId(), L"Network map nodes auto-connected successfully");
         response.setField(VID_RCC, RCC_SUCCESS);
      }
      else
      {
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
         writeAuditLog(AUDIT_OBJECTS, false, map->getId(), L"Access denied on auto-connecting network map nodes");
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   sendMessage(response);
}

/**
 * Convert device backup API status to RCC
 */
static uint32_t DeviceBackupApiStatusToRCC(DeviceBackupApiStatus status)
{
   switch(status)
   {
      case DeviceBackupApiStatus::SUCCESS:
         return RCC_SUCCESS;
      case DeviceBackupApiStatus::NOT_IMPLEMENTED:
         return RCC_NOT_IMPLEMENTED;
      case DeviceBackupApiStatus::JOB_IN_PROGRESS:
         return RCC_OPERATION_IN_PROGRESS;
      default:
         return RCC_INTERNAL_ERROR;
   }
}

/**
 * Fill NXCP message with backup data (full content)
 */
static void FillBackupMessage(NXCPMessage *msg, const BackupData& backup)
{
   msg->setField(VID_BACKUP_ID, backup.id);
   msg->setFieldFromTime(VID_TIMESTAMP, backup.timestamp);
   msg->setFieldFromTime(VID_LAST_CHECK_TIME, backup.lastCheckTime);
   msg->setField(VID_IS_BINARY, backup.isBinary);
   msg->setField(VID_RUNNING_CONFIG_SIZE, static_cast<uint64_t>(backup.runningConfigSize));
   msg->setField(VID_RUNNING_CONFIG_HASH, backup.runningConfigHash, SHA256_DIGEST_SIZE);
   if (backup.runningConfig != nullptr)
      msg->setField(VID_CONFIG_FILE_DATA, backup.runningConfig, backup.runningConfigSize);
   msg->setField(VID_STARTUP_CONFIG_SIZE, static_cast<uint64_t>(backup.startupConfigSize));
   msg->setField(VID_STARTUP_CONFIG_HASH, backup.startupConfigHash, SHA256_DIGEST_SIZE);
   if (backup.startupConfig != nullptr)
      msg->setField(VID_STARTUP_CONFIG, backup.startupConfig, backup.startupConfigSize);
}

/**
 * Start device config backup job
 */
void ClientSession::startDeviceConfigBackup(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID), OBJECT_NODE);
   if (object != nullptr)
   {
      if (object->checkAccessRights(m_userId, OBJECT_ACCESS_CONTROL))
      {
         DeviceBackupApiStatus status = DevBackupStartJob(static_cast<Node&>(*object));
         response.setField(VID_RCC, DeviceBackupApiStatusToRCC(status));
      }
      else
      {
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   sendMessage(response);
}

/**
 * Get last device config backup (full content)
 */
void ClientSession::getLastDeviceConfigBackup(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID), OBJECT_NODE);
   if (object != nullptr)
   {
      if (object->checkAccessRights(m_userId, OBJECT_ACCESS_READ_DEVICE_CONFIG))
      {
         auto result = DevBackupGetLatestBackup(static_cast<Node&>(*object));
         if (result.first == DeviceBackupApiStatus::SUCCESS)
         {
            response.setField(VID_RCC, RCC_SUCCESS);
            FillBackupMessage(&response, result.second);
         }
         else
         {
            response.setField(VID_RCC, DeviceBackupApiStatusToRCC(result.first));
         }
      }
      else
      {
         writeAuditLog(AUDIT_OBJECTS, false, object->getId(), L"Access denied on reading device configuration backup");
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   sendMessage(response);
}

/**
 * Get device config backup list (metadata only)
 */
void ClientSession::getDeviceConfigBackups(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID), OBJECT_NODE);
   if (object != nullptr)
   {
      if (object->checkAccessRights(m_userId, OBJECT_ACCESS_READ))
      {
         auto result = DevBackupGetBackupList(static_cast<Node&>(*object));
         if (result.first == DeviceBackupApiStatus::SUCCESS)
         {
            response.setField(VID_RCC, RCC_SUCCESS);
            response.setField(VID_NUM_ELEMENTS, static_cast<uint32_t>(result.second.size()));
            uint32_t fieldId = VID_ELEMENT_LIST_BASE;
            for (const auto& backup : result.second)
            {
               response.setField(fieldId++, backup.id);
               response.setFieldFromTime(fieldId++, backup.timestamp);
               response.setField(fieldId++, static_cast<uint64_t>(backup.runningConfigSize));
               response.setField(fieldId++, backup.runningConfigHash, SHA256_DIGEST_SIZE);
               response.setField(fieldId++, static_cast<uint64_t>(backup.startupConfigSize));
               response.setField(fieldId++, backup.startupConfigHash, SHA256_DIGEST_SIZE);
               response.setFieldFromTime(fieldId++, backup.lastCheckTime);
               fieldId += 3; // padding to 10-field stride
            }
         }
         else
         {
            response.setField(VID_RCC, DeviceBackupApiStatusToRCC(result.first));
         }
      }
      else
      {
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   sendMessage(response);
}

/**
 * Get single device config backup by ID (full content)
 */
void ClientSession::getDeviceConfigBackup(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   shared_ptr<Node> node = static_pointer_cast<Node>(FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID), OBJECT_NODE));
   if (node != nullptr)
   {
      if (node->checkAccessRights(m_userId, OBJECT_ACCESS_READ_DEVICE_CONFIG))
      {
         int64_t backupId = request.getFieldAsInt64(VID_BACKUP_ID);
         auto result = DevBackupGetBackupById(*node, backupId);
         if (result.first == DeviceBackupApiStatus::SUCCESS)
         {
            response.setField(VID_RCC, RCC_SUCCESS);
            FillBackupMessage(&response, result.second);
         }
         else
         {
            response.setField(VID_RCC, DeviceBackupApiStatusToRCC(result.first));
         }
      }
      else
      {
         writeAuditLog(AUDIT_OBJECTS, false, node->getId(), L"Access denied on reading device configuration backup");
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   sendMessage(response);
}

/**
 * Restore device configuration
 *
 * Called by:
 * CMD_RESTORE_DEVICE_CONFIG
 */
void ClientSession::restoreDeviceConfig(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   shared_ptr<Node> node = static_pointer_cast<Node>(FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID), OBJECT_NODE));
   if (node == nullptr)
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
      sendMessage(response);
      return;
   }

   DeviceConfigRestoreStatus status;
   shared_ptr<BackgroundTask> task;
   if (request.isFieldExist(VID_SOURCE_OBJECT_ID))
   {
      // Restore from stored backup, possibly taken from a different node
      shared_ptr<Node> sourceNode = static_pointer_cast<Node>(FindObjectById(request.getFieldAsUInt32(VID_SOURCE_OBJECT_ID), OBJECT_NODE));
      if (sourceNode == nullptr)
      {
         response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
         sendMessage(response);
         return;
      }
      status = StartDeviceConfigRestoreFromBackup(*this, node, sourceNode, request.getFieldAsInt64(VID_BACKUP_ID),
            request.getFieldAsBoolean(VID_USE_STARTUP_CONFIG), request.getFieldAsBoolean(VID_FORCE_APPLY), &task);
   }
   else
   {
      // Restore from client-supplied configuration text
      size_t size = 0;
      const BYTE *config = request.getBinaryFieldPtr(VID_CONFIG_FILE_DATA, &size);
      status = StartDeviceConfigRestoreFromText(*this, node, config, size, &task);
   }

   switch(status)
   {
      case DeviceConfigRestoreStatus::SUCCESS:
         response.setField(VID_TASK_ID, task->getId());
         response.setField(VID_RCC, RCC_SUCCESS);
         break;
      case DeviceConfigRestoreStatus::ACCESS_DENIED:
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
         break;
      case DeviceConfigRestoreStatus::NOT_SUPPORTED:
      case DeviceConfigRestoreStatus::BACKUP_NOT_SUPPORTED:
         response.setField(VID_RCC, RCC_NOT_IMPLEMENTED);
         break;
      case DeviceConfigRestoreStatus::NO_TRANSPORT:
      case DeviceConfigRestoreStatus::BINARY_BACKUP:
         response.setField(VID_RCC, RCC_INCOMPATIBLE_OPERATION);
         break;
      case DeviceConfigRestoreStatus::DRIVER_MISMATCH:
         response.setField(VID_RCC, RCC_DEVICE_DRIVER_MISMATCH);
         break;
      case DeviceConfigRestoreStatus::EMPTY_CONFIG:
         response.setField(VID_RCC, RCC_INVALID_ARGUMENT);
         break;
      default:
         response.setField(VID_RCC, RCC_INTERNAL_ERROR);
         break;
   }
   sendMessage(response);
}

/**
 * Get names of available cloud connectors
 *
 * Called by:
 * CMD_GET_CLOUD_CONNECTOR_NAMES
 */
void ClientSession::getCloudConnectorNames(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   GetCloudConnectorNames().fillMessage(&response, VID_ELEMENT_LIST_BASE, VID_NUM_ELEMENTS);
   response.setField(VID_RCC, RCC_SUCCESS);
   sendMessage(response);
}

/**
 * Get available traffic connectors with their credential field descriptors
 *
 * Called by:
 * CMD_GET_TRAFFIC_CONNECTORS
 */
void ClientSession::getTrafficConnectors(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   // Each connector occupies a block of 0x1000 field IDs: name, field count, then
   // one sub-block of 0x10 IDs per credential field starting at offset 0x10
   StringList names = GetTrafficConnectorNames();
   uint32_t fieldId = VID_ELEMENT_LIST_BASE;
   for(int i = 0; i < names.size(); i++, fieldId += 0x1000)
   {
      TrafficConnectorInterface *connector = FindTrafficConnector(names.get(i));
      response.setField(fieldId, names.get(i));
      size_t count = (connector != nullptr) ? connector->credentialFieldCount : 0;
      response.setField(fieldId + 1, static_cast<uint32_t>(count));
      uint32_t id = fieldId + 0x10;
      for(size_t j = 0; j < count; j++, id += 0x10)
      {
         const TrafficCredentialField& field = connector->credentialFields[j];
         response.setFieldFromUtf8String(id, field.name);
         response.setField(id + 1, field.displayName);
         response.setField(id + 2, CHECK_NULL_EX(field.description));
         response.setField(id + 3, static_cast<int16_t>(field.type));
         response.setField(id + 4, field.required);
         response.setField(id + 5, CHECK_NULL_EX(field.defaultValue));
      }
   }
   response.setField(VID_NUM_ELEMENTS, static_cast<uint32_t>(names.size()));
   response.setField(VID_RCC, RCC_SUCCESS);
   sendMessage(response);
}

/**
 * Get traffic metric definitions for the DCI editor metric picker.
 * Resolves the connector and metric level from the target object, calls the
 * connector's metric catalog, and filters by the observer's capability set.
 *
 * Called by:
 * CMD_GET_TRAFFIC_METRIC_DEFS
 */
void ClientSession::getTrafficMetricDefinitions(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID));
   if (object == nullptr)
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
      sendMessage(response);
      return;
   }
   if (!object->checkAccessRights(m_userId, OBJECT_ACCESS_READ))
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
      sendMessage(response);
      return;
   }

   // Resolve metric level, connector, credentials and capability set from the target object
   TrafficMetricLevel level;
   shared_ptr<TrafficObserver> observer;
   switch(object->getObjectClass())
   {
      case OBJECT_TRAFFICOBSERVER:
         level = TrafficMetricLevel::OBSERVER;
         observer = static_pointer_cast<TrafficObserver>(object);
         break;
      case OBJECT_OBSERVATIONPOINT:
         level = TrafficMetricLevel::POINT;
         observer = static_cast<ObservationPoint*>(object.get())->getOwner();
         break;
      case OBJECT_NODE:
      case OBJECT_TEMPLATE:
         level = TrafficMetricLevel::HOST;
         break;
      default:
         response.setField(VID_RCC, RCC_INCOMPATIBLE_OPERATION);
         sendMessage(response);
         return;
   }

   // Observer and point level: the observer's connector, filtered by its capability set.
   // Host level on Node/Template: every registered connector (a template can be applied to
   // nodes observed by different analyzers), merged by metric name, no capability filtering.
   StringList connectorNames;
   uint64_t capabilities = 0;
   bool filterByCapabilities = false;
   if (observer != nullptr)
   {
      connectorNames.add(observer->getConnectorName());
      capabilities = observer->getCapabilities();
      filterByCapabilities = true;
   }
   else
   {
      connectorNames.addAll(GetTrafficConnectorNames());
   }

   StringSet listedMetrics;
   uint32_t count = 0, fieldId = VID_TRAFFIC_METRIC_LIST_BASE;
   for (int n = 0; n < connectorNames.size(); n++)
   {
      TrafficConnectorInterface *connector = FindTrafficConnector(connectorNames.get(n));
      if ((connector == nullptr) || (connector->GetMetricDefinitions == nullptr))
         continue;

      json_t *credentials = (observer != nullptr) ? observer->getCredentials() : nullptr;
      ObjectArray<TrafficMetricDefinition> *definitions = connector->GetMetricDefinitions(level, credentials);
      json_decref(credentials);
      if (definitions == nullptr)
         continue;

      for (int i = 0; i < definitions->size(); i++)
      {
         TrafficMetricDefinition *d = definitions->get(i);
         if (filterByCapabilities && (d->requiredCapability != 0) && ((capabilities & d->requiredCapability) == 0))
            continue;
         if (listedMetrics.contains(d->name))
            continue;
         listedMetrics.add(d->name);
         response.setField(fieldId++, d->name);
         response.setField(fieldId++, d->displayName);
         response.setField(fieldId++, d->unit);
         response.setField(fieldId++, d->description);
         response.setField(fieldId++, d->isTable);
         response.setField(fieldId++, d->requiredCapability);
         fieldId += 4;   // reserved for future fields
         count++;
      }
      delete definitions;
   }

   // Sync status metrics on the observer level are served by the core, not the connector
   if ((level == TrafficMetricLevel::OBSERVER) && (!filterByCapabilities || ((capabilities & TRAFFIC_CAPABILITY_SYNC_HOST_ALIASES) != 0)))
   {
      static const struct
      {
         const wchar_t *name;
         const wchar_t *displayName;
         const wchar_t *description;
      } syncMetrics[] =
      {
         { L"Sync.HostAliases.LastRun", L"Host alias sync: last run", L"Timestamp of the last host alias synchronization run" },
         { L"Sync.HostAliases.RecordsSynced", L"Host alias sync: records synced", L"Number of host aliases in sync with the analyzer after the last successful synchronization run" },
         { L"Sync.HostAliases.Errors", L"Host alias sync: errors", L"Number of failed host alias synchronization runs since server start" }
      };
      for (size_t i = 0; i < sizeof(syncMetrics) / sizeof(syncMetrics[0]); i++)
      {
         response.setField(fieldId++, syncMetrics[i].name);
         response.setField(fieldId++, syncMetrics[i].displayName);
         response.setField(fieldId++, L"");
         response.setField(fieldId++, syncMetrics[i].description);
         response.setField(fieldId++, false);
         response.setField(fieldId++, TRAFFIC_CAPABILITY_SYNC_HOST_ALIASES);
         fieldId += 4;   // reserved for future fields
         count++;
      }
   }

   response.setField(VID_NUM_ELEMENTS, count);
   response.setField(VID_RCC, RCC_SUCCESS);
   sendMessage(response);
}

/**
 * Live traffic data query: active host list of an observation point, peers of any host seen
 * at an observation point, and metric history of an observation point or of a node's host
 * record. Current point/host metrics and tables are queried through the generic
 * CMD_QUERY_PARAMETER/CMD_QUERY_TABLE with origin DS_TRAFFIC_OBSERVER.
 *
 * Called by:
 * CMD_QUERY_TRAFFIC_DATA
 */
void ClientSession::queryTrafficData(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID));
   if (object != nullptr)
   {
      if (object->checkAccessRights(m_userId, OBJECT_ACCESS_READ))
      {
         uint16_t queryType = request.getFieldAsUInt16(VID_TRAFFIC_QUERY_TYPE);
         if ((queryType == TRAFFIC_QUERY_ACTIVE_HOSTS) && (object->getObjectClass() == OBJECT_OBSERVATIONPOINT))
         {
            shared_ptr<Table> table;
            uint32_t rcc = GetObservationPointActiveHosts(static_cast<ObservationPoint*>(object.get()), m_userId, &table);
            response.setField(VID_RCC, rcc);
            if (rcc == RCC_SUCCESS)
               table->fillMessage(&response, 0, -1);
         }
         else if ((queryType == TRAFFIC_QUERY_HOST_PEERS) && (object->getObjectClass() == OBJECT_OBSERVATIONPOINT))
         {
            char hostKey[128] = "";
            request.getFieldAsUtf8String(VID_INSTANCE, hostKey, sizeof(hostKey));
            shared_ptr<Table> table;
            uint32_t rcc = GetObservationPointHostPeers(static_cast<ObservationPoint*>(object.get()), hostKey, m_userId, &table);
            response.setField(VID_RCC, rcc);
            if (rcc == RCC_SUCCESS)
               table->fillMessage(&response, 0, -1);
         }
         else if (queryType == TRAFFIC_QUERY_TIMESERIES)
         {
            wchar_t metric[MAX_PARAM_NAME], instance[256];
            request.getFieldAsString(VID_NAME, metric, MAX_PARAM_NAME);
            request.getFieldAsString(VID_INSTANCE, instance, 256);
            time_t to = request.getFieldAsTime(VID_TIME_TO);
            if (to == 0)
               to = time(nullptr);
            time_t from = request.getFieldAsTime(VID_TIME_FROM);
            if ((from == 0) || (from >= to))
               from = to - 3600;
            uint32_t maxPoints = request.getFieldAsUInt32(VID_MAX_RECORDS);
            if (maxPoints == 0)
               maxPoints = 500;

            shared_ptr<Table> table;
            uint32_t rcc = GetTrafficTimeseries(object.get(), instance, metric, from, to, maxPoints, &table);
            response.setField(VID_RCC, rcc);
            if (rcc == RCC_SUCCESS)
               table->fillMessage(&response, 0, -1);
         }
         else
         {
            response.setField(VID_RCC, RCC_INCOMPATIBLE_OPERATION);
         }
      }
      else
      {
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   sendMessage(response);
}

/**
 * Get connection history records
 *
 * Called by:
 * CMD_GET_CONNECTION_HISTORY
 */
void ClientSession::getConnectionHistory(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   if (m_systemAccessRights & SYSTEM_ACCESS_SEARCH_NETWORK)
   {
      GetConnectionHistory(request, &response);
   }
   else
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
      writeAuditLog(AUDIT_SECURITY, false, 0, L"Access denied for reading connection history");
   }
   sendMessage(response);
}
