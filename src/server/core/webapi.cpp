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
** File: webapi.cpp
**
**/

#include "nxcore.h"
#include <netxms-webapi.h>
#include <netxms-version.h>
#include <map>

#define WS_GUID         "258EAFA5-E914-47DA-95CA-C5AB0DC85B11"
#define WS_GUID_LEN     36
#define WS_KEY_LEN      24
#define WS_KEY_GUID_LEN ((WS_KEY_LEN) + (WS_GUID_LEN))

Context *RouteRequest(MHD_Connection *connection, const char *path, const char *method, int *responseCode);
void CheckPendingLoginRequests(const shared_ptr<ScheduledTaskParameters>& parameters);

int H_Login(Context *context);
int H_Logout(Context *context);

bool ReadTLSConfiguration();
void StartReproxy(uint16_t webApiPort, const InetAddress& webApiAddress);
void StopReproxy();

/**
 * Loaded server config
 */
extern Config g_serverConfig;

/**
 * TCP address and port
 */
static InetAddress s_listenerAddr = InetAddress::LOOPBACK;
static uint16_t s_listenerPort = 8000;
static bool s_webApiEnabled = true;

/**
 * HTTPD instance
 */
static MHD_Daemon *s_daemon = nullptr;

/**
 * Send response to the client. Caching is disabled unless request handler has set its own Cache-Control header.
 */
static inline MHD_Result SendResponse(MHD_Connection *connection, int responseCode, const char *contentType, const StringMap *headers = nullptr, void *data = nullptr, size_t size  = 0)
{
   nxlog_debug_tag(DEBUG_TAG_WEBAPI, 6, _T("Response code %d to web API call"), responseCode);
   MHD_Response *response = MHD_create_response_from_buffer(size, data, MHD_RESPMEM_PERSISTENT);

#if MHD_VERSION >= 0x00097701
   // Do not let library add "Content-Length: 0", which would not match length of full response
   if (responseCode == MHD_HTTP_NOT_MODIFIED)
      MHD_set_response_options(response, MHD_RF_HEAD_ONLY_RESPONSE, MHD_RO_END);
#endif

   // Add security headers
   MHD_add_response_header(response, "X-Content-Type-Options", "nosniff");
   MHD_add_response_header(response, "X-Frame-Options", "DENY");
   if ((headers == nullptr) || !headers->contains(L"Cache-Control"))
      MHD_add_response_header(response, "Cache-Control", "no-store");
   MHD_add_response_header(response, "Content-Type", (contentType != nullptr) && (contentType[0] != 0) ? contentType : "application/json; charset=utf-8");

   if (headers != nullptr)
   {
      headers->forEach(
         [response] (const TCHAR *key, const void *value) -> EnumerationCallbackResult
         {
            char header[128], content[1024];
            tchar_to_utf8(key, -1, header, sizeof(header));
            tchar_to_utf8(static_cast<const TCHAR*>(value), -1, content, sizeof(content));
            MHD_add_response_header(response, header, content);
            return _CONTINUE;
         });
   }
   MHD_Result rc = MHD_queue_response(connection, responseCode, response);
   MHD_destroy_response(response);
   return rc;
}

/**
 * Calculate value for MHD_HTTP_HEADER_SEC_WEBSOCKET_ACCEPT
 */
static bool WSCalculateAcceptValue(MHD_Connection *connection, MHD_Response *response)
{
   const char *key = MHD_lookup_connection_value(connection, MHD_HEADER_KIND, MHD_HTTP_HEADER_SEC_WEBSOCKET_KEY);
   if ((key == nullptr) || (strlen(key) != WS_KEY_LEN))
      return false;

   BYTE keyResponse[WS_KEY_GUID_LEN];
   memcpy(keyResponse, key, WS_KEY_LEN);
   memcpy(&keyResponse[WS_KEY_LEN], WS_GUID, WS_GUID_LEN);

   BYTE hash[SHA1_DIGEST_SIZE];
   CalculateSHA1Hash(keyResponse, WS_KEY_GUID_LEN, hash);

   char encodedHash[SHA1_DIGEST_SIZE * 2];
   base64_encode(reinterpret_cast<char*>(hash), SHA1_DIGEST_SIZE, encodedHash, sizeof(encodedHash));
   MHD_add_response_header(response, MHD_HTTP_HEADER_SEC_WEBSOCKET_ACCEPT, encodedHash);
   return true;
}

/**
 * Maximum size of data message received from WebSocket client (after reassembly of fragments)
 */
