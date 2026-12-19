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
** File: auth.cpp
**
**/

#include "nxcore.h"
#include <netxms-webapi.h>
#include <nxcore_2fa.h>
#include <nms_users.h>

/**
 * Pending login request
 */
struct LoginRequest
{
   wchar_t loginName[MAX_USER_NAME];
   uint32_t userId;
   uint32_t graceLogins;
   uint64_t systemAccessRights;
   bool changePassword;
   bool intruderLockout;
   bool closeOtherSessions;
   time_t timestamp;
   TwoFactorAuthenticationToken *token;
};

/**
 * Pending login requests
 */
static SynchronizedHashMap<uuid, LoginRequest> s_pendingLoginRequests(Ownership::False);

/**
 * Lock for creation of pending login requests (to enforce limit of pending requests per user)
 */
static Mutex s_pendingLoginRequestCreationLock(MutexType::FAST);

/**
 * Time (in seconds) for which pending login request (waiting for 2FA response) is valid
 */
#define PENDING_LOGIN_REQUEST_TTL   60

/**
 * Maximum number of pending login requests (waiting for 2FA response) per user
 */
#define MAX_PENDING_LOGIN_REQUESTS_PER_USER  3

/**
 * Scheduled task for checking pending login requests
 */
void CheckPendingLoginRequests(const shared_ptr<ScheduledTaskParameters>& parameters)
{
   time_t expirationTime = time(nullptr) - PENDING_LOGIN_REQUEST_TTL;
   StructArray<uuid> expiredTokens;
   s_pendingLoginRequests.forEach(
      [expirationTime, &expiredTokens] (const uuid& id, LoginRequest *request) -> EnumerationCallbackResult
      {
         if (request->timestamp < expirationTime)
            expiredTokens.add(id);
         return _CONTINUE;
      });
   for(int i = 0; i < expiredTokens.size(); i++)
   {
      uuid id(*expiredTokens.get(i));
      LoginRequest *request = s_pendingLoginRequests.take(id);
      if (request != nullptr)
      {
         nxlog_debug_tag(DEBUG_TAG_WEBAPI, 5, _T("Login request \"%s\" has expired"), id.toString().cstr());
         delete request->token;
         delete request;
      }
   }
}

/**
 * Write audit log record for login attempt
 */
static void WriteLoginAuditLog(Context *context, bool success, uint32_t userId, const wchar_t *format, ...)
{
   va_list args;
   va_start(args, format);
   WriteAuditLog2(AUDIT_SECURITY, success, userId, context->getWorkstation(), 0, 0, format, args);
   va_end(args);
}

/**
 * Count failed second factor response and write audit log records
 */
static void RegisterFailed2FAResponse(Context *context, const LoginRequest& loginRequest)
{
   WriteLoginAuditLog(context, false, loginRequest.userId, L"User \"%s\" 2FA response validation failed (WebAPI)", loginRequest.loginName);
   if (RegisterAuthenticationFailure(loginRequest.userId))
      WriteLoginAuditLog(context, false, loginRequest.userId, L"User account \"%s\" temporary disabled due to excess count of failed authentication attempts", loginRequest.loginName);
}

/**
 * Complete login: run login hook, spend password grace login if password has to be changed, and issue access token.
 * Returns HTTP response code: 201 on success, 403 with error code in response document if login is denied by
 * login hook or grace login cannot be spent, or 500 if access token cannot be issued (user was deleted after
 * authentication had started), in which case response document is left untouched.
 */
