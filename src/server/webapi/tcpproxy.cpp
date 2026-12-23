/*
** NetXMS - Network Management System
** Copyright (C) 2023-2026 Raden Solutions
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
** File: tcpproxy.cpp
**
**/

#include "webapi.h"

#define DEBUG_TAG _T("webapi.tcpproxy")

/**
 * Token validity period in seconds
 */
static const int TCP_PROXY_TOKEN_VALIDITY = 30;

/**
 * Interval (milliseconds) of keepalive requests to agent while proxy channel is idle; must be below agent's SessionIdleTimeout
 */
static const uint32_t AGENT_KEEPALIVE_INTERVAL = 30000;

/**
 * When more data than high mark received from agent is waiting to be sent to WebSocket client, reading from agent
 * connection is suspended until queued data is sent and less than low mark is waiting, so that target is slowed down by
 * TCP flow control. Connection through tunnel cannot be suspended, data is queued up to the limit below in that case.
 */
static const size_t TCP_PROXY_OUTPUT_QUEUE_HIGH_MARK = 4 * 1024 * 1024;
static const size_t TCP_PROXY_OUTPUT_QUEUE_LOW_MARK = 1024 * 1024;

/**
 * Maximum size of data received from agent and not yet sent to WebSocket client. Limits memory used when agent
 * connection cannot be suspended and client is not reading fast enough (or not connected yet); session is closed in
 * that case. Large enough for full uncompressed screen update of 5K display.
 */
static const size_t TCP_PROXY_OUTPUT_QUEUE_LIMIT = 128 * 1024 * 1024;

/**
 * Maximum size of binary frame sent to WebSocket client. Each frame has to be sent within send timeout, otherwise
 * client is considered stalled and session is closed.
 */
static const size_t TCP_PROXY_MAX_FRAME_SIZE = 1024 * 1024;

/**
 * WebSocket TCP proxy session. Data is relayed between WebSocket binary frames and agent TCP proxy channel.
 *
 * All writes to the WebSocket are done by a dedicated writer thread. Agent TCP proxy data handler and agent
 * disconnect handler are invoked on agent receiver thread (which may be a socket poller thread shared with other
 * agent connections) while agent connection holds its callback lock, so they only queue data and state changes for
 * the writer thread and never block on socket I/O or call closeTcpProxy(). Reader thread (run()) forwards client
 * data to the agent and completes the close when the socket is shut down by the writer thread or by the client.
 *
 * When client does not keep up, data handler suspends agent connection receiver and writer thread resumes it once
 * queued data is sent (flow control), so data is not accumulated on server side.
 */
class TcpProxyWebSocketSession : public TcpProxyCallback
{
private:
   shared_ptr<AgentConnectionEx> m_agentConn;
   uint32_t m_agentChannelId;
   uint32_t m_userId;
   uint64_t m_systemAccessRights;
   wchar_t m_workstation[64];
   bool m_allowControlMessages;
   time_t m_creationTime;
   MHD_UpgradeResponseHandle *m_responseHandle;
   SOCKET m_socket;
   THREAD m_writerThread;
   Condition m_outputCondition;  // Set when there is something for writer thread to do
   Mutex m_mutex;                // Protects state below
   bool m_started;
   bool m_closing;               // close() in progress or completed
   bool m_channelReleased;       // agent side has already released the channel (close notification received)
   bool m_receiverSuspended;     // agent connection receiver suspended because client does not keep up
   bool m_receiverNotSuspendable;   // agent connection receiver cannot be suspended (connection through tunnel)
   bool m_pongPending;           // pong frame has to be sent
   BYTE m_pongPayload[WS_MAX_CONTROL_PAYLOAD];  // payload of last received ping frame
   size_t m_pongPayloadSize;
   uint16_t m_closeStatus;       // status code for close frame
   const char *m_closeReason;    // Set when session has to be closed because of remote close, agent disconnect or output overflow
   ByteStream m_outputQueue;     // data from agent not yet sent to client

   void writerThread();

public:
   TcpProxyWebSocketSession(const shared_ptr<AgentConnectionEx>& agentConn, uint32_t userId,
      uint64_t systemAccessRights, const wchar_t *workstation, bool allowControlMessages);
   virtual ~TcpProxyWebSocketSession();