#define WS_MAX_MESSAGE_SIZE   (4 * 1024 * 1024)

/**
 * Fail reading because client violated protocol. Always returns false.
 */
bool WebSocketReader::fail(uint16_t closeStatus, const wchar_t *reason)
{
   nxlog_debug_tag(DEBUG_TAG_WEBAPI, 5, L"WebSocket protocol error: %s", reason);
   m_closeStatus = closeStatus;
   return false;
}

/**
 * Read one frame sent by client. Cannot be used for reading server side frames because according to RFC 6455 only
 * client to server frames are masked. On success, opcode of received control frame or complete data message is
 * stored in "opcode" and its payload is written to "out". When frame is a fragment of data message that is not
 * complete yet, opcode is set to WS_OPCODE_CONTINUATION and nothing is written - caller should just read again.
 * Returns false on read error or if client violated protocol; in latter case getCloseStatus() returns status
 * code for close frame.
 */
bool WebSocketReader::read(ByteStream *out, BYTE *opcode)
{
   *opcode = WS_OPCODE_CONTINUATION;

   BYTE header[2];
   if (!RecvAll(m_socket, header, 2, INFINITE))
   {
      nxlog_debug_tag(DEBUG_TAG_WEBAPI, 7, L"Error reading websocket frame header");
      return false;
   }

   bool finalFrame = ((header[0] & 0x80) != 0);
   BYTE frameOpcode = header[0] & 0x0F;
   bool controlFrame = ((frameOpcode & 0x08) != 0);
   uint64_t payloadLength = header[1] & 0x7F;

   // No extensions are negotiated, so reserved bits must not be set
   if ((header[0] & 0x70) != 0)
      return fail(WS_CLOSE_PROTOCOL_ERROR, L"reserved bits set in frame header");

   // RFC 6455 requires client to mask every frame sent to the server
   if ((header[1] & 0x80) == 0)
      return fail(WS_CLOSE_PROTOCOL_ERROR, L"unmasked frame");

   if (controlFrame)
   {
      if ((frameOpcode != WS_OPCODE_CLOSE) && (frameOpcode != WS_OPCODE_PING) && (frameOpcode != WS_OPCODE_PONG))
         return fail(WS_CLOSE_PROTOCOL_ERROR, L"unknown control frame opcode");
      if (!finalFrame)
         return fail(WS_CLOSE_PROTOCOL_ERROR, L"fragmented control frame");
      if (payloadLength > WS_MAX_CONTROL_PAYLOAD)
         return fail(WS_CLOSE_PROTOCOL_ERROR, L"control frame payload too large");
   }
   else if (frameOpcode == WS_OPCODE_CONTINUATION)
   {
      if (m_messageOpcode == WS_OPCODE_CONTINUATION)
         return fail(WS_CLOSE_PROTOCOL_ERROR, L"continuation frame without fragmented message in progress");
   }
   else if ((frameOpcode == WS_OPCODE_TEXT) || (frameOpcode == WS_OPCODE_BINARY))
   {
      if (m_messageOpcode != WS_OPCODE_CONTINUATION)
         return fail(WS_CLOSE_PROTOCOL_ERROR, L"new data frame while fragmented message is in progress");
   }
   else
   {
      return fail(WS_CLOSE_PROTOCOL_ERROR, L"unknown data frame opcode");
   }

   // Read extended payload length if needed
   if (payloadLength == 126)
   {
      BYTE length[2];
      if (!RecvAll(m_socket, length, 2, 1000))
      {
         nxlog_debug_tag(DEBUG_TAG_WEBAPI, 7, L"Error reading websocket frame payload length");
         return false;
      }
      payloadLength = (static_cast<uint64_t>(length[0]) << 8) | static_cast<uint64_t>(length[1]);
   }
   else if (payloadLength == 127)
   {
      uint64_t length;
      if (!RecvAll(m_socket, &length, 8, 1000))
      {
         nxlog_debug_tag(DEBUG_TAG_WEBAPI, 7, L"Error reading websocket frame payload length");
         return false;
      }
      payloadLength = ntohq(length);
   }

   // Limit maximum message size to prevent memory exhaustion
   if (payloadLength > WS_MAX_MESSAGE_SIZE - m_message.size())
      return fail(WS_CLOSE_MESSAGE_TOO_BIG, L"message too large");

   BYTE mask[4];
   if (!RecvAll(m_socket, mask, 4, 1000))
   {
      nxlog_debug_tag(DEBUG_TAG_WEBAPI, 7, L"Error reading websocket frame payload mask");
      return false;
   }

   Buffer<BYTE, 4096> payload(static_cast<size_t>(payloadLength));
   if (!RecvAll(m_socket, payload, static_cast<size_t>(payloadLength), 1000))
   {
      nxlog_debug_tag(DEBUG_TAG_WEBAPI, 7, L"Error reading websocket frame payload");
      return false;
   }
   for (size_t i = 0; i < static_cast<size_t>(payloadLength); i++)
      payload[i] ^= mask[i % 4];

   if (controlFrame || ((frameOpcode != WS_OPCODE_CONTINUATION) && finalFrame))
   {
      // Control frame or unfragmented data message
      out->write(payload, static_cast<size_t>(payloadLength));
      *opcode = frameOpcode;
      return true;
   }

   m_message.write(payload, static_cast<size_t>(payloadLength));
   if (frameOpcode != WS_OPCODE_CONTINUATION)
   {
      m_messageOpcode = frameOpcode;   // First fragment
   }
   else if (finalFrame)
   {
      out->write(m_message.buffer(), m_message.size());
      *opcode = m_messageOpcode;
      m_messageOpcode = WS_OPCODE_CONTINUATION;
      MemFree(m_message.takeBuffer());
   }
   return true;
}

