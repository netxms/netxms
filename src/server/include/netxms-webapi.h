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
** File: netxms-webapi.h
**
**/

#ifndef _netxms_webapi_h_
#define _netxms_webapi_h_

#include <nms_common.h>
#include <nms_util.h>
#include <nms_core.h>
#include <microhttpd.h>

#include <string>

#if MHD_VERSION < 0x00097002
#define MHD_Result int
#endif

#define DEBUG_TAG_WEBAPI  _T("webapi")

#define AUTH_TOKEN_VALIDITY_TIME              14400   // 4 hours - token refresh interval
#define DEFAULT_AUTH_TOKEN_MAX_LIFETIME       86400   // 24 hours - maximum absolute token lifetime (configurable via WebAPI.AuthTokenMaxLifetime)
#define DEFAULT_AUTH_TOKEN_WARNING_THRESHOLD  3600    // 1 hour - time before max expiration to send warning headers (configurable via WebAPI.AuthTokenWarningThreshold)
#define MAX_WEBAPI_REQUEST_SIZE               (10 * 1024 * 1024)  // 10 MB limit

/**
 * Get configured maximum token lifetime for ephemeral tokens
 * Returns 0 if no limit is configured
 */
static inline uint32_t GetAuthTokenMaxLifetime()
{
   return ConfigReadULong(_T("WebAPI.AuthTokenMaxLifetime"), DEFAULT_AUTH_TOKEN_MAX_LIFETIME);
}

/**
 * Get configured warning threshold for token expiration
 * Returns 0 if warnings are disabled
 */
static inline uint32_t GetAuthTokenWarningThreshold()
{
   return ConfigReadULong(_T("WebAPI.AuthTokenWarningThreshold"), DEFAULT_AUTH_TOKEN_WARNING_THRESHOLD);
}

/* do undefs for Method enum values in case any of them defined in system headers */
#undef DELETE
#undef GET
#undef PATCH
#undef POST
#undef PUT
#undef UNKNOWN

/**
 * Request method
 */
enum class Method
{
   DELETE = 0,
   GET = 1,
   PATCH = 2,
   POST = 3,
   PUT = 4,
   UNKNOWN = 5
};

/**
 * Method code from symbolic name
 */
static inline Method MethodFromSymbolicName(const char *method)
{
   if (!strcmp(method, "GET"))
      return Method::GET;
   if (!strcmp(method, "POST"))
      return Method::POST;
   if (!strcmp(method, "DELETE"))
      return Method::DELETE;
   if (!strcmp(method, "PUT"))
      return Method::PUT;
   if (!strcmp(method, "PATCH"))
      return Method::PATCH;
   return Method::UNKNOWN;
}

/**
 * Get client IP address from connection
 */
static inline InetAddress GetClientAddress(MHD_Connection *connection)
{
   const MHD_ConnectionInfo *info = MHD_get_connection_info(connection, MHD_CONNECTION_INFO_CLIENT_ADDRESS);
   return InetAddress::createFromSockaddr(info->client_addr);
}

class Context;
typedef int (*RouteHandler)(Context *context);

/**
 * Web server route builder
 */
class NXCORE_EXPORTABLE RouteBuilder
{
private:
   const char *m_path;
   bool m_auth;
   bool m_availableOnStandby;
   bool m_acceptJson;
   bool m_acceptProtobuf;
   bool m_acceptImage;
   bool m_acceptBinary;
   char m_scope[32];
   RouteHandler m_handlers[5];
   MHD_UpgradeHandler m_upgradeHandler;

public:
   RouteBuilder(const char *path)
   {
      m_path = path;
      m_auth = true;
      m_availableOnStandby = false;
      m_acceptJson = true;
      m_acceptProtobuf = false;
      m_acceptImage = false;
      m_acceptBinary = false;
      m_scope[0] = 0;
      memset(m_handlers, 0, sizeof(m_handlers));
   }

   RouteBuilder& GET(RouteHandler handler)
   {
      m_handlers[(int)Method::GET] = handler;
      return *this;
   }