   void start(MHD_UpgradeResponseHandle *responseHandle, SOCKET s);
   void run();
   void close();

   uint32_t getAgentChannelId() const { return m_agentChannelId; }
   void setAgentChannelId(uint32_t channelId) { m_agentChannelId = channelId; }

   time_t getCreationTime() const { return m_creationTime; }

   virtual void onTcpProxyData(AgentConnectionEx *conn, uint32_t channelId, const void *data, size_t size, bool errorIndicator) override;
   virtual void onTcpProxyAgentDisconnect(AgentConnectionEx *conn) override;
};

/**
 * Constructor
 */
TcpProxyWebSocketSession::TcpProxyWebSocketSession(const shared_ptr<AgentConnectionEx>& agentConn, uint32_t userId, uint64_t systemAccessRights,
   const wchar_t *workstation, bool allowControlMessages) : m_agentConn(agentConn), m_outputCondition(false), m_mutex(MutexType::FAST)
{
   m_agentChannelId = 0;
   m_userId = userId;
   m_systemAccessRights = systemAccessRights;
   wcslcpy(m_workstation, workstation, 64);
   m_allowControlMessages = allowControlMessages;
   m_creationTime = time(nullptr);
   m_responseHandle = nullptr;
   m_socket = INVALID_SOCKET;
   m_writerThread = INVALID_THREAD_HANDLE;
   m_started = false;
   m_closing = false;
   m_channelReleased = false;
   m_receiverSuspended = false;
   m_receiverNotSuspendable = false;
   m_pongPending = false;
   m_pongPayloadSize = 0;
   m_closeStatus = WS_CLOSE_NORMAL;
   m_closeReason = nullptr;

   // Set callback to this session
   m_agentConn->setTcpProxyCallback(this);
}

/**
 * Destructor. Waits for any callback invocation in progress (which only happens if session is destroyed without close()).
 */
TcpProxyWebSocketSession::~TcpProxyWebSocketSession()
{
   m_agentConn->setTcpProxyCallback(nullptr);
}

/**
 * Process TCP proxy data from agent (size 0 indicates channel closure). Called on agent receiver thread.
 */
void TcpProxyWebSocketSession::onTcpProxyData(AgentConnectionEx *conn, uint32_t channelId, const void *data, size_t size, bool errorIndicator)
{
   LockGuard lockGuard(m_mutex);
   if (size == 0)
   {
      nxlog_debug_tag(DEBUG_TAG, 5, L"TCP proxy channel %u: remote end closed connection (%s)", m_agentChannelId, errorIndicator ? L"error" : L"normal");
      m_channelReleased = true;
      if (m_closing)
         return;
      if (m_closeReason == nullptr)
         m_closeReason = errorIndicator ? "error" : "normal";
   }
   else if (m_closing || (m_closeReason != nullptr))
   {
      return;  // session is being closed, drop data
   }
   else if (m_outputQueue.size() + size > TCP_PROXY_OUTPUT_QUEUE_LIMIT)
   {
      nxlog_debug_tag(DEBUG_TAG, 4, L"TCP proxy channel %u: output queue limit exceeded (client is not reading), closing session", m_agentChannelId);
      m_outputQueue.clear();
      m_closeReason = "overflow";
      if (m_started)
         shutdown(m_socket, SHUT_RDWR);  // wake up reader thread and writer thread blocked in send
   }
   else
   {
      m_outputQueue.write(data, size);
      if (!m_receiverSuspended && !m_receiverNotSuspendable && (m_outputQueue.size() > TCP_PROXY_OUTPUT_QUEUE_HIGH_MARK))
      {
         if (m_agentConn->suspendReceiver())
         {
            m_receiverSuspended = true;
            nxlog_debug_tag(DEBUG_TAG, 7, L"TCP proxy channel %u: client does not keep up, agent connection receiver suspended", m_agentChannelId);
         }
         else
         {
            m_receiverNotSuspendable = true;
            nxlog_debug_tag(DEBUG_TAG, 6, L"TCP proxy channel %u: client does not keep up, agent connection receiver cannot be suspended", m_agentChannelId);
         }
      }
   }
   if (m_started)
      m_outputCondition.set();
}