/**
 * Send websocket frame with given opcode and FIN bit set. Returns false if frame was not sent completely within
 * given timeout (in milliseconds).
 */
static bool SendFrame(SOCKET socketHandle, BYTE opcode, const void *data, size_t dataLen, uint32_t timeout)
{
   size_t headerLen;
   BYTE header[16];
   header[0] = 0x80 | opcode; // FIN + opcode
   if (dataLen <= 125)
   {
      header[1] = static_cast<BYTE>(dataLen);
      headerLen = 2;
   }
   else if (dataLen <= 65535)
   {
      header[1] = 126; // 2 bytes payload length
      header[2] = (dataLen >> 8) & 0xFF;
      header[3] = dataLen & 0xFF;
      headerLen = 4;
   }
   else
   {
      header[1] = 127; // 8 bytes payload length
      uint64_t v = htonq(dataLen);
      memcpy(&header[2], &v, 8);
      headerLen = 10;
   }

   Buffer<BYTE, 4096> frame(dataLen + headerLen);
   memcpy(frame, header, headerLen);
   if (dataLen > 0)
      memcpy(frame + headerLen, data, dataLen);
   return SendEx(socketHandle, frame, dataLen + headerLen, 0, nullptr, timeout) == static_cast<ssize_t>(dataLen + headerLen);
}

/**
 * Send websocket text frame. Returns false if frame was not sent completely within given timeout (in milliseconds);
 * part of the frame could be written in that case, so connection cannot be used for sending anymore.
 */
bool NXCORE_EXPORTABLE SendWebsocketFrame(SOCKET socketHandle, const void *data, size_t dataLen, uint32_t timeout)
{
   return SendFrame(socketHandle, WS_OPCODE_TEXT, data, dataLen, timeout);
}

/**
 * Send websocket binary frame. Returns false if frame was not sent completely within given timeout (in milliseconds);
 * part of the frame could be written in that case, so connection cannot be used for sending anymore.
 */
bool NXCORE_EXPORTABLE SendWebsocketBinaryFrame(SOCKET socketHandle, const void *data, size_t dataLen, uint32_t timeout)
{
   return SendFrame(socketHandle, WS_OPCODE_BINARY, data, dataLen, timeout);
}

/**
 * Send websocket "pong" frame in response to "ping" frame. Payload must be the payload of the ping frame
 * (RFC 6455 Section 5.5.3) and therefore cannot be longer than 125 bytes. Returns false if frame was not
 * sent completely within given timeout (in milliseconds).
 */
bool NXCORE_EXPORTABLE SendWebsocketPongFrame(SOCKET socketHandle, const void *data, size_t dataLen, uint32_t timeout)
{
   return SendFrame(socketHandle, WS_OPCODE_PONG, data, std::min(dataLen, static_cast<size_t>(WS_MAX_CONTROL_PAYLOAD)), timeout);
}

/**
 * Send websocket "close" frame with status code (RFC 6455 Section 5.5.1)
 */
void NXCORE_EXPORTABLE SendWebsocketCloseFrame(SOCKET socketHandle, uint16_t statusCode)
{
   BYTE payload[2];
   payload[0] = static_cast<BYTE>((statusCode >> 8) & 0xFF);  // Status code high byte (network byte order)
   payload[1] = static_cast<BYTE>(statusCode & 0xFF);         // Status code low byte
   SendFrame(socketHandle, WS_OPCODE_CLOSE, payload, 2, 60000);
}