static int CompleteLogin(Context *context, json_t *response, const LoginRequest& loginRequest)
{
   context->setLoginUser(loginRequest.userId, loginRequest.loginName, loginRequest.systemAccessRights);
   if (!ExecuteLoginHook(context, loginRequest.userId))
   {
      WriteLoginAuditLog(context, false, loginRequest.userId, L"User \"%s\" login failed with error code %d (WebAPI)", loginRequest.loginName, RCC_ACCESS_DENIED);
      json_object_set_new(response, "errorCode", json_integer(RCC_ACCESS_DENIED));
      return 403;
   }

   uint32_t graceLogins = loginRequest.graceLogins;
   if (loginRequest.changePassword)
   {
      uint32_t rcc = SpendGraceLogin(loginRequest.userId, &graceLogins);
      if (rcc != RCC_SUCCESS)
      {
         nxlog_debug_tag(DEBUG_TAG_WEBAPI, 4, L"Cannot spend grace login for user [%u] (error code %u)", loginRequest.userId, rcc);
         WriteLoginAuditLog(context, false, loginRequest.userId, L"User \"%s\" login failed with error code %d (WebAPI)", loginRequest.loginName, rcc);
         json_object_set_new(response, "errorCode", json_integer(rcc));
         return 403;
      }
   }

   shared_ptr<AuthenticationTokenDescriptor> descriptor = IssueAuthenticationToken(loginRequest.userId, AUTH_TOKEN_VALIDITY_TIME, AuthenticationTokenType::EPHEMERAL, L"Web access token");
   if (descriptor == nullptr)
   {
      nxlog_debug_tag(DEBUG_TAG_WEBAPI, 4, L"Cannot issue web access token for user [%u]", loginRequest.userId);
      return 500;
   }

   char encodedToken[64];
   json_object_set_new(response, "token", json_string(descriptor->token.toStringA(encodedToken)));
   descriptor->wipeValue();
   json_object_set_new(response, "userId", json_integer(loginRequest.userId));
   json_object_set_new(response, "fullName", json_string_w(GetUserFullName(loginRequest.userId)));
   json_object_set_new(response, "systemAccessRights", json_integer(loginRequest.systemAccessRights));
   json_object_set_new(response, "changePassword", json_boolean(loginRequest.changePassword));
   json_object_set_new(response, "graceLogins", json_integer(graceLogins));

   ResetAuthenticationFailures(loginRequest.userId);
   WriteLoginAuditLog(context, true, loginRequest.userId, L"User \"%s\" logged in (WebAPI)", loginRequest.loginName);
   return 201;
}

/**
 * Process 2FA response
 */
static int Process2FAResponse(Context *context)
{
   json_t *request = context->getRequestDocument();

   uuid requestId = uuid::parseA(json_object_get_string_utf8(request, "requestId", ""));
   LoginRequest *loginRequest = s_pendingLoginRequests.take(requestId);
   if (loginRequest == nullptr)
   {
      TCHAR buffer[64];
      nxlog_debug_tag(DEBUG_TAG_WEBAPI, 6, _T("Invalid pending login request ID %s"), requestId.toString(buffer));
      return 403;
   }

   json_t *response = json_object();
   int responseCode;

   TCHAR *userResponse = json_object_get_string_t(request, "response", nullptr);
   if (userResponse != nullptr)
   {
      if (loginRequest->timestamp < time(nullptr) - PENDING_LOGIN_REQUEST_TTL)
      {
         nxlog_debug_tag(DEBUG_TAG_WEBAPI, 6, L"Pending login request has expired");
         RegisterFailed2FAResponse(context, *loginRequest);
         responseCode = 403;
      }
      else if (Validate2FAResponse(loginRequest->token, userResponse, loginRequest->userId, nullptr, nullptr))
      {
         nxlog_debug_tag(DEBUG_TAG_WEBAPI, 6, _T("Two-factor authentication user response validation successful"));
         responseCode = CompleteLogin(context, response, *loginRequest);
      }
      else
      {
         nxlog_debug_tag(DEBUG_TAG_WEBAPI, 6, _T("Two-factor authentication user response validation failed"));
         RegisterFailed2FAResponse(context, *loginRequest);
         responseCode = 403;
      }
      MemFree(userResponse);
   }
   else
   {
      nxlog_debug_tag(DEBUG_TAG_WEBAPI, 6, _T("Two-factor authentication user response is missing"));
      responseCode = 400;
   }

   context->setResponseData(response);
   json_decref(response);

   delete loginRequest->token;
   delete loginRequest;

   return responseCode;
}