/**
 * Handle agent disconnect. Called on agent receiver thread.
 */
void TcpProxyWebSocketSession::onTcpProxyAgentDisconnect(AgentConnectionEx *conn)
{
   LockGuard lockGuard(m_mutex);
   nxlog_debug_tag(DEBUG_TAG, 5, L"TCP proxy channel %u: agent disconnected", m_agentChannelId);
   if (m_closing || (m_closeReason != nullptr))
      return;
   m_closeReason = "agent_disconnect";
   if (m_started)
      m_outputCondition.set();
}

/**
 * Start session: attach WebSocket and start writer thread, which delivers data received while session was pending
 * (and close notification, if channel was already closed by then).
 */
void TcpProxyWebSocketSession::start(MHD_UpgradeResponseHandle *responseHandle, SOCKET s)
{
   m_mutex.lock();
   m_responseHandle = responseHandle;
   m_socket = s;
   m_started = true;
   m_mutex.unlock();

   m_writerThread = ThreadCreateEx(this, &TcpProxyWebSocketSession::writerThread);
   m_outputCondition.set();   // deliver anything queued while session was pending

   nxlog_debug_tag(DEBUG_TAG, 3, L"TCP proxy WebSocket session started (channel %u, user %u)", m_agentChannelId, m_userId);
}

/**
 * Writer thread - the only place where frames are written to the WebSocket. Sends queued data and pongs; when session
 * has to be closed because of remote close, agent disconnect or output overflow, notifies the client (with control
 * message if enabled and with close frame) and shuts down the socket to wake up the reader thread, which then completes
 * the close. When close() is in progress, sends close frame and exits.
 */
void TcpProxyWebSocketSession::writerThread()
{
   if (m_allowControlMessages)
   {
      char json[64];
      snprintf(json, sizeof(json), "{\"type\":\"connected\",\"channelId\":%u}", m_agentChannelId);
      SendWebsocketFrame(m_socket, json, strlen(json));
   }

   while(true)
   {
      m_outputCondition.wait(INFINITE);

      m_mutex.lock();
      size_t size = m_outputQueue.size();
      BYTE *data = (size > 0) ? m_outputQueue.takeBuffer() : nullptr;
      bool pong = m_pongPending;
      m_pongPending = false;
      BYTE pongPayload[WS_MAX_CONTROL_PAYLOAD];
      size_t pongPayloadSize = m_pongPayloadSize;
      if (pong)
         memcpy(pongPayload, m_pongPayload, pongPayloadSize);
      const char *closeReason = m_closeReason;
      bool closing = m_closing;
      uint16_t closeStatus = m_closeStatus;
      m_mutex.unlock();

      if (size > 0)
      {
         bool sent = true;
         for(size_t offset = 0; sent && (offset < size); offset += TCP_PROXY_MAX_FRAME_SIZE)
            sent = SendWebsocketBinaryFrame(m_socket, data + offset, std::min(size - offset, TCP_PROXY_MAX_FRAME_SIZE));
         MemFree(data);
         if (!sent)
         {
            nxlog_debug_tag(DEBUG_TAG, 5, L"TCP proxy channel %u: cannot send data to client, closing session", m_agentChannelId);
            shutdown(m_socket, SHUT_RDWR);  // wake up reader thread, which completes the close
            break;
         }

         m_mutex.lock();
         bool resume = m_receiverSuspended && (m_outputQueue.size() < TCP_PROXY_OUTPUT_QUEUE_LOW_MARK);
         if (resume)
            m_receiverSuspended = false;
         m_mutex.unlock();
         if (resume)
         {
            nxlog_debug_tag(DEBUG_TAG, 7, L"TCP proxy channel %u: agent connection receiver resumed", m_agentChannelId);
            m_agentConn->resumeReceiver();
         }
      }
      if (pong)
         SendWebsocketPongFrame(m_socket, pongPayload, pongPayloadSize);
      if (closeReason != nullptr)
      {
         if (m_allowControlMessages)
         {
            char json[128];
            snprintf(json, sizeof(json), "{\"type\":\"close\",\"reason\":\"%s\"}", closeReason);
            SendWebsocketFrame(m_socket, json, strlen(json));
         }
         SendWebsocketCloseFrame(m_socket, WS_CLOSE_NORMAL);
         shutdown(m_socket, SHUT_RDWR);
         break;
      }
      if (closing)
      {
         SendWebsocketCloseFrame(m_socket, closeStatus);
         break;
      }
   }
}

