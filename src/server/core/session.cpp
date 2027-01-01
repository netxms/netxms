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
#include <nxcore_logs.h>
#include <nxtask.h>
#include <netxms-version.h>
#include "session.h"

#define DEBUG_TAG _T("client.session")

void UnregisterClientSession(session_id_t id);

void RemovePendingFileTransferRequests(ClientSession *session);

void FillComponentsMessage(NXCPMessage *msg);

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
      case CMD_ISSUE_MOBILE_DEVICE_TOKEN:
         issueMobileDeviceToken(*request);
         break;
      case CMD_REVOKE_MOBILE_DEVICE_TOKEN:
         revokeMobileDeviceToken(*request);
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
      case CMD_MODIFY_KPI_MODEL_PARAMETERS:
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