   RouteBuilder& POST(RouteHandler handler)
   {
      m_handlers[(int)Method::POST] = handler;
      return *this;
   }

   RouteBuilder& PUT(RouteHandler handler)
   {
      m_handlers[(int)Method::PUT] = handler;
      return *this;
   }

   RouteBuilder& PATCH(RouteHandler handler)
   {
      m_handlers[(int)Method::PATCH] = handler;
      return *this;
   }

   RouteBuilder& DELETE(RouteHandler handler)
   {
      m_handlers[(int)Method::DELETE] = handler;
      return *this;
   }

   RouteBuilder& noauth()
   {
      m_auth = false;
      return *this;
   }

   /**
    * Make route available before server initialization is completed, including
    * a cluster node in standby role (before server activation). All other routes
    * are answered with 503 until then.
    */
   RouteBuilder& availableOnStandby()
   {
      m_availableOnStandby = true;
      return *this;
   }

   RouteBuilder& scope(const char *s)
   {
      strlcpy(m_scope, s, sizeof(m_scope));
      return *this;
   }

   /**
    * Enable or disable acceptance of application/json request bodies.
    * Enabled by default; disable for routes that accept only a binary
    * payload (protobuf, image) so a JSON request is rejected with 415.
    */
   RouteBuilder& acceptJson(bool enable)
   {
      m_acceptJson = enable;
      return *this;
   }

   RouteBuilder& acceptProtobuf()
   {
      m_acceptProtobuf = true;
      return *this;
   }

   RouteBuilder& acceptImage()
   {
      m_acceptImage = true;
      return *this;
   }

   /**
    * Accept raw binary request body with content type application/octet-stream
    */
   RouteBuilder& acceptBinary()
   {
      m_acceptBinary = true;
      return *this;
   }

   RouteBuilder& upgradeProtocol(MHD_UpgradeHandler handler)
   {
      m_upgradeHandler = handler;
      return *this;
   }

   void build();
};

/**
 * Request context
 */
class NXCORE_EXPORTABLE Context : public GenericClientSession
{
private:
   MHD_Connection *m_connection;
   Method m_method;
   std::string m_path;
   RouteHandler m_handler;
   ByteStream m_requestData;
   ByteStream m_responseData;
   char m_contentType[64];
   json_t *m_requestDocument;
   UserAuthenticationToken m_token;
   StringMap m_placeholderValues;
   StringMap *m_responseHeaders;
   MHD_UpgradeHandler m_upgradeHandler;
   bool m_requestDecodingFailed;

public:
   Context(MHD_Connection *connection, const char *path, Method method, RouteHandler handler, const UserAuthenticationToken& token, uint32_t userId,
      const TCHAR *userName, uint64_t systemAccessRights, StringMap&& placeholderValues, MHD_UpgradeHandler upgradeHandler)
      : m_path(path), m_requestData(0), m_responseData(0), m_token(token), m_placeholderValues(std::move(placeholderValues))
   {
      m_connection = connection;
      m_method = method;
      m_handler = handler;
      m_requestData.setAllocationStep(32768);
      m_responseData.setAllocationStep(32768);
      m_contentType[0] = 0;
      m_requestDocument = nullptr;
      m_userId = userId;
      _tcscpy(m_loginName, userName);
      m_systemAccessRights = systemAccessRights;
      m_responseHeaders = nullptr;
      GetClientAddress(connection).toString(m_workstation);
      m_upgradeHandler = upgradeHandler;
      m_requestDecodingFailed = false;
   }

   virtual ~Context()
   {
      json_decref(m_requestDocument);
      delete m_responseHeaders;
   }

   const UserAuthenticationToken& getAuthenticationToken() const
   {
      return m_token;
   }

   /**
    * Set user of login request context after successful authentication (so login hook sees user's session)
    */
   void setLoginUser(uint32_t userId, const wchar_t *loginName, uint64_t systemAccessRights)
   {
      m_userId = userId;
      wcslcpy(m_loginName, loginName, MAX_USER_NAME);
      m_systemAccessRights = systemAccessRights;
   }

