/*
** NetXMS Prometheus remote write receiver subagent
** Copyright (C) 2025-2026 Raden Solutions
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
**/

#include "prometheus.h"

#if MHD_VERSION < 0x00097002
#define MHD_Result int
#endif

static struct MHD_Daemon *s_daemon = nullptr;
static char s_endpoint[256];
static size_t s_maxRequestSize;

/**
 * Idle connection timeout in seconds
 */
#define CONNECTION_TIMEOUT 30

/**
 * Connection data structure
 */
struct ConnectionData
{
   char *buffer;
   size_t size;
   size_t allocated;
   int pendingStatus;   // 0 while accepting data, otherwise status to send after discarding rest of request body
};

/**
 * Send response with given status and text
 */
static MHD_Result SendResponse(struct MHD_Connection *connection, unsigned int status, const char *text)
{
   struct MHD_Response *response = MHD_create_response_from_buffer(strlen(text), const_cast<char*>(text), MHD_RESPMEM_PERSISTENT);
   MHD_Result ret = MHD_queue_response(connection, status, response);
   MHD_destroy_response(response);
   return ret;
}

/**
 * Check if request header has given value (case-insensitive)
 */
static bool HeaderEquals(struct MHD_Connection *connection, const char *name, const char *value)
{
   const char *headerValue = MHD_lookup_connection_value(connection, MHD_HEADER_KIND, name);
   return (headerValue != nullptr) && (stricmp(headerValue, value) == 0);
}

/**
 * Process request headers (first call of connection handler)
 */
static MHD_Result StartRequest(struct MHD_Connection *connection, const char *url, const char *method, const char *version, void **conCls)
{
   if (strcmp(method, "POST") != 0)
      return SendResponse(connection, MHD_HTTP_METHOD_NOT_ALLOWED, "Method not allowed");

   if (strcmp(url, s_endpoint) != 0)
      return SendResponse(connection, MHD_HTTP_NOT_FOUND, "Not found");

   int pendingStatus = 0;
   const char *contentLength = MHD_lookup_connection_value(connection, MHD_HEADER_KIND, MHD_HTTP_HEADER_CONTENT_LENGTH);
   if ((contentLength != nullptr) && (strtoull(contentLength, nullptr, 10) > s_maxRequestSize))
   {
      nxlog_debug_tag(DEBUG_TAG, 5, _T("Request rejected: content length %hs exceeds limit of %zu bytes"), contentLength, s_maxRequestSize);

      // Client waiting for "100 Continue" has not sent the body yet and can be answered right away.
      // Answering a client that is already sending the body would make the connection close with
      // unread data, and the resulting TCP reset can destroy the response before the client reads it.
      // HTTP/1.0 clients do not wait for "100 Continue" even when they send Expect header.
      if ((strcmp(version, MHD_HTTP_VERSION_1_1) == 0) && HeaderEquals(connection, MHD_HTTP_HEADER_EXPECT, "100-continue"))
         return SendResponse(connection, MHD_HTTP_CONTENT_TOO_LARGE, "Request too large");
      pendingStatus = MHD_HTTP_CONTENT_TOO_LARGE;
   }

   ConnectionData *connData = MemAllocStruct<ConnectionData>();
   connData->pendingStatus = pendingStatus;
   *conCls = connData;
   return MHD_YES;
}

/**
 * Store received part of request body
 */
static void ReceiveData(ConnectionData *connData, const char *data, size_t size)
{
   if (connData->pendingStatus != 0)
      return;

   if (size > s_maxRequestSize - connData->size)
   {
      nxlog_debug_tag(DEBUG_TAG, 5, _T("Request rejected: body exceeds limit of %zu bytes"), s_maxRequestSize);
      MemFreeAndNull(connData->buffer);
      connData->pendingStatus = MHD_HTTP_CONTENT_TOO_LARGE;
      return;
   }

   size_t newSize = connData->size + size;
   if (newSize > connData->allocated)
   {
      size_t newAllocated = std::min(std::max(newSize, connData->allocated * 2), s_maxRequestSize);
      char *newBuffer = MemRealloc(connData->buffer, newAllocated);
      if (newBuffer == nullptr)
      {
         nxlog_debug_tag(DEBUG_TAG, 5, _T("Memory allocation failed for request body (%zu bytes)"), newAllocated);
         connData->buffer = nullptr;   // freed by MemRealloc
         connData->pendingStatus = MHD_HTTP_INTERNAL_SERVER_ERROR;
         return;
      }
      connData->buffer = newBuffer;
      connData->allocated = newAllocated;
   }
   memcpy(connData->buffer + connData->size, data, size);
   connData->size = newSize;
}

/**
 * HTTP connection handler
 */