/**
 * Time to wait for WebSocket connections to be closed during shutdown (in milliseconds). Closing of a session can
 * include requests to agent, each limited by agent command timeout.
 */
#define WS_SHUTDOWN_TIMEOUT   15000

/**
 * Open WebSocket connections. Socket and response handle of registered connection are valid while lock is held, because
 * connection is closed and unregistered under same lock.
 */
static std::map<MHD_UpgradeResponseHandle*, MHD_socket> s_websocketConnections;
static Mutex s_websocketConnectionsLock(MutexType::FAST);
static bool s_websocketShutdown = false;
static Condition s_websocketConnectionsClosed(true);  // Set when last connection is closed during shutdown

/**
 * Close WebSocket connection. Socket and response handle cannot be used after this call. Does nothing if connection was
 * not closed in time during shutdown, because response handle is already destroyed or about to be destroyed in that case.
 */
void NXCORE_EXPORTABLE CloseWebsocketConnection(MHD_UpgradeResponseHandle *responseHandle)
{
   LockGuard lockGuard(s_websocketConnectionsLock);
   if (s_websocketConnections.erase(responseHandle) == 0)
      return;
   MHD_upgrade_action(responseHandle, MHD_UPGRADE_ACTION_CLOSE);
   if (s_websocketShutdown && s_websocketConnections.empty())
      s_websocketConnectionsClosed.set();
}

/**
 * Protocol upgrade handler for all endpoints: registers connection and passes it to the handler of requested endpoint.
 * Connection is closed immediately if shutdown is already in progress.
 */
static void WebsocketUpgradeHandler(void *cls, MHD_Connection *connection, void *connectionContext, const char *extraData, size_t extraDataSize,
   MHD_socket socketHandle, MHD_UpgradeResponseHandle *responseHandle)
{
   s_websocketConnectionsLock.lock();
   bool shutdownInProgress = s_websocketShutdown;
   if (!shutdownInProgress)
      s_websocketConnections[responseHandle] = socketHandle;
   s_websocketConnectionsLock.unlock();

   if (shutdownInProgress)
   {
      nxlog_debug_tag(DEBUG_TAG_WEBAPI, 5, L"WebSocket connection rejected because server is shutting down");
      SendWebsocketCloseFrame(static_cast<SOCKET>(socketHandle), WS_CLOSE_GOING_AWAY);
      MHD_upgrade_action(responseHandle, MHD_UPGRADE_ACTION_CLOSE);
      return;
   }

   static_cast<Context*>(cls)->getProtocolUpgradeHandler()(cls, connection, connectionContext, extraData, extraDataSize, socketHandle, responseHandle);
}

/**
 * Close all WebSocket connections and refuse new ones. Sockets are only shut down here, which wakes up threads blocked on
 * them; each connection is then closed by its owner. Should be called before MHD_stop_daemon(), which destroys all
 * connections that are still open.
 */
static void ShutdownWebsocketConnections()
{
   s_websocketConnectionsLock.lock();
   s_websocketShutdown = true;
   size_t count = s_websocketConnections.size();
   for(const auto& c : s_websocketConnections)
      shutdown(static_cast<SOCKET>(c.second), SHUT_RDWR);
   s_websocketConnectionsLock.unlock();

   if (count == 0)
      return;

   nxlog_debug_tag(DEBUG_TAG_WEBAPI, 2, L"Waiting for %u WebSocket connections to close", static_cast<uint32_t>(count));
   if (s_websocketConnectionsClosed.wait(WS_SHUTDOWN_TIMEOUT))
      return;

   s_websocketConnectionsLock.lock();
   count = s_websocketConnections.size();
   s_websocketConnections.clear();  // Response handles will be destroyed by MHD_stop_daemon()
   s_websocketConnectionsLock.unlock();
   if (count > 0)
      nxlog_write_tag(NXLOG_WARNING, DEBUG_TAG_WEBAPI, L"%u WebSocket connections were not closed in time during shutdown", static_cast<uint32_t>(count));
}

/**
 * Reject WebSocket connection right after protocol upgrade: send close frame with given status code and close connection
 */
void NXCORE_EXPORTABLE RejectWebsocketConnection(MHD_socket socketHandle, MHD_UpgradeResponseHandle *responseHandle, uint16_t statusCode)
{
   SendWebsocketCloseFrame(static_cast<SOCKET>(socketHandle), statusCode);
   CloseWebsocketConnection(responseHandle);
}