/**
 * Main loop - read WebSocket frames and forward to agent
 */
void TcpProxyWebSocketSession::run()
{
   WebSocketReader reader(m_socket);
   int64_t nextKeepaliveTime = GetMonotonicClockTime() + AGENT_KEEPALIVE_INTERVAL;
   while(!IsShutdownInProgress())
   {
      int64_t now = GetMonotonicClockTime();
      if (now >= nextKeepaliveTime)
      {
         m_agentConn->nop();
         now = GetMonotonicClockTime();
         nextKeepaliveTime = now + AGENT_KEEPALIVE_INTERVAL;
      }

      SocketPoller sp;
      sp.add(m_socket);
      int rc = sp.poll(static_cast<uint32_t>(nextKeepaliveTime - now));
      if (rc == 0)
         continue;

      ByteStream buffer;
      BYTE opcode;
      if ((rc < 0) || !reader.read(&buffer, &opcode))
      {
         nxlog_debug_tag(DEBUG_TAG, 5, L"TCP proxy channel %u: WebSocket read error or socket shutdown", m_agentChannelId);
         break;
      }

      if (opcode == WS_OPCODE_CLOSE)
      {
         nxlog_debug_tag(DEBUG_TAG, 5, L"TCP proxy channel %u: received close frame", m_agentChannelId);
         break;
      }

      if (opcode == WS_OPCODE_BINARY)  // Forward to agent
      {
         if (!m_agentConn->isConnected())
         {
            nxlog_debug_tag(DEBUG_TAG, 5, L"TCP proxy channel %u: agent disconnected, closing", m_agentChannelId);
            break;
         }

         size_t dataSize = buffer.size();
         if (dataSize > 0)
         {
            // Build and send NXCP binary message
            size_t msgSize = dataSize + NXCP_HEADER_SIZE;
            if (msgSize % 8 != 0)
               msgSize += 8 - msgSize % 8;

            NXCP_MESSAGE *msg = static_cast<NXCP_MESSAGE*>(MemAlloc(msgSize));
            msg->code = htons(CMD_TCP_PROXY_DATA);
            msg->flags = htons(MF_BINARY);
            msg->id = htonl(m_agentChannelId);
            msg->numFields = htonl(static_cast<uint32_t>(dataSize));
            msg->size = htonl(static_cast<uint32_t>(msgSize));
            memcpy(msg->fields, buffer.buffer(), dataSize);
            m_agentConn->postRawMessage(msg);
         }
      }
      else if (opcode == WS_OPCODE_PING)
      {
         LockGuard lockGuard(m_mutex);
         m_pongPending = true;
         m_pongPayloadSize = buffer.size();   // reader guarantees that it is not larger than WS_MAX_CONTROL_PAYLOAD
         memcpy(m_pongPayload, buffer.buffer(), m_pongPayloadSize);
         m_outputCondition.set();
      }
      // Ignore other frame types
   }

   m_mutex.lock();
   m_closeStatus = reader.getCloseStatus();
   m_mutex.unlock();
   close();
}

/**
 * Close session. Must not be called from agent TCP proxy data handler or agent disconnect handler.
 */
void TcpProxyWebSocketSession::close()
{
   m_mutex.lock();
   if (m_closing)
   {
      m_mutex.unlock();
      return;
   }
   m_closing = true;
   bool channelReleased = m_channelReleased;
   bool started = m_started;
   bool receiverSuspended = m_receiverSuspended;
   m_receiverSuspended = false;
   m_mutex.unlock();

   // Suspended receiver would not read response to close request (data received after this point is dropped)
   if (receiverSuspended)
      m_agentConn->resumeReceiver();

   // setTcpProxyCallback() waits for any callback invocation in progress, so no callbacks for this session can happen after this point
   if (!channelReleased && (m_agentChannelId != 0))
      m_agentConn->closeTcpProxy(m_agentChannelId);
   m_agentConn->setTcpProxyCallback(nullptr);

   if (started)
   {
      // Writer thread sends close frame (unless it has already sent close notification) and exits
      m_outputCondition.set();
      ThreadJoin(m_writerThread);
   }

   if (m_responseHandle != nullptr)
   {
      MHD_upgrade_action(m_responseHandle, MHD_UPGRADE_ACTION_CLOSE);
      m_responseHandle = nullptr;
   }

   nxlog_debug_tag(DEBUG_TAG, 5, L"TCP proxy channel %u closed", m_agentChannelId);
}