static MHD_Result HandleConnection(void *cls, struct MHD_Connection *connection,
                                   const char *url, const char *method,
                                   const char *version, const char *uploadData,
                                   size_t *uploadDataSize, void **conCls)
{
   if (*conCls == nullptr)
      return StartRequest(connection, url, method, version, conCls);

   ConnectionData *connData = static_cast<ConnectionData*>(*conCls);

   if (*uploadDataSize != 0)
   {
      ReceiveData(connData, uploadData, *uploadDataSize);
      *uploadDataSize = 0;
      return MHD_YES;
   }

   if (connData->pendingStatus == MHD_HTTP_CONTENT_TOO_LARGE)
      return SendResponse(connection, MHD_HTTP_CONTENT_TOO_LARGE, "Request too large");
   if (connData->pendingStatus != 0)
      return SendResponse(connection, connData->pendingStatus, "Failed to process request");
   if (connData->size == 0)
      return SendResponse(connection, MHD_HTTP_BAD_REQUEST, "No data received");

   int status = HandleWriteRequest(connData->buffer, connData->size, s_maxRequestSize);
   if (status == MHD_HTTP_OK)
      return SendResponse(connection, status, "OK");
   if (status == MHD_HTTP_CONTENT_TOO_LARGE)
      return SendResponse(connection, status, "Request too large");
   return SendResponse(connection, status, "Failed to process request");
}

/**
 * Request completion handler (called for every request that reached connection handler, including aborted ones)
 */
static void RequestCompleted(void *cls, struct MHD_Connection *connection, void **conCls, enum MHD_RequestTerminationCode toe)
{
   ConnectionData *connData = static_cast<ConnectionData*>(*conCls);
   if (connData == nullptr)
      return;   // request answered from headers
   MemFree(connData->buffer);
   MemFree(connData);
   *conCls = nullptr;
}

/**
 * Custom logger
 */
static void Logger(void *context, const char *format, va_list args)
{
   char buffer[8192];
   vsnprintf(buffer, 8192, format, args);
   size_t len = strlen(buffer);
   if ((len > 0) && (buffer[len - 1] == '\n'))
      buffer[len - 1] = 0;
   nxlog_debug_tag(DEBUG_TAG, 6, _T("MicroHTTPD: %hs"), buffer);
}

/**
 * Start HTTP receiver
 */
bool StartReceiver(const TCHAR *listenAddress, uint16_t port, const TCHAR *endpoint, size_t maxRequestSize, unsigned int maxConnections)
{
   tchar_to_utf8(endpoint, -1, s_endpoint, 256);
   s_maxRequestSize = maxRequestSize;

   InetAddress addr = InetAddress::parse(listenAddress);
   if (!addr.isValid())
   {
      nxlog_write_tag(NXLOG_ERROR, DEBUG_TAG, _T("Invalid listen address: %s"), listenAddress);
      return false;
   }

   unsigned int flags = MHD_USE_INTERNAL_POLLING_THREAD | MHD_USE_POLL | MHD_USE_ERROR_LOG;
#if MHD_VERSION < 0x00097706
   if (addr.getFamily() == AF_INET6)
      flags |= MHD_USE_IPv6;
#endif

   SockAddrBuffer sa;
   addr.fillSockAddr(&sa, port);
   s_daemon = MHD_start_daemon(
         flags, port, nullptr, nullptr,
         &HandleConnection, nullptr,
         MHD_OPTION_EXTERNAL_LOGGER, Logger, nullptr,
         MHD_OPTION_NOTIFY_COMPLETED, RequestCompleted, nullptr,
         MHD_OPTION_CONNECTION_LIMIT, maxConnections,
         MHD_OPTION_CONNECTION_TIMEOUT, static_cast<unsigned int>(CONNECTION_TIMEOUT),
#if MHD_VERSION >= 0x00097706
         MHD_OPTION_SOCK_ADDR_LEN, SA_LEN(reinterpret_cast<struct sockaddr*>(&sa)), &sa,
#else
         MHD_OPTION_SOCK_ADDR, reinterpret_cast<struct sockaddr*>(&sa),
#endif
         MHD_OPTION_END);
   if (s_daemon == nullptr)
   {
      nxlog_write_tag(NXLOG_ERROR, DEBUG_TAG, _T("Failed to start HTTP server on %s:%u"), listenAddress, port);
      return false;
   }

   nxlog_write_tag(NXLOG_INFO, DEBUG_TAG, _T("Listening on http://%s:%u%s (maximum request size %zu bytes, maximum %u connections)"), listenAddress, port, endpoint, maxRequestSize, maxConnections);
   return true;
}

/**
 * Stop HTTP receiver
 */
void StopReceiver()
{
   if (s_daemon != nullptr)
   {
      MHD_stop_daemon(s_daemon);
      s_daemon = nullptr;
      nxlog_debug_tag(DEBUG_TAG, 1, _T("HTTP server stopped"));
   }
}