/**
 * Upgrade connection to websocket
 */
static MHD_Result UpgradeToWebsocket(Context *context, MHD_Connection *connection, const char *url)
{
   if (!context->isProtocolUpgradeAllowed())
   {
      nxlog_debug_tag(DEBUG_TAG_WEBAPI, 5, L"Upgrade to websocket is not allowed for endpoint %hs", url);
      context->setErrorResponse("Upgrade to websocket is not allowed for this endpoint");
      return SendResponse(connection, 400, context->getContentType(), context->getResponseHeaders(), context->getResponseData(), context->getResponseDataSize());
   }

   MHD_Response *response = MHD_create_response_for_upgrade(WebsocketUpgradeHandler, context);
   if (!WSCalculateAcceptValue(connection, response))
   {
      nxlog_debug_tag(DEBUG_TAG_WEBAPI, 5, L"Upgrade to websocket failed for endpoint %hs (invalid websocket key format)", url);
      context->setErrorResponse("Invalid websocket key format");
      return SendResponse(connection, 400, context->getContentType(), context->getResponseHeaders(), context->getResponseData(), context->getResponseDataSize());
   }

   nxlog_debug_tag(DEBUG_TAG_WEBAPI, 5, L"Upgrade to websocket for endpoint %hs approved", url);
   MHD_add_response_header(response, MHD_HTTP_HEADER_UPGRADE, "websocket");
   MHD_Result rc = MHD_queue_response(connection, MHD_HTTP_SWITCHING_PROTOCOLS, response);
   MHD_destroy_response(response);
   return rc;
}

/**
 * Check if current request is for upgrading to websocket
 */
static inline bool IsWebsocketUpgradeRequest(MHD_Connection *connection)
{
   const char *ch = MHD_lookup_connection_value(connection, MHD_HEADER_KIND, MHD_HTTP_HEADER_CONNECTION);
   if ((ch == nullptr) || (stristr(ch, "Upgrade") == nullptr))
      return false;

   const char *upgrade = MHD_lookup_connection_value(connection, MHD_HEADER_KIND, MHD_HTTP_HEADER_UPGRADE);
   return (upgrade != nullptr) && !stricmp(upgrade, "websocket");
}

/**
 * Connection handler
 */
static MHD_Result ConnectionHandler(void *serverContext, MHD_Connection *connection, const char *url, const char *method, const char *version, const char *uploadData, size_t *uploadDataSize, void **connectionContext)
{
   Context *context = static_cast<Context*>(*connectionContext);
   if (context == nullptr)
   {
      nxlog_debug_tag(DEBUG_TAG_WEBAPI, 6, _T("Web API request: %hs %hs"), method, url);
      if (nxlog_get_debug_level_tag(DEBUG_TAG_WEBAPI) >= 7)
         MHD_get_connection_values(connection, MHD_HEADER_KIND,
            [] (void *context, MHD_ValueKind kind, const char *key, const char *value)
            {
               nxlog_debug_tag(DEBUG_TAG_WEBAPI, 7, _T("   %hs: %hs"), key, value);
               return MHD_YES;
            }, nullptr);

      int responseCode;
      context = RouteRequest(connection, url, method, &responseCode);
      if (context == nullptr)
      {
         nxlog_debug_tag(DEBUG_TAG_WEBAPI, 6, _T("Cannot route request for %hs \"%hs\" (response code %d)"), method, url, responseCode);
         return SendResponse(connection, responseCode, nullptr);
      }

      *connectionContext = context;
      if (context->isDataRequired())
         return MHD_YES;
   }

   nxlog_debug_tag(DEBUG_TAG_WEBAPI, 7, _T("Request data size: %d"), static_cast<int>(*uploadDataSize));
   if (*uploadDataSize != 0)
   {
      if (!context->onUploadData(uploadData, *uploadDataSize))
      {
         return SendResponse(connection, 413, context->getContentType());  // Payload Too Large
      }
      *uploadDataSize = 0;
      return MHD_YES;
   }

   context->onUploadComplete();
   if (context->isRequestDecodingFailed())
      return SendResponse(connection, 400, context->getContentType());  // Bad Request - unsupported/invalid Content-Encoding

   if (IsWebsocketUpgradeRequest(connection))
      return UpgradeToWebsocket(context, connection, url);

   int responseCode = context->invokeHandler();
   return SendResponse(connection, responseCode, context->getContentType(), context->getResponseHeaders(), context->getResponseData(), context->getResponseDataSize());
}