/**
 * Pending sessions storage
 */
static HashMap<uuid, TcpProxyWebSocketSession> s_pendingSessions(Ownership::True);
static Mutex s_pendingSessionsLock;

/**
 * Cleanup expired pending sessions
 */
void CleanupExpiredTcpProxySessions()
{
   time_t now = time(nullptr);

   ObjectArray<TcpProxyWebSocketSession> expiredSessions(0, 16, Ownership::True);
   s_pendingSessionsLock.lock();
   StructArray<uuid> expiredTokens;
   s_pendingSessions.forEach(
      [now, &expiredTokens, &expiredSessions] (const uuid& token, TcpProxyWebSocketSession *session) -> EnumerationCallbackResult
      {
         if (now - session->getCreationTime() > TCP_PROXY_TOKEN_VALIDITY * 2)
         {
            expiredTokens.add(token);
            expiredSessions.add(session);
         }
         return _CONTINUE;
      });
   for (int i = 0; i < expiredTokens.size(); i++)
      s_pendingSessions.unlink(*expiredTokens.get(i));
   s_pendingSessionsLock.unlock();

   // Close outside of pending sessions lock - closing agent channel waits for agent response
   for (int i = 0; i < expiredSessions.size(); i++)
   {
      TcpProxyWebSocketSession *session = expiredSessions.get(i);
      nxlog_debug_tag(DEBUG_TAG, 5, L"Closing TCP proxy session with expired token (channel %u)", session->getAgentChannelId());
      session->close();
   }

   ThreadPoolScheduleRelative(g_mainThreadPool, 300000, CleanupExpiredTcpProxySessions);  // Reschedule itself to run in 5 minutes
}

/**
 * Setup TCP proxy
 */
