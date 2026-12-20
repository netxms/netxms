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
** File: webapi_router.cpp
**
**/

#include "nxcore.h"
#include <netxms-webapi.h>
#include <nms_users.h>

/**
 * Route
 */
struct Route
{
   char *path;
   size_t len;
   Route *next;
   Route *sub;
   RouteHandler handlers[5];
   MHD_UpgradeHandler upgradeHandler;
   bool auth;
   bool availableOnStandby;
   bool acceptJson;
   bool acceptProtobuf;
   bool acceptImage;
   bool acceptBinary;
   char scope[32];
};

/**
 * Registered routes
 */
static Route *s_root = nullptr;

/**
 * Mask authentication token for logging (shows first 4 and last 4 characters)
 */
static void MaskToken(const char *token, char *masked, size_t size)
{
   size_t len = strlen(token);
   if (len <= 8)
   {
      strlcpy(masked, "********", size);
   }
   else
   {
      snprintf(masked, size, "%.4s****%.4s", token, token + len - 4);
   }
}

/**
 * Check if request carries payload
 */
static bool RequestHasBody(MHD_Connection *connection)
{
   const char *transferEncoding = MHD_lookup_connection_value(connection, MHD_HEADER_KIND, MHD_HTTP_HEADER_TRANSFER_ENCODING);
   if ((transferEncoding != nullptr) && stricmp(transferEncoding, "identity"))
      return true;   // Chunked or other non-identity transfer encoding - payload size is not known in advance

   const char *contentLength = MHD_lookup_connection_value(connection, MHD_HEADER_KIND, MHD_HTTP_HEADER_CONTENT_LENGTH);
   return (contentLength != nullptr) && (strtoul(contentLength, nullptr, 10) > 0);
}

/**
 * Add route
 */
void RouteBuilder::build()
{
   if (nxlog_get_debug_level_tag(DEBUG_TAG_WEBAPI) >= 4)
   {
      StringBuffer methods;
      if (m_handlers[(int)Method::GET] != nullptr)
         methods.append(L"GET ");
      if (m_handlers[(int)Method::POST] != nullptr)
         methods.append(L"POST ");
      if (m_handlers[(int)Method::PUT] != nullptr)
         methods.append(L"PUT ");
      if (m_handlers[(int)Method::PATCH] != nullptr)
         methods.append(L"PATCH ");
      if (m_handlers[(int)Method::DELETE] != nullptr)
         methods.append(L"DELETE ");
      methods.trim();
      nxlog_debug_tag(DEBUG_TAG_WEBAPI, 4, L"Registering endpoint /%hs [%s]%s%s%hs%s", m_path, methods.cstr(),
         m_auth ? L"" : L" (no auth)", (m_scope[0] != 0) ? L" (scope: " : L"", m_scope, (m_scope[0] != 0) ? L")" : L"");
   }

   if (m_scope[0] != 0)
      RegisterAuthenticationTokenScope(m_scope);

   if (s_root == nullptr)
   {
      s_root = MemAllocStruct<Route>();
   }

   if (*m_path == 0)
   {
      memcpy(s_root->handlers, m_handlers, sizeof(m_handlers));
      s_root->upgradeHandler = m_upgradeHandler;
      s_root->auth = m_auth;
      s_root->availableOnStandby = m_availableOnStandby;
      s_root->acceptJson = m_acceptJson;
      s_root->acceptProtobuf = m_acceptProtobuf;
      s_root->acceptImage = m_acceptImage;
      s_root->acceptBinary = m_acceptBinary;
      strlcpy(s_root->scope, m_scope, sizeof(s_root->scope));
      return;
   }

   Route *curr = s_root;

   char temp[1024];
   strlcpy(temp, m_path, sizeof(temp));
   char *p = temp;
   while(true)
   {
      char *s = strchr(p, '/');
      if (s == nullptr)
         break;

      *s = 0;
      Route *r;
      for(r = curr->sub; r != nullptr; r = r->next)
         if (!strcmp(r->path, p))
            break;

      if (r == nullptr)
      {
         r = MemAllocStruct<Route>();
         r->path = MemCopyStringA(p);
         r->len = strlen(p);
         r->next = curr->sub;
         curr->sub = r;
      }
      curr = r;

      p = s + 1;
   }

   Route *r;
   for(r = curr->sub; r != nullptr; r = r->next)
      if (!strcmp(r->path, p))
         break;

   if (r == nullptr)
   {
      r = MemAllocStruct<Route>();
      r->path = MemCopyStringA(p);
      r->len = strlen(p);
      r->next = curr->sub;
      curr->sub = r;
   }

   memcpy(r->handlers, m_handlers, sizeof(m_handlers));
   r->upgradeHandler = m_upgradeHandler;
   r->auth = m_auth;
   r->availableOnStandby = m_availableOnStandby;
   r->acceptJson = m_acceptJson;
   r->acceptProtobuf = m_acceptProtobuf;
   r->acceptImage = m_acceptImage;
   r->acceptBinary = m_acceptBinary;
   strlcpy(r->scope, m_scope, sizeof(r->scope));
}