/**
 * Request completion handler
 */
static void RequestCompleted(void *context, MHD_Connection *connection, void **connectionContext, MHD_RequestTerminationCode tcode)
{
   nxlog_debug_tag(DEBUG_TAG_WEBAPI, 6, _T("Web API request completed (completion code %d)"), tcode);
   delete static_cast<Context*>(*connectionContext);
   *connectionContext = nullptr;
}

/**
 * Custom logger
 */
static void Logger(void *context, const char *format, va_list args)
{
   char buffer[8192];
   vsnprintf(buffer, 8192, format, args);
   size_t last = strlen(buffer) - 1;
   if (buffer[last] == '\n')
      buffer[last] = 0;
   nxlog_debug_tag(DEBUG_TAG_WEBAPI, 6, _T("MicroHTTPD: %hs"), buffer);
}

/**
 * Handler for /
 */
static int H_Root(Context *context)
{
   json_t *response = json_object();
   json_object_set_new(response, "description", json_string("NetXMS web service API"));
   json_object_set_new(response, "version", json_string(NETXMS_VERSION_STRING_A));
   json_object_set_new(response, "build", json_string(NETXMS_BUILD_TAG_A));
   json_object_set_new(response, "apiVersion", json_integer(1));
   context->setResponseData(response);
   json_decref(response);
   return 200;
}

/**
 * Handler for /v1/ha/status. Available in standby role - intended as health
 * endpoint for load balancers and operators (all other routes answer 503 on
 * a standby node).
 */
static int H_HaStatus(Context *context)
{
   json_t *response = json_object();
   bool ready = (g_flags & AF_SERVER_INITIALIZED) != 0;
   json_object_set_new(response, "clusterMode", json_boolean(HAIsClusterMode()));
   json_object_set_new(response, "ready", json_boolean(ready));
   HALeaseManager *manager = HAGetLeaseManager();
   if (manager != nullptr)
   {
      HALeaseStatus status = manager->getStatus();
      const char *role;
      switch(status.state)
      {
         case HALeaseState::ACTIVE:
            role = "active";
            break;
         case HALeaseState::FENCED:
            role = "fenced";
            break;
         case HALeaseState::STOPPED:
            role = "stopped";
            break;
         default:
            role = "standby";
            break;
      }
      json_object_set_new(response, "role", json_string(role));
      json_object_set_new(response, "term", json_integer(status.term));
      json_object_set_new(response, "activeNode", json_string_t(status.holderName));
      json_object_set_new(response, "activeNodeAddress", json_string_t(status.holderAddress));
      json_object_set_new(response, "leaseRemainingValidity", json_integer(status.remainingValidity));
      if (status.state == HALeaseState::STANDBY)
      {
         json_object_set_new(response, "appliedWatermark", json_integer(HAChannelGetAppliedWatermark()));
         json_object_set_new(response, "warmStateConsistent", json_boolean(!HASyncIsDirty()));
      }
      HADataFeedStats feedStats = HAChannelGetDataFeedStats();
      json_t *dataFeed = json_object();
      json_object_set_new(dataFeed, "enabled", json_boolean(feedStats.enabled));
      if (feedStats.enabled)
      {
         json_object_set_new(dataFeed, "valuesSent", json_integer(feedStats.valuesSent));
         json_object_set_new(dataFeed, "valuesDropped", json_integer(feedStats.valuesDropped));
         json_object_set_new(dataFeed, "valuesApplied", json_integer(feedStats.valuesApplied));
         json_object_set_new(dataFeed, "valuesDiscarded", json_integer(feedStats.valuesDiscarded));
      }
      json_object_set_new(response, "dataCollectionFeed", dataFeed);
   }
   else
   {
      json_object_set_new(response, "role", json_string(ready ? "active" : "starting"));
   }
   context->setResponseData(response);
   json_decref(response);
   return 200;
}

/**
 * OpenAPI specification installed with the server, split around top level "servers" element, which is generated for each request.
 * Loaded once at startup, so that it always matches running server version even if files were already replaced by an upgrade.
 */
static std::string s_openApiHeader;
static std::string s_openApiBody;

/**
 * Load OpenAPI specification from share directory
 */