static int SetupTCPProxy(Context *context, uint32_t nodeId, uint32_t proxyId, InetAddress ipAddr, uint16_t port, bool allowControlMessages)
{
   if (!(context->getSystemAccessRights() & SYSTEM_ACCESS_SETUP_TCP_PROXY))
   {
      nxlog_debug_tag(DEBUG_TAG, 4, _T("TCP proxy setup denied for user %u: no SYSTEM_ACCESS_SETUP_TCP_PROXY right"), context->getUserId());
      context->setErrorResponse("Access denied - no TCP proxy permission");
      return 403;
   }

   // Validate port
   if (port == 0)
   {
      nxlog_debug_tag(DEBUG_TAG, 4, _T("TCP proxy setup failed: port not specified"));
      context->setErrorResponse("Port not specified");
      return 400;
   }

   // Resolve target address and proxy node
   shared_ptr<NetObj> aclObject, proxyObject;

   if (proxyId != 0)
   {
      proxyObject = FindObjectById(proxyId);
      aclObject = proxyObject;
   }
   else
   {
      shared_ptr<NetObj> targetNode = FindObjectById(nodeId, OBJECT_NODE);
      if (targetNode != nullptr)
      {
         ipAddr = targetNode->getPrimaryIpAddress();
         proxyId = static_cast<Node&>(*targetNode).getEffectiveTcpProxy();
         proxyObject = FindObjectById(proxyId);
         aclObject = targetNode;
      }
   }

   if ((aclObject == nullptr) || (proxyObject == nullptr))
   {
      nxlog_debug_tag(DEBUG_TAG, 4, _T("TCP proxy setup failed: invalid object ID (proxyId=%u, nodeId=%u)"), proxyId, nodeId);
      context->setErrorResponse("Invalid object ID");
      return 404;
   }

   // Check object access rights
   if (!aclObject->checkAccessRights(context->getUserId(), OBJECT_ACCESS_CONTROL))
   {
      nxlog_debug_tag(DEBUG_TAG, 4, _T("TCP proxy setup denied for user %u: no control access to object %u"),
            context->getUserId(), aclObject->getId());
      context->setErrorResponse("Access denied - no control access to object");
      return 403;
   }

   // Resolve proxy node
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
         nxlog_debug_tag(DEBUG_TAG, 4, _T("TCP proxy setup failed: zone %s has no available proxy nodes"), proxyObject->getName());
         context->setErrorResponse("No proxy node available");
         return 503;
      }
   }
   else
   {
      nxlog_debug_tag(DEBUG_TAG, 4, _T("TCP proxy setup failed: object %u is not a node or zone"), proxyObject->getId());
      context->setErrorResponse("Invalid proxy object type");
      return 400;
   }

   // Create agent connection
   nxlog_debug_tag(DEBUG_TAG, 4, _T("Setting up TCP proxy to %s:%u via node %s [%u]"),
         ipAddr.toString().cstr(), port, proxyNode->getName(), proxyNode->getId());

   shared_ptr<AgentConnectionEx> agentConn = proxyNode->createAgentConnection();
   if (agentConn == nullptr)
   {
      nxlog_debug_tag(DEBUG_TAG, 4, _T("TCP proxy setup failed: cannot connect to agent on node %s [%u]"),
            proxyNode->getName(), proxyNode->getId());
      context->setErrorResponse("Cannot connect to agent");
      return 502;
   }

   auto session = new TcpProxyWebSocketSession(agentConn, context->getUserId(),
         context->getSystemAccessRights(), context->getWorkstation(), allowControlMessages);

   uint32_t agentChannelId;
   uint32_t rcc = agentConn->setupTcpProxy(ipAddr, port, &agentChannelId);
   if (rcc != ERR_SUCCESS)
   {
      nxlog_debug_tag(DEBUG_TAG, 4, _T("TCP proxy setup failed: agent error %u"), rcc);
      delete session;
      context->setErrorResponse("Agent connection failed");
      return 502;
   }
   session->setAgentChannelId(agentChannelId);

   // Generate token (UUID) and store pending session
   uuid token = uuid::generate();
   s_pendingSessionsLock.lock();
   s_pendingSessions.set(token, session);
   s_pendingSessionsLock.unlock();

   // Write audit log
   WriteAuditLog(AUDIT_SYSCFG, true, context->getUserId(), context->getWorkstation(), 0, proxyNode->getId(),
         _T("Created TCP proxy session to %s port %u via %s [%u] (WebSocket pending)"),
         ipAddr.toString().cstr(), port, proxyNode->getName(), proxyNode->getId());

   nxlog_debug_tag(DEBUG_TAG, 3, _T("TCP proxy session token created for %s:%u via node %s [%u] (channel %u)"),
         ipAddr.toString().cstr(), port, proxyNode->getName(), proxyNode->getId(), agentChannelId);

   // Return token
   json_t *response = json_object();
   char tokenStr[64];
   token.toStringA(tokenStr);
   json_object_set_new(response, "token", json_string(tokenStr));
   json_object_set_new(response, "expiresIn", json_integer(TCP_PROXY_TOKEN_VALIDITY));

   char wsUrl[128];
   snprintf(wsUrl, sizeof(wsUrl), "/v1/tcp-proxy/%s", tokenStr);
   json_object_set_new(response, "wsUrl", json_string(wsUrl));

   context->setResponseData(response);
   json_decref(response);
   return 201;
}

/**
 * Handler for POST /v1/tcp-proxy - create TCP proxy session and return token
 */
int H_TcpProxyCreate(Context *context)
{
   json_t *request = context->getRequestDocument();
   if (request == nullptr)
   {
      context->setErrorResponse("Missing or invalid JSON body");
      return 400;
   }

   uint32_t proxyId = json_object_get_uint32(request, "proxyId", 0);
   uint32_t nodeId = json_object_get_uint32(request, "nodeId", 0);
   uint16_t port = static_cast<uint16_t>(json_object_get_uint32(request, "port", 0));
   bool allowControlMessages = json_object_get_boolean(request, "allowControlMessages", false);

   InetAddress ipAddr;
   json_t *addressJson = json_object_get(request, "address");
   if (json_is_string(addressJson))
   {
      ipAddr = InetAddress::parse(json_string_value(addressJson));
   }

   return SetupTCPProxy(context, nodeId, proxyId, ipAddr, port, allowControlMessages);
}

