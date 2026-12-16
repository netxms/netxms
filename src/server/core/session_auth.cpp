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
** File: session_auth.cpp
**
**/

#include "nxcore.h"
#include <nxcore_2fa.h>
#include <nms_users.h>
#include <nxai.h>
#include "session.h"

int RadiusChallengeResponse(const wchar_t *login, const wchar_t *otp, const RADIUSChallengeData *challengeData);

void GetClientConfigurationHints(NXCPMessage *msg, uint32_t userId);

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

   if (m_clientType == CLIENT_TYPE_WEB)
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

   if (!isAuthenticated())
   {
      uint32_t rcc;
      delete m_loginInfo;
      m_loginInfo = new LoginInfo();
      int authType = request.getFieldAsInt16(VID_AUTH_TYPE);
      debugPrintf(4, _T("Selected authentication type is %d"), authType);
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
               debugPrintf(4, _T("Two-factor authentication is not required (valid trusted device token provided)"));
               rcc = finalizeLogin(request, &response);
               delete_and_null(m_loginInfo);
            }
            else
            {
               debugPrintf(4, _T("Two-factor authentication is required (%d methods available)"), methods->size());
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
               Decrease2FAGraceLogins(m_userId);
               debugPrintf(4, _T("Two-factor authentication enforcement active but not configured, allowing grace login (%d remaining)"), graceLogins - 1);
               rcc = finalizeLogin(request, &response);
               delete_and_null(m_loginInfo);
               response.setField(VID_2FA_SETUP_REQUIRED, true);
               response.setField(VID_2FA_GRACE_LOGINS, static_cast<int32_t>(graceLogins - 1));
            }
            else
            {
               debugPrintf(4, _T("Two-factor authentication enforcement active, no 2FA configured, and no grace logins remaining - denying login"));
               rcc = RCC_2FA_SETUP_MANDATORY;
            }
         }
         else
         {
            debugPrintf(4, _T("Two-factor authentication is not required (not configured)"));
            rcc = finalizeLogin(request, &response);
            delete_and_null(m_loginInfo);
         }
      }
      else if (rcc == RCC_RADIUS_ACCESS_CHALLENGE)
      {
         // RADIUS Access-Challenge - pass Reply-Message as challenge text and the
         // configured 2FA token timeout to the client; client will collect the OTP
         // and submit it via CMD_2FA_VALIDATE_RESPONSE without going through the
         // method selection / prepare-challenge phase.
         response.setFieldFromUtf8String(VID_CHALLENGE, m_loginInfo->radiusChallenge.replyMessage);
         int32_t tokenTimeout = ConfigReadInt(_T("Server.Security.2FA.TokenTimeout"), 120);
         if (tokenTimeout > 0)
            response.setField(VID_TIMEOUT, static_cast<uint32_t>(tokenTimeout));
         debugPrintf(4, _T("RADIUS Access-Challenge: presenting challenge to user (reply-message: \"%hs\")"),
               m_loginInfo->radiusChallenge.replyMessage);
      }
      else
      {
         writeAuditLog(AUDIT_SECURITY, false, 0, _T("User \"%s\" login failed with error code %d (client info: %s)"), m_loginInfo->loginName, rcc, m_clientInfo);
         if (m_loginInfo->intruderLockout)
         {
            writeAuditLog(AUDIT_SECURITY, false, 0, _T("User account \"%s\" temporary disabled due to excess count of failed authentication attempts"), m_loginInfo->loginName);
         }
         m_userId = INVALID_INDEX;   // reset user ID to avoid incorrect count of logged in sessions for that user
      }
      response.setField(VID_RCC, rcc);
   }
   else
   {
      response.setField(VID_RCC, RCC_OUT_OF_STATE_REQUEST);
   }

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
                     m_loginInfo->loginName, lookupRcc, m_clientInfo);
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
                        m_loginInfo->loginName, rcc, m_clientInfo);
               }
               else
               {
                  writeAuditLog(AUDIT_SECURITY, true, 0, _T("User \"%s\" successfully authenticated via RADIUS challenge-response (client info: %s)"),
                        m_loginInfo->loginName, m_clientInfo);
               }
            }
         }
         else
         {
            const TCHAR *outcome = (radResult == RADIUS_RESULT_REJECT) ? _T("rejected by server") :
                  (radResult == RADIUS_RESULT_TIMEOUT) ? _T("timed out") : _T("failed");
            writeAuditLog(AUDIT_SECURITY, false, 0, _T("User \"%s\" RADIUS challenge-response %s (result=%d, client info: %s)"),
                  m_loginInfo->loginName, outcome, radResult, m_clientInfo);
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
               writeAuditLog(AUDIT_SECURITY, false, 0, _T("User \"%s\" 2FA response validation failed with error code %d (client info: %s)"), m_loginInfo->loginName, rcc, m_clientInfo);
            }
            MemFree(trustedDeviceToken);
         }
         else
         {
            writeAuditLog(AUDIT_SECURITY, false, 0, _T("User \"%s\" 2FA response validation failed (client info: %s)"), m_loginInfo->loginName, m_clientInfo);
            response.setField(VID_RCC, RCC_FAILED_2FA_VALIDATION);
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
 * Finalize login
 */
uint32_t ClientSession::finalizeLogin(const NXCPMessage& request, NXCPMessage *response)
{
   uint32_t rcc = RCC_SUCCESS;

   // Additional validation by loaded modules
   ENUMERATE_MODULES(pfAdditionalLoginCheck)
   {
      rcc = CURRENT_MODULE.pfAdditionalLoginCheck(m_userId, request);
      if (rcc != RCC_SUCCESS)
      {
         debugPrintf(4, _T("Login blocked by module %s (rcc=%u)"), CURRENT_MODULE.name, rcc);
         break;
      }
   }

   // Execute login hook script
   ScriptVMHandle vm = CreateServerScriptVM(_T("Hook::Login"), shared_ptr<NetObj>());
   if (vm.isValid())
   {
      vm->setGlobalVariable("$session", vm->createValue(vm->createObject(&g_nxslClientSessionClass, this)));
      vm->setGlobalVariable("$user", GetUserDBObjectForNXSL(m_userId, vm));
      if (vm->run())
      {
         NXSL_Value *result = vm->getResult();
         if (!result->isNull() && result->isFalse())
         {
            debugPrintf(4, _T("Login blocked by hook script"));
            rcc = RCC_ACCESS_DENIED;
         }
      }
      else
      {
         debugPrintf(4, _T("Login hook script execution error (%s)"), vm->getErrorText());
         ReportScriptError(SCRIPT_CONTEXT_LOGIN, nullptr, 0, vm->getErrorText(), _T("Hook::Login"));
      }
      vm.destroy();
   }
   else
   {
      debugPrintf(4, _T("Login hook script %s"), (vm.failureReason() == ScriptVMFailureReason::SCRIPT_IS_EMPTY) ? _T("is empty") : _T("not found"));
   }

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
      response->setField(VID_RETENTION_TIME, (int32_t)DCObject::m_defaultRetentionTime);
      response->setField(VID_TEMPLATE_REMOVAL_GP, ConfigReadInt(L"DataCollection.TemplateRemovalGracePeriod", 0));
      response->setField(VID_ALARM_STATUS_FLOW_STATE, ConfigReadBoolean(L"Alarms.StrictStatusFlow", false));
      response->setField(VID_TIMED_ALARM_ACK_ENABLED, ConfigReadBoolean(L"Alarms.EnableTimedAck", false));
      response->setField(VID_DCI_AGGREGATION_ENABLED, ConfigReadBoolean(L"DataCollection.Aggregation.Enabled", false));
      response->setField(VID_VIEW_REFRESH_INTERVAL, (uint16_t)ConfigReadInt(L"Client.MinViewRefreshInterval", 300));
      response->setField(VID_HELPDESK_LINK_ACTIVE, (g_flags & AF_HELPDESK_LINK_ACTIVE) != 0);
      response->setField(VID_ALARM_LIST_DISP_LIMIT, ConfigReadULong(_T("Client.AlarmList.DisplayLimit"), 4096));
      response->setField(VID_SERVER_COMMAND_TIMEOUT, ConfigReadULong(_T("Server.CommandOutputTimeout"), 60));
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
      writeAuditLog(AUDIT_SECURITY, true, 0, _T("User \"%s\" logged in (language: %s; client info: %s)"), m_loginInfo->loginName, m_language, m_clientInfo);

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
      writeAuditLog(AUDIT_SECURITY, false, 0, _T("User \"%s\" login failed with error code %u (client info: %s)"), m_loginInfo->loginName, rcc, m_clientInfo);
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
      else
      {
         AuthenticationTokenType type = persistent ? AuthenticationTokenType::PERSISTENT :
            (singleUse ? AuthenticationTokenType::SINGLE_USE :
               (((userId == m_userId) && keepsOtherSessions()) ? AuthenticationTokenType::SERVICE : AuthenticationTokenType::EPHEMERAL));
         shared_ptr<AuthenticationTokenDescriptor> token = IssueAuthenticationToken(userId, validityTime, type, CHECK_NULL_EX(description), 0);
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
               writeAuditLog(AUDIT_SECURITY, true, 0, L"Issued %s authentication token for user %s [%u] (description: %s)",
                  tokenTypeName, ResolveUserId(userId, buffer, true), userId, CHECK_NULL_EX(description));
            }
            else if (persistent || singleUse)
            {
               writeAuditLog(AUDIT_SECURITY, true, 0, L"Issued %s authentication token for itself (description: %s)", tokenTypeName, CHECK_NULL_EX(description));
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
 * Send users database to client
 */
void ClientSession::sendUserDB(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   response.setField(VID_RCC, RCC_SUCCESS);
   sendMessage(response);
	response.deleteAllFields();

   // Send user database
	Iterator<UserDatabaseObject> users = OpenUserDatabase();
	while(users.hasNext())
   {
	   UserDatabaseObject *object = users.next();
	   response.setCode(object->isGroup() ? CMD_GROUP_DATA : CMD_USER_DATA);
		object->fillMessage(&response);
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

   // Send user database
   unique_ptr<ObjectArray<UserDatabaseObject>> users = FindUserDBObjects(userIds);
   for (int i = 0; i < users->size(); i++)
   {
      UserDatabaseObject *object = users->get(i);
      response.setCode(object->isGroup() ? CMD_GROUP_DATA : CMD_USER_DATA);
      object->fillMessage(&response);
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
 * Copy or move user variables to another user. VID_NAME holds variable name pattern
 * ('*' is a wildcard). Existing variables of destination user are overwritten.
 */
void ClientSession::copyUserVariable(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   if (m_systemAccessRights & SYSTEM_ACCESS_MANAGE_USERS)
   {
      uint32_t srcUserId = request.isFieldExist(VID_USER_ID) ? request.getFieldAsUInt32(VID_USER_ID) : m_userId;
      uint32_t dstUserId = request.getFieldAsUInt32(VID_DST_USER_ID);
      bool move = request.getFieldAsBoolean(VID_MOVE_FLAG);

      StringBuffer pattern = request.getFieldAsString(VID_NAME, MAX_USERVAR_NAME_LENGTH);
      pattern.replace(L"*", L"%");

      DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
      DB_STATEMENT hStmt = DBPrepare(hdb, L"SELECT var_name,var_value FROM user_profiles WHERE user_id=? AND var_name LIKE ?");
      if (hStmt != nullptr)
      {
         DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, srcUserId);
         DBBind(hStmt, 2, DB_SQLTYPE_VARCHAR, pattern, DB_BIND_STATIC);
         DB_RESULT hResult = DBSelectPrepared(hStmt);
         DBFreeStatement(hStmt);
         if (hResult != nullptr)
         {
            uint32_t rcc = RCC_SUCCESS;
            int rows = DBGetNumRows(hResult);
            for(int i = 0; (i < rows) && (rcc == RCC_SUCCESS); i++)
            {
               wchar_t name[MAX_USERVAR_NAME_LENGTH];
               DBGetField(hResult, i, 0, name, MAX_USERVAR_NAME_LENGTH);

               bool exist = false;
               hStmt = DBPrepare(hdb, L"SELECT var_name FROM user_profiles WHERE user_id=? AND var_name=?");
               if (hStmt == nullptr)
               {
                  rcc = RCC_DB_FAILURE;
                  break;
               }
               DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, dstUserId);
               DBBind(hStmt, 2, DB_SQLTYPE_VARCHAR, name, DB_BIND_STATIC);
               DB_RESULT hResult2 = DBSelectPrepared(hStmt);
               if (hResult2 != nullptr)
               {
                  exist = (DBGetNumRows(hResult2) > 0);
                  DBFreeResult(hResult2);
               }
               DBFreeStatement(hStmt);

               hStmt = DBPrepare(hdb, exist ?
                        L"UPDATE user_profiles SET var_value=? WHERE user_id=? AND var_name=?" :
                        L"INSERT INTO user_profiles (var_value,user_id,var_name) VALUES (?,?,?)");
               if (hStmt == nullptr)
               {
                  rcc = RCC_DB_FAILURE;
                  break;
               }
               DBBind(hStmt, 1, DB_SQLTYPE_TEXT, DBGetField(hResult, i, 1, nullptr, 0), DB_BIND_DYNAMIC);
               DBBind(hStmt, 2, DB_SQLTYPE_INTEGER, dstUserId);
               DBBind(hStmt, 3, DB_SQLTYPE_VARCHAR, name, DB_BIND_STATIC);
               if (!DBExecute(hStmt))
                  rcc = RCC_DB_FAILURE;
               DBFreeStatement(hStmt);

               if (move && (rcc == RCC_SUCCESS))
               {
                  hStmt = DBPrepare(hdb, L"DELETE FROM user_profiles WHERE user_id=? AND var_name=?");
                  if (hStmt == nullptr)
                  {
                     rcc = RCC_DB_FAILURE;
                     break;
                  }
                  DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, srcUserId);
                  DBBind(hStmt, 2, DB_SQLTYPE_VARCHAR, name, DB_BIND_STATIC);
                  if (!DBExecute(hStmt))
                     rcc = RCC_DB_FAILURE;
                  DBFreeStatement(hStmt);
               }

               if (rcc == RCC_SUCCESS)
                  writeAuditLog(AUDIT_SECURITY, true, 0, L"User variable %s %s from [%u] to [%u]", name, move ? L"moved" : L"copied", srcUserId, dstUserId);
            }
            DBFreeResult(hResult);
            response.setField(VID_RCC, rcc);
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
      writeAuditLog(AUDIT_SECURITY, false, 0, L"Access denied on copy user variable");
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
      uint32_t rcc = DeleteUser2FAMethodBinding(userId, name);
      if (rcc == RCC_SUCCESS)
      {
         TCHAR buffer[MAX_USER_NAME];
         writeAuditLog(AUDIT_SECURITY, true, 0, L"2FA method \"%s\" binding deleted for user \"%s\"", name, ResolveUserId(userId, buffer, true));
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