static void LoadOpenApiSpecification()
{
   wchar_t path[MAX_PATH];
   GetNetXMSDirectory(nxDirShare, path);
   wcslcat(path, SFILE_OPENAPI_SPEC, MAX_PATH);

   char *spec = LoadFileAsUTF8String(path);
   if (spec == nullptr)
   {
      nxlog_write_tag(NXLOG_WARNING, DEBUG_TAG_WEBAPI, L"Cannot load OpenAPI specification from file \"%s\"", path);
      return;
   }

   const char *servers = strstr(spec, "\nservers:");
   if (servers != nullptr)
   {
      servers++;
      // Element ends at next line that is not empty and not indented
      const char *end = strchr(servers, '\n');
      while((end != nullptr) && (strchr(" \r\n", end[1]) != nullptr) && (end[1] != 0))
         end = strchr(end + 1, '\n');
      s_openApiHeader.assign(spec, servers - spec);
      s_openApiBody.assign((end != nullptr) ? end + 1 : "");
      nxlog_debug_tag(DEBUG_TAG_WEBAPI, 2, L"OpenAPI specification loaded from file \"%s\"", path);
   }
   else
   {
      nxlog_write_tag(NXLOG_WARNING, DEBUG_TAG_WEBAPI, L"OpenAPI specification file \"%s\" is invalid (missing \"servers\" element)", path);
   }
   MemFree(spec);
}

/**
 * Get first element of comma-separated request header value. Returns empty string if header is not set.
 */
static std::string GetFirstHeaderElement(Context *context, const char *name)
{
   const char *value = context->getRequestHeader(name);
   if (value == nullptr)
      return std::string();
   value += strspn(value, " \t");
   return std::string(value, strcspn(value, ", \t"));
}

/**
 * Get base URL of this server as seen by the client. TLS listener (reproxy) and other reverse proxies pass original scheme and host
 * in X-Forwarded-Proto and X-Forwarded-Host. X-Forwarded-Port is not used because reproxy always sets it to 443, and original port is
 * already present in X-Forwarded-Host. Returns relative URL if host name is missing or contains unexpected characters.
 */