   Method getMethod() const
   {
      return m_method;
   }

   const char *getPath() const
   {
      return m_path.c_str();
   }

   const char *getQueryParameter(const char *name) const
   {
      return MHD_lookup_connection_value(m_connection, MHD_GET_ARGUMENT_KIND, name);
   }

   int32_t getQueryParameterAsInt32(const char *name, int32_t defaultValue = 0) const;
   uint32_t getQueryParameterAsUInt32(const char *name, uint32_t defaultValue = 0) const;

   bool getQueryParameterAsBoolean(const char *name, bool defaultValue = false) const
   {
      const char *v = getQueryParameter(name);
      if (v == nullptr)
         return defaultValue;
      return !stricmp(v, "true") || !stricmp(v, "yes") || strtoul(v, nullptr, 0);
   }

   time_t getQueryParameterAsTime(const char *name, time_t defaultValue = 0) const;

   const TCHAR *getPlaceholderValue(const TCHAR *name) const
   {
      return m_placeholderValues.get(name);
   }

   const uint32_t getPlaceholderValueAsUInt32(const TCHAR *name, uint32_t defaultValue = 0) const;

   bool isProtocolUpgradeAllowed() const
   {
      return m_upgradeHandler != nullptr;
   }

   MHD_UpgradeHandler getProtocolUpgradeHandler() const
   {
      return m_upgradeHandler;
   }

   bool isDataRequired() const
   {
      return (m_method == Method::POST) || (m_method == Method::PATCH) || (m_method == Method::PUT);
   }

   bool hasRequestData() const
   {
      return m_requestData.size() > 0;
   }

   const char *getRequestData() const
   {
      return reinterpret_cast<const char*>(m_requestData.buffer());
   }

   size_t getRequestDataSize() const
   {
      return (m_requestData.size() > 0) ? m_requestData.size() - 1 : 0;
   }

   const char *getRequestHeader(const char *name) const
   {
      return MHD_lookup_connection_value(m_connection, MHD_HEADER_KIND, name);
   }

   bool isEntityTagMatched(const char *tag) const;

   json_t *getRequestDocument();

   const StringMap *getResponseHeaders() const
   {
      return m_responseHeaders;
   }

   bool hasResponseData() const
   {
      return m_responseData.size() > 0;
   }

   void *getResponseData()
   {
      return (void*)m_responseData.buffer();
   }

   size_t getResponseDataSize()
   {
      return m_responseData.size();
   }

   const char *getContentType() const
   {
      return m_contentType;
   }

   InetAddress getClientAddress() const
   {
      return GetClientAddress(m_connection);
   }

   bool onUploadData(const char *data, size_t size);
   void onUploadComplete();

   bool isRequestDecodingFailed() const
   {
      return m_requestDecodingFailed;
   }

   int invokeHandler()
   {
      return m_handler(this);
   }

   void setResponseData(const void *data, size_t size, const char *contentType)
   {
      strlcpy(m_contentType, contentType, sizeof(m_contentType));
      m_responseData.clear();
      m_responseData.write(data, size);
   }

   void setResponseData(json_t *data)
   {
      char *s = json_dumps(data, 0);
      setResponseData(s, strlen(s), "application/json");
      MemFree(s);
   }

   void setErrorResponse(const char *reason)
   {
      json_t *response = json_object();
      json_object_set_new(response, "reason", json_string(reason));
      setResponseData(response);
      json_decref(response);
   }

   void setErrorResponse(const wchar_t *reason)
   {
      json_t *response = json_object();
      json_object_set_new(response, "reason", json_string_w(reason));
      setResponseData(response);
      json_decref(response);
   }

   void setAgentErrorResponse(uint32_t agentErrorCode);

   void setResponseHeader(const TCHAR *header, const TCHAR *content)
   {
      if (m_responseHeaders == nullptr)
         m_responseHeaders = new StringMap();
      m_responseHeaders->set(header, content);
   }