/**
 * Route request. Selects appropriate route handler and checks authorization if needed.
 * Returns request context on success and NULL on failure.
 */
Context *RouteRequest(MHD_Connection *connection, const char *path, const char *method, int *responseCode)
{
   if (path[0] != '/')
   {
      *responseCode = 404;
      return nullptr;
   }

   StringMap placeholderValues;

   const char *p = &path[1];
   const char *s = p;
   Route *curr = s_root;
   while((s != nullptr) && (*s != 0))
   {
      s = strchr(p, '/');
      size_t l = (s != nullptr) ? s - p : strlen(p);

      // Check exact match first
      Route *r;
      for(r = curr->sub; r != nullptr; r = r->next)
      {
         if ((r->len == l) && (r->path[0] != ':') && !memcmp(r->path, p, l))
            break;
      }

      // Check for placeholders
      if (r == nullptr)
      {
         for(r = curr->sub; r != nullptr; r = r->next)
         {
            if (r->path[0] == ':')
            {
               wchar_t key[256], value[256];
               utf8_to_wchar(&r->path[1], -1, key, 256);
               size_t chars = utf8_to_wchar(p, l, value, 255);
               value[chars] = 0;
               placeholderValues.set(key, value);
               break;
            }
         }
      }

      if (r == nullptr)
      {
         *responseCode = 404;
         return nullptr;
      }

      curr = r;
      p = s + 1;
   }

   Method methodId = MethodFromSymbolicName(method);
   if (methodId == Method::UNKNOWN)
   {
      *responseCode = 405; // method not allowed
      return nullptr;
   }

   RouteHandler handler = curr->handlers[(int)methodId];
   if (handler == nullptr)
   {
      *responseCode = 405; // method not allowed
      return nullptr;
   }

   // Until server initialization is completed (on a cluster node in standby role, until activation) only routes
   // explicitly marked as available in standby (HA status/health) are served: server modules are not started yet,
   // and on a standby node user database is not loaded, so authentication is not possible anyway
   if (!curr->availableOnStandby && !(g_flags & AF_SERVER_INITIALIZED))
   {
      nxlog_debug_tag(DEBUG_TAG_WEBAPI, 6, L"Request rejected: server initialization is not completed");
      *responseCode = 503;  // Service Unavailable
      return nullptr;
   }

   // Check content type if content is expected. Action-style endpoints do not take request document,
   // and most HTTP clients do not send content type header for requests without payload, so request
   // without payload and without content type header is accepted as is.
   const char *contentType = MHD_lookup_connection_value(connection, MHD_HEADER_KIND, MHD_HTTP_HEADER_CONTENT_TYPE);
   if (((methodId == Method::POST) || (methodId == Method::PUT) || (methodId == Method::PATCH)) &&
       ((contentType != nullptr) || RequestHasBody(connection)))
   {
      bool validContentType = curr->acceptJson && (contentType != nullptr) &&
         (!strcmp(contentType, "application/json") || !strncmp(contentType, "application/json;", 17));
      if (!validContentType && curr->acceptProtobuf)
      {
         validContentType = (contentType != nullptr) &&
            (!strcmp(contentType, "application/x-protobuf") || !strncmp(contentType, "application/x-protobuf;", 23));
      }
      if (!validContentType && curr->acceptImage)
      {
         validContentType = (contentType != nullptr) &&
            (!strcmp(contentType, "image/svg+xml") || !strcmp(contentType, "image/png") || !strcmp(contentType, "image/jpeg"));
      }
      if (!validContentType && curr->acceptBinary)
      {
         validContentType = (contentType != nullptr) && !strcmp(contentType, "application/octet-stream");
      }
      if (!validContentType)
      {
         nxlog_debug_tag(DEBUG_TAG_WEBAPI, 6, L"Unsupported media type \"%hs\"", CHECK_NULL_A(contentType));
         *responseCode = 415;  // Unsupported Media Type
         return nullptr;
      }
   }

   // Check authentication
   UserAuthenticationToken token;
   uint32_t userId = INVALID_UID;
   wchar_t loginName[MAX_USER_NAME] = L"";
   uint64_t systemAccessRights = 0;
   time_t tokenMaxExpiresAt = 0;  // For token expiration warning headers
   if (curr->auth)
   {
      nxlog_debug_tag(DEBUG_TAG_WEBAPI, 6, L"Selected route requires authentication");

      char encodedToken[64] = "";
      MHD_get_connection_values(connection, MHD_HEADER_KIND,
         [] (void *context, MHD_ValueKind kind, const char *key, const char *value)
         {
            if (!stricmp(key, "Authorization") && !strnicmp(value, "Bearer ", 7))
            {
               strlcpy(static_cast<char*>(context), &value[7], 64);
               return MHD_NO;
            }
            return MHD_YES;
         }, encodedToken);
      if (encodedToken[0] == 0)
      {
         nxlog_debug_tag(DEBUG_TAG_WEBAPI, 6, L"Authentication token not provided in request");
         *responseCode = 401;  // Unauthorized
         return nullptr;
      }

      token = UserAuthenticationToken::parseA(encodedToken);
      if (token.isNull())
      {
         char masked[32];
         MaskToken(encodedToken, masked, sizeof(masked));
         nxlog_debug_tag(DEBUG_TAG_WEBAPI, 6, L"Authentication token \"%hs\" provided in request has invalid format", masked);
         *responseCode = 401;  // Unauthorized
         return nullptr;
      }

      time_t tokenExpiresAt = 0;
      char tokenScope[MAX_TOKEN_SCOPE_LENGTH];
      if (!ValidateAuthenticationToken(token, &userId, AUTH_TOKEN_VALIDITY_TIME, &tokenExpiresAt, &tokenMaxExpiresAt /* updates outer scope var */, tokenScope))
      {
         char masked[32];
         MaskToken(encodedToken, masked, sizeof(masked));
         nxlog_debug_tag(DEBUG_TAG_WEBAPI, 6, L"Authentication token \"%hs\" provided in request is invalid or expired", masked);
         *responseCode = 401;  // Unauthorized
         return nullptr;
      }

      // Token restricted to a scope is accepted only by routes of that scope. Unrestricted token is accepted by
      // every route, and access to the route is controlled by the rights of the user who owns the token.
      if ((tokenScope[0] != 0) && strcmp(tokenScope, curr->scope))
      {
         char masked[32];
         MaskToken(encodedToken, masked, sizeof(masked));
         nxlog_debug_tag(DEBUG_TAG_WEBAPI, 6, L"Authentication token \"%hs\" provided in request is restricted to scope \"%hs\", route scope is \"%hs\"",
            masked, tokenScope, curr->scope);
         *responseCode = 403;  // Forbidden
         return nullptr;
      }

      uint32_t rcc;
      if (!ValidateUserId(userId, loginName, &systemAccessRights, &rcc))
      {
         char masked[32];
         MaskToken(encodedToken, masked, sizeof(masked));
         nxlog_debug_tag(DEBUG_TAG_WEBAPI, 6, L"Authentication token \"%hs\" provided in request is valid but associated login is not (RCC=%u)", masked, rcc);
         *responseCode = 403;  // Forbidden
         return nullptr;
      }

      nxlog_debug_tag(DEBUG_TAG_WEBAPI, 6, L"Authentication token provided in request successfully passed validation (userId=%u)", userId);

      // Check if token is approaching expiration and add warning headers
      if (tokenMaxExpiresAt > 0)
      {
         uint32_t warningThreshold = GetAuthTokenWarningThreshold();
         if (warningThreshold > 0)
         {
            time_t now = time(nullptr);
            time_t timeRemaining = tokenMaxExpiresAt - now;
            if (timeRemaining > 0 && timeRemaining <= static_cast<time_t>(warningThreshold))
            {
               // Token is approaching max expiration - headers will be added to response context below
               nxlog_debug_tag(DEBUG_TAG_WEBAPI, 6, L"Token approaching max expiration, %d seconds remaining", static_cast<int>(timeRemaining));
            }
         }
      }
   }

   Context *context = new Context(connection, path, methodId, handler, token, userId, loginName, systemAccessRights, std::move(placeholderValues), curr->upgradeHandler);

   // Add token expiration warning headers if needed
   if ((tokenMaxExpiresAt > 0) && (GetAuthTokenWarningThreshold() > 0))
   {
      time_t now = time(nullptr);
      time_t timeRemaining = tokenMaxExpiresAt - now;
      if ((timeRemaining > 0) && (timeRemaining <= static_cast<time_t>(GetAuthTokenWarningThreshold())))
      {
         wchar_t buffer[32];
         context->setResponseHeader(_T("X-Token-Expires-In"), IntegerToString(static_cast<int>(timeRemaining), buffer));
         context->setResponseHeader(_T("X-Token-Refresh-Recommended"), _T("true"));
      }
   }

   return context;
}