/**
 * Handler for POST /v1/objects/{objectId}/remote-control - create remote control session
 */
int H_ObjectRemoteControl(Context *context)
{
   uint32_t objectId = context->getPlaceholderValueAsUInt32(_T("object-id"));
   if (objectId == 0)
      return 400;

   shared_ptr<NetObj> object = FindObjectById(objectId);
   if (object == nullptr)
      return 404;

   if (object->getObjectClass() != OBJECT_NODE)
      return 400;

   if (!object->checkAccessRights(context->getUserId(), OBJECT_ACCESS_READ | OBJECT_ACCESS_CONTROL))
   {
      nxlog_debug_tag(DEBUG_TAG, 4, _T("Remote control request denied for user %u: no read/control access to object %u"), context->getUserId(), objectId);
      context->setErrorResponse("Access denied - no read/control access to object");
      return 403;
   }

   json_t *request = context->getRequestDocument();
   if (request == nullptr)
   {
      context->setErrorResponse("Missing or invalid JSON body");
      return 400;
   }
   bool allowControlMessages = json_object_get_boolean(request, "allowControlMessages", false);

   Node *node = static_cast<Node*>(object.get());
   if (node->getCapabilities() & NC_IS_LOCAL_VNC)
      return SetupTCPProxy(context, 0, objectId, InetAddress::LOOPBACK, node->getVncPort(), allowControlMessages);

   uint32_t proxyId = node->getEffectiveVncProxy();
   return SetupTCPProxy(context, objectId, proxyId, node->getPrimaryIpAddress(), node->getVncPort(), allowControlMessages);
}

/**
 * WebSocket upgrade handler for TCP proxy with token
 */
void WS_TcpProxyConnect(void *cls, MHD_Connection *connection, void *con_cls,
                        const char *extra_in, size_t extra_in_size, MHD_socket sock,
                        MHD_UpgradeResponseHandle *responseHandle)
{
   Context *context = static_cast<Context*>(cls);

   // Get token from path placeholder
   const TCHAR *tokenStr = context->getPlaceholderValue(_T("token"));
   if (tokenStr == nullptr)
   {
      nxlog_debug_tag(DEBUG_TAG, 4, _T("TCP proxy WebSocket connection rejected: no token provided"));
      RejectWebsocketConnection(sock, responseHandle);
      return;
   }

   uuid token = uuid::parse(tokenStr);
   if (token.isNull())
   {
      nxlog_debug_tag(DEBUG_TAG, 4, _T("TCP proxy WebSocket connection rejected: invalid token format"));
      RejectWebsocketConnection(sock, responseHandle);
      return;
   }

   // Look up and remove pending session (token is single-use)
   s_pendingSessionsLock.lock();
   TcpProxyWebSocketSession *session = s_pendingSessions.get(token);
   if (session != nullptr)
   {
      s_pendingSessions.unlink(token);  // Remove from map without deleting
   }
   s_pendingSessionsLock.unlock();

   // Validate token
   if (session == nullptr)
   {
      nxlog_debug_tag(DEBUG_TAG, 4, _T("TCP proxy WebSocket connection rejected: token not found"));
      RejectWebsocketConnection(sock, responseHandle);
      return;
   }

   // Check expiration
   if (time(nullptr) - session->getCreationTime() > TCP_PROXY_TOKEN_VALIDITY)
   {
      nxlog_debug_tag(DEBUG_TAG, 4, L"TCP proxy WebSocket connection rejected: token expired");
      RejectWebsocketConnection(sock, responseHandle);
      // Closing agent channel waits for agent response, so it is not done on web server thread
      ThreadPoolExecute(g_mainThreadPool,
         [session] () -> void
         {
            session->close();
            delete session;
         });
      return;
   }

   session->start(responseHandle, static_cast<SOCKET>(sock));
   nxlog_debug_tag(DEBUG_TAG, 4, _T("TCP proxy WebSocket connection established for channel %u"), session->getAgentChannelId());

   ThreadCreate(
      [session] () -> void
      {
         session->run();
         delete session;
      });
}