   virtual void writeAuditLog(const TCHAR *subsys, bool success, uint32_t objectId, const TCHAR *format, ...) const override;
   virtual void writeAuditLogWithValues(const TCHAR *subsys, bool success, uint32_t objectId, const TCHAR *oldValue, const TCHAR *newValue, char valueType, const TCHAR *format, ...)  const override;
   virtual void writeAuditLogWithValues(const TCHAR *subsys, bool success, uint32_t objectId, json_t *oldValue, json_t *newValue, const TCHAR *format, ...)  const override;
};

/**
 * WebSocket close status codes (RFC 6455 Section 7.4.1)
 */
#define WS_CLOSE_NORMAL           1000  // Normal closure
#define WS_CLOSE_GOING_AWAY       1001  // Endpoint going away
#define WS_CLOSE_PROTOCOL_ERROR   1002  // Protocol error
#define WS_CLOSE_UNSUPPORTED_DATA 1003  // Unsupported data type
#define WS_CLOSE_INVALID_DATA     1007  // Invalid frame payload data
#define WS_CLOSE_POLICY_VIOLATION 1008  // Policy violation
#define WS_CLOSE_MESSAGE_TOO_BIG  1009  // Message too big
#define WS_CLOSE_INTERNAL_ERROR   1011  // Internal server error

/**
 * WebSocket frame opcodes (RFC 6455 Section 5.2)
 */
#define WS_OPCODE_CONTINUATION   0x00
#define WS_OPCODE_TEXT           0x01
#define WS_OPCODE_BINARY         0x02
#define WS_OPCODE_CLOSE          0x08
#define WS_OPCODE_PING           0x09
#define WS_OPCODE_PONG           0x0A

/**
 * Maximum payload size of control frame (RFC 6455 Section 5.5)
 */
#define WS_MAX_CONTROL_PAYLOAD   125

/**
 * Reader for frames sent by WebSocket client. Reassembles fragmented data messages (RFC 6455 Section 5.4) and
 * returns control frames received between fragments right away. One reader should be used for the whole
 * lifetime of connection, because state of fragmented message is kept between calls.
 */
class NXCORE_EXPORTABLE WebSocketReader
{
private:
   SOCKET m_socket;
   ByteStream m_message;      // Fragments of data message received so far
   BYTE m_messageOpcode;      // Opcode of fragmented data message in progress (WS_OPCODE_CONTINUATION if none)
   uint16_t m_closeStatus;

   bool fail(uint16_t closeStatus, const wchar_t *reason);

public:
   WebSocketReader(SOCKET s) : m_message(0)
   {
      m_socket = s;
      m_messageOpcode = WS_OPCODE_CONTINUATION;
      m_closeStatus = WS_CLOSE_NORMAL;
   }

   bool read(ByteStream *out, BYTE *opcode);

   /**
    * Status code for close frame to be sent to client after read() failure (WS_CLOSE_NORMAL unless client violated protocol)
    */
   uint16_t getCloseStatus() const { return m_closeStatus; }
};

/**
 * WebSocket utility functions
 */
bool NXCORE_EXPORTABLE SendWebsocketFrame(SOCKET socketHandle, const void *data, size_t dataLen, uint32_t timeout = 60000);
bool NXCORE_EXPORTABLE SendWebsocketBinaryFrame(SOCKET socketHandle, const void *data, size_t dataLen, uint32_t timeout = 60000);
bool NXCORE_EXPORTABLE SendWebsocketPongFrame(SOCKET socketHandle, const void *data, size_t dataLen, uint32_t timeout = 60000);
void NXCORE_EXPORTABLE SendWebsocketCloseFrame(SOCKET socketHandle, uint16_t statusCode = WS_CLOSE_NORMAL);
void NXCORE_EXPORTABLE CloseWebsocketConnection(MHD_UpgradeResponseHandle *responseHandle);
void NXCORE_EXPORTABLE RejectWebsocketConnection(MHD_socket socketHandle, MHD_UpgradeResponseHandle *responseHandle, uint16_t statusCode = WS_CLOSE_POLICY_VIOLATION);

#endif