/**
 * Handler for /v1/login
 */
int H_Login(Context *context)
{
   json_t *request = context->getRequestDocument();
   if (request == nullptr)
   {
      nxlog_debug_tag(DEBUG_TAG_WEBAPI, 6, _T("Empty login request"));
      return 400;
   }

   if (json_object_get(request, "requestId") != nullptr)
   {
      nxlog_debug_tag(DEBUG_TAG_WEBAPI, 6, _T("Processing as 2FA response"));
      return Process2FAResponse(context);
   }

   TCHAR *username = json_object_get_string_t(request, "username", nullptr);
   if (username == nullptr)
   {
      nxlog_debug_tag(DEBUG_TAG_WEBAPI, 6, _T("User name missing in login request"));
      return 400;
   }

   const char *password = json_object_get_string_utf8(request, "password", nullptr);
   if (password == nullptr)
   {
      nxlog_debug_tag(DEBUG_TAG_WEBAPI, 6, _T("Password missing in login request"));
      MemFree(username);
      return 400;
   }

#if WITH_PRIVATE_EXTENSIONS
   if (!IsComponentRegistered(_T("EMCL")) && !IsComponentRegistered(_T("WEBAPI")))
   {
      nxlog_debug_tag(DEBUG_TAG_WEBAPI, 6, L"Login request rejected: required license not installed");
      MemFree(username);
      context->setErrorResponse("Required license not installed");
      return 403;
   }
#endif

   json_t *response = json_object();

   int responseCode;
   LoginRequest loginRequest;
   memset(&loginRequest, 0, sizeof(loginRequest));
   wcslcpy(loginRequest.loginName, username, MAX_USER_NAME);
   loginRequest.userId = INVALID_INDEX;
   uint32_t rcc = AuthenticateUser(username, password, 0, nullptr, nullptr, &loginRequest.userId, &loginRequest.systemAccessRights,
         &loginRequest.changePassword, &loginRequest.intruderLockout, &loginRequest.closeOtherSessions, false, &loginRequest.graceLogins);
   if (rcc == RCC_SUCCESS)
   {
      unique_ptr<StringList> methods = GetUserConfigured2FAMethods(loginRequest.userId);
      if (!methods->isEmpty())
      {
         nxlog_debug_tag(DEBUG_TAG_WEBAPI, 4, _T("Two-factor authentication is required (%d methods available)"), methods->size());

         TCHAR *selectedMethod = json_object_get_string_t(request, "method", nullptr);
         if ((selectedMethod == nullptr) || !methods->contains(selectedMethod))
         {
            StringBuffer content(_T("2FA "));
            for(int i = 0; i < methods->size(); i++)
            {
               if (i > 0)
                  content.append(_T(','));
               content.append(methods->get(i));
            }
            context->setResponseHeader(_T("WWW-Authenticate"), content);

            json_object_set_new(response, "methods", methods->toJson());

            responseCode = 401;
         }
         else
         {
            // Number of pending requests is limited because each one can send notification with code to user
            // and each one allows one guess of second factor response
            LockGuard lockGuard(s_pendingLoginRequestCreationLock);
            time_t expirationTime = time(nullptr) - PENDING_LOGIN_REQUEST_TTL;
            uint32_t userId = loginRequest.userId;
            int count = 0;
            s_pendingLoginRequests.forEach(
               [userId, expirationTime, &count] (const uuid& id, LoginRequest *request) -> EnumerationCallbackResult
               {
                  if ((request->userId == userId) && (request->timestamp >= expirationTime))
                     count++;
                  return _CONTINUE;
               });
            if (count >= MAX_PENDING_LOGIN_REQUESTS_PER_USER)
            {
               nxlog_debug_tag(DEBUG_TAG_WEBAPI, 4, L"Too many pending two-factor authentication requests for user [%u]", userId);
               WriteLoginAuditLog(context, false, userId, L"User \"%s\" login failed: too many pending 2FA requests (WebAPI)", loginRequest.loginName);
               json_object_set_new(response, "errorCode", json_integer(RCC_RESOURCE_BUSY));
               responseCode = 429;
            }
            else if ((loginRequest.token = Prepare2FAChallenge(selectedMethod, userId)) != nullptr)
            {
               uuid requestId = uuid::generate();

               StringBuffer content(_T("2FA "));
               content.append(selectedMethod);
               content.append(_T('='));
               content.append(requestId);
               content.append(_T('+'));
               content.append(loginRequest.token->getChallenge());
               context->setResponseHeader(_T("WWW-Authenticate"), content);

               json_object_set_new(response, "requestId", requestId.toJson());
               json_object_set_new(response, "method", json_string_t(selectedMethod));
               json_object_set_new(response, "challenge", json_string_t(loginRequest.token->getChallenge()));
               json_object_set_new(response, "qrLabel", json_string_t(loginRequest.token->getQRLabel()));

               loginRequest.timestamp = time(nullptr);
               s_pendingLoginRequests.set(requestId, new LoginRequest(loginRequest));

               responseCode = 401;
            }
            else
            {
               nxlog_debug_tag(DEBUG_TAG_WEBAPI, 4, _T("Cannot prepare two-factor authentication challenge for method \"%s\""), selectedMethod);
               responseCode = 500;
            }
         }

         MemFree(selectedMethod);
      }
      else if (Is2FAEnforcedForUser(loginRequest.userId))
      {
         // 2FA required but not configured - check grace logins
         int graceLogins = Get2FAGraceLogins(loginRequest.userId);
         if (graceLogins > 0)
         {
            nxlog_debug_tag(DEBUG_TAG_WEBAPI, 4, _T("Two-factor authentication enforcement active but not configured, allowing grace login (%d remaining)"), graceLogins - 1);
            responseCode = CompleteLogin(context, response, loginRequest);
            if (responseCode == 201)
            {
               // Grace login is spent only by login that passed all checks
               Decrease2FAGraceLogins(loginRequest.userId);
               json_object_set_new(response, "twoFASetupRequired", json_true());
               json_object_set_new(response, "twoFAGraceLogins", json_integer(graceLogins - 1));
            }
         }
         else
         {
            nxlog_debug_tag(DEBUG_TAG_WEBAPI, 4, _T("Two-factor authentication enforcement active, no 2FA configured, and no grace logins remaining - denying login"));
            WriteLoginAuditLog(context, false, loginRequest.userId, L"User \"%s\" login failed with error code %d (WebAPI)", loginRequest.loginName, RCC_2FA_SETUP_MANDATORY);
            json_object_set_new(response, "errorCode", json_integer(RCC_2FA_SETUP_MANDATORY));
            responseCode = 403;
         }
      }
      else
      {
         nxlog_debug_tag(DEBUG_TAG_WEBAPI, 4, _T("Two-factor authentication is not required (not configured)"));
         responseCode = CompleteLogin(context, response, loginRequest);
      }
   }
   else
   {
      WriteLoginAuditLog(context, false, loginRequest.userId, L"User \"%s\" login failed with error code %d (WebAPI)", loginRequest.loginName, rcc);
      if (loginRequest.intruderLockout)
         WriteLoginAuditLog(context, false, loginRequest.userId, L"User account \"%s\" temporary disabled due to excess count of failed authentication attempts", loginRequest.loginName);
      json_object_set_new(response, "errorCode", json_integer(rcc));
      responseCode = 403;
   }

   context->setResponseData(response);
   json_decref(response);

   MemFree(username);

   return responseCode;
}

/**
 * Handler for /v1/logout
 */
int H_Logout(Context *context)
{
   RevokeAuthenticationToken(context->getAuthenticationToken());
   return 204;
}