static std::string GetExternalBaseURL(Context *context)
{
   std::string host = GetFirstHeaderElement(context, "X-Forwarded-Host");
   if (host.empty())
      host = GetFirstHeaderElement(context, MHD_HTTP_HEADER_HOST);
   if (host.empty() || (host.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789.-_:[]") != std::string::npos))
      return std::string("/");

   bool tls = !stricmp(GetFirstHeaderElement(context, "X-Forwarded-Proto").c_str(), "https");
   return std::string(tls ? "https://" : "http://").append(host);
}

/**
 * Handler for /v1/openapi.yaml
 */
static int H_OpenApiSpecification(Context *context)
{
   if (s_openApiHeader.empty())
   {
      context->setErrorResponse("OpenAPI specification is not available");
      return 404;
   }

   std::string spec;
   spec.reserve(s_openApiHeader.length() + s_openApiBody.length() + 512);
   spec.append(s_openApiHeader);
   spec.append("servers:\n  - url: \"").append(GetExternalBaseURL(context)).append("\"\n");
   spec.append(s_openApiBody);
   context->setResponseData(spec.data(), spec.length(), "application/yaml");
   return 200;
}

/**
 * Initialize web API
 */
bool InitWebAPI()
{
   s_webApiEnabled = g_serverConfig.getValueAsBoolean(_T("/WEBAPI/Enable"), true);
   if (!s_webApiEnabled)
   {
      nxlog_write_tag(NXLOG_INFO, DEBUG_TAG_WEBAPI, _T("Web API is disabled by configuration"));
      return true;
   }

   const wchar_t *addr = g_serverConfig.getValue(L"/WEBAPI/Address", L"");
   if (!wcsicmp(addr, L"loopback") || !wcsicmp(addr, L"localhost"))
   {
      s_listenerAddr = InetAddress::LOOPBACK;
   }
   else if (!wcsicmp(addr, L"any") || !wcscmp(addr, L"*"))
   {
      s_listenerAddr = InetAddress::NONE;  // Bind to all interfaces
   }
   else if (addr[0] != 0)
   {
      InetAddress a = InetAddress::parse(addr);
      if (a.isValid())
      {
         s_listenerAddr = a;
      }
      else
      {
         nxlog_write_tag(NXLOG_ERROR, DEBUG_TAG_WEBAPI, _T("Invalid web API listener address %s"), addr);
         return false;
      }
   }
   s_listenerPort = static_cast<uint16_t>(g_serverConfig.getValueAsInt(_T("/WEBAPI/Port"), 8000));

   RouteBuilder("")
      .GET(H_Root)
      .noauth()
      .availableOnStandby()
      .build();
   RouteBuilder("v1/ha/status")
      .GET(H_HaStatus)
      .noauth()
      .availableOnStandby()
      .build();
   RouteBuilder("v1/openapi.yaml")
      .GET(H_OpenApiSpecification)
      .noauth()
      .availableOnStandby()
      .build();
   RouteBuilder("v1/login")
      .POST(H_Login)
      .noauth()
      .build();
   RouteBuilder("v1/logout")
      .POST(H_Logout)
      .build();

   LoadOpenApiSpecification();

   if (!ReadTLSConfiguration())
      return false;

   return true;
}

/**
 * Start web API listener. In cluster mode called during passive bring-up so
 * the standby node can answer health requests; idempotent, so the second
 * call from the activation path is a no-op.
 */
void StartWebAPIListener()
{
   if (!s_webApiEnabled || (s_daemon != nullptr))
      return;

   nxlog_debug_tag(DEBUG_TAG_WEBAPI, 2, _T("Starting web API server"));

   if (s_listenerAddr.isLoopback())
      nxlog_debug_tag(DEBUG_TAG_WEBAPI, 2, _T("Web API will listen on loopback address only"));
   else if (s_listenerAddr.isAnyLocal())
      nxlog_debug_tag(DEBUG_TAG_WEBAPI, 2, _T("Web API will listen on all available interfaces"));
   else
      nxlog_debug_tag(DEBUG_TAG_WEBAPI, 2, _T("Web API will listen on address %s"), s_listenerAddr.toString().cstr());

   unsigned int flags = MHD_USE_INTERNAL_POLLING_THREAD | MHD_USE_POLL | MHD_USE_ERROR_LOG | MHD_ALLOW_UPGRADE;
#if MHD_VERSION < 0x00097706
   if (s_listenerAddr.getFamily() == AF_INET6)
      flags |= MHD_USE_IPv6;
#endif

   unsigned int threadPoolSize = g_serverConfig.getValueAsUInt(_T("/WEBAPI/ThreadPoolSize"), 16);

   SockAddrBuffer sa;
   s_listenerAddr.fillSockAddr(&sa, s_listenerPort);
   s_daemon = MHD_start_daemon(
         flags, s_listenerPort, nullptr, nullptr,
         ConnectionHandler, nullptr,
         MHD_OPTION_THREAD_POOL_SIZE, threadPoolSize,
         MHD_OPTION_EXTERNAL_LOGGER, Logger, nullptr,
         MHD_OPTION_NOTIFY_COMPLETED, RequestCompleted, nullptr,
#if MHD_VERSION >= 0x00097706
         MHD_OPTION_SOCK_ADDR_LEN, SA_LEN(reinterpret_cast<struct sockaddr*>(&sa)), &sa,
#else
         MHD_OPTION_SOCK_ADDR, reinterpret_cast<struct sockaddr*>(&sa),
#endif
         MHD_OPTION_END);
   if (s_daemon != nullptr)
      nxlog_write_tag(NXLOG_INFO, DEBUG_TAG_WEBAPI, _T("Web API initialized on %s:%u"), s_listenerAddr.toString().cstr(), s_listenerPort);
   else
      nxlog_write_tag(NXLOG_WARNING, DEBUG_TAG_WEBAPI, _T("Web API initialization failed (MicroHTTPD initialization error)"));

   StartReproxy(s_listenerPort, s_listenerAddr);
}

/**
 * Start web API (activation phase)
 */
void StartWebAPI()
{
   if (!s_webApiEnabled)
      return;

   StartWebAPIListener();

   RegisterSchedulerTaskHandler(_T("WebAPI.CheckPendingLoginRequests"), CheckPendingLoginRequests, 0); //No access right because it will be used only by server
   AddUniqueRecurrentScheduledTask(_T("WebAPI.CheckPendingLoginRequests"), _T("*/2 * * * *"), _T(""), nullptr, 0, 0, SYSTEM_ACCESS_FULL, _T("Check for expired login requests"), nullptr, true);
}

/**
 * Shutdown web API
 */
void ShutdownWebAPI()
{
   StopReproxy();

   if (!s_webApiEnabled || (s_daemon == nullptr))
      return;

   nxlog_debug_tag(DEBUG_TAG_WEBAPI, 2, L"Waiting for web API server to stop");
   ShutdownWebsocketConnections();
   MHD_stop_daemon(s_daemon);
   nxlog_write_tag(NXLOG_INFO, DEBUG_TAG_WEBAPI, L"Web API server stopped");
}
