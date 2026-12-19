/*
** NetXMS - Network Management System
** Copyright (C) 2021-2025 Raden Solutions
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
** File: 2fa.cpp
**
**/

#include "nxcore.h"
#include <nms_users.h>
#include <nxcore_2fa.h>

#define DEBUG_TAG _T("2fa")

/**
 * Size of trusted device token in bytes
 */
#define TRUSTED_DEVICE_TOKEN_SIZE 32

/**
 * TOTP token constructor
 */
TOTPToken::TOTPToken(const TCHAR* methodName, const BYTE* secret, const TCHAR *userName, bool newSecret) : TwoFactorAuthenticationToken(methodName)
{
   memcpy(m_secret, secret, TOTP_SECRET_LENGTH);
   m_newSecret = newSecret;
   if (newSecret)
   {
      char issuer[256] = "NetXMS (";
      ConfigReadStrUTF8(_T("Server.Name"), &issuer[8], 240, "");
      if (issuer[8] == 0)
         GetLocalIPAddress().toStringA(&issuer[8]);
      strcat(issuer, ")");

      char urlEncodedIssuer[1024];
      URLEncode(issuer, urlEncodedIssuer, sizeof(urlEncodedIssuer));

      char encodedSecret[TOTP_SECRET_LENGTH * 2];
      base32_encode(reinterpret_cast<const char*>(secret), TOTP_SECRET_LENGTH, encodedSecret, sizeof(encodedSecret));
      size_t slen = strlen(encodedSecret);
      if (encodedSecret[slen - 1] == '=')
         encodedSecret[slen - 1] = 0;  // Remove Base32 padding

      char uri[4096] = "otpauth://totp/";
      strcat(uri, urlEncodedIssuer);
      strcat(uri, ":");
      size_t l = strlen(uri);
      tchar_to_utf8(userName, -1, &uri[l], sizeof(uri) - l);
      strlcat(uri, "?issuer=", sizeof(uri));
      strlcat(uri, urlEncodedIssuer, sizeof(uri));
      strlcat(uri, "&digits=6&algorithm=SHA1&secret=", sizeof(uri));
      strlcat(uri, encodedSecret, sizeof(uri));

      m_uri = WideStringFromUTF8String(uri);
   }
   else
   {
      m_uri = nullptr;
   }
}

/**
 * TOTP token destructor
 */
TOTPToken::~TOTPToken()
{
   MemFree(m_uri);
};

/**
 * Authentication method base class
 */
class TwoFactorAuthenticationMethod
{
protected:
   TCHAR m_methodName[MAX_OBJECT_NAME];
   TCHAR m_description[MAX_2FA_DESCRIPTION];
   char *m_configuration;
   bool m_isValid;

   TwoFactorAuthenticationMethod(const TCHAR *name, const TCHAR *description, char *configuration);

public:
   virtual ~TwoFactorAuthenticationMethod();

   virtual const TCHAR *getDriverName() const = 0;
   virtual TwoFactorAuthenticationToken* prepareChallenge(uint32_t userId) = 0;
   virtual bool validateResponse(TwoFactorAuthenticationToken *token, const TCHAR *response, uint32_t userId) = 0;
   virtual unique_ptr<StringMap> extractBindingConfiguration(const Config& binding) const = 0;
   virtual void updateBindingConfiguration(Config* binding, const StringMap& updates) const = 0;

   bool isValid() const { return m_isValid; }
   const TCHAR *getName() const { return m_methodName; }
   const TCHAR *getDescription() const { return m_description; }
   const char *getConfiguration() const { return m_configuration; }

   json_t *toJson() const;
   bool saveToDatabase() const;
};

static StringObjectMap<TwoFactorAuthenticationMethod> s_methods(Ownership::True);
static Mutex s_authMethodListLock;

/**
 * Authentication method base constructor
 */
TwoFactorAuthenticationMethod::TwoFactorAuthenticationMethod(const TCHAR *name, const TCHAR *description, char *configuration)
{
   m_isValid = false;
   _tcslcpy(m_methodName, name, MAX_OBJECT_NAME);
   _tcslcpy(m_description, description, MAX_2FA_DESCRIPTION);
   m_configuration = configuration;
}

/**
 * Authentication method base destructor
 */
TwoFactorAuthenticationMethod::~TwoFactorAuthenticationMethod()
{
   MemFree(m_configuration);
}

/**
 * Save 2FA method to database
 */
bool TwoFactorAuthenticationMethod::saveToDatabase() const
{
   bool success = false;
   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
   DB_STATEMENT hStmt;
   if (IsDatabaseRecordExist(hdb, _T("two_factor_auth_methods"), _T("name"), m_methodName))
   {
      hStmt = DBPrepare(hdb, _T("UPDATE two_factor_auth_methods SET driver=?,description=?,configuration=? WHERE name=?"));
   }
   else
   {
      hStmt = DBPrepare(hdb, _T("INSERT INTO two_factor_auth_methods (driver,description,configuration,name) VALUES (?,?,?,?)"));
   }
   if (hStmt != nullptr)
   {
      DBBind(hStmt, 1, DB_SQLTYPE_VARCHAR, getDriverName(), DB_BIND_STATIC);
      DBBind(hStmt, 2, DB_SQLTYPE_VARCHAR, m_description, DB_BIND_STATIC);
      DBBind(hStmt, 3, DB_SQLTYPE_TEXT, DB_CTYPE_UTF8_STRING, m_configuration, DB_BIND_STATIC);
      DBBind(hStmt, 4, DB_SQLTYPE_VARCHAR, m_methodName, DB_BIND_STATIC);
      success = DBExecute(hStmt);
      DBFreeStatement(hStmt);
   }

   DBConnectionPoolReleaseConnection(hdb);
   return success;
}

/**
 * Convert two-factor authentication method to JSON
 */
json_t *TwoFactorAuthenticationMethod::toJson() const
{
   json_t *json = json_object();
   json_object_set_new(json, "name", json_string_w(m_methodName));
   json_object_set_new(json, "driver", json_string_w(getDriverName()));
   json_object_set_new(json, "description", json_string_w(m_description));
   json_object_set_new(json, "isValid", json_boolean(m_isValid));

   json_t *configuration = nullptr;
   if ((m_configuration != nullptr) && (*m_configuration != 0))
   {
      json_error_t error;
      configuration = json_loads(m_configuration, 0, &error);
      if (configuration == nullptr)
      {
         Config config;
         if (config.loadConfigFromMemory(m_configuration, strlen(m_configuration), L"MethodConfiguration", nullptr, true, false))
         {
            configuration = config.createJson(L"MethodConfiguration");
         }
      }
   }
   json_object_set_new(json, "configuration", (configuration != nullptr) ? configuration : json_object());
   return json;
}

/**
 * TOTP authentication method
 */
class TOTPAuthMethod : public TwoFactorAuthenticationMethod
{
public:
   TOTPAuthMethod(const TCHAR* name, const TCHAR* description, char *configuration) : TwoFactorAuthenticationMethod(name, description, configuration)
   {
      m_isValid = true;
   }

   virtual const TCHAR *getDriverName() const override { return _T("TOTP"); }
   virtual TwoFactorAuthenticationToken *prepareChallenge(uint32_t userId) override;
   virtual bool validateResponse(TwoFactorAuthenticationToken* token, const TCHAR* response, uint32_t userId) override;
   virtual unique_ptr<StringMap> extractBindingConfiguration(const Config& binding) const override;
   virtual void updateBindingConfiguration(Config* binding, const StringMap& updates) const override;
};

/**
 * Preparing challenge for user with TOTP
 */
TwoFactorAuthenticationToken *TOTPAuthMethod::prepareChallenge(uint32_t userId)
{
   TwoFactorAuthenticationToken* token = nullptr;
   shared_ptr<Config> binding = GetUser2FAMethodBinding(userId, m_methodName);
   if (binding != nullptr)
   {
      BYTE secretBytes[TOTP_SECRET_LENGTH];
      bool newSecret;
      const TCHAR* secret = binding->getValue(_T("/MethodBinding/Secret"));
      if (binding->getValueAsBoolean(_T("/MethodBinding/Initialized"), false) && (secret != nullptr))
      {
         StrToBin(secret, secretBytes, TOTP_SECRET_LENGTH);
         newSecret = false;
      }
      else
      {
         RAND_bytes(secretBytes, TOTP_SECRET_LENGTH);
         newSecret = true;
      }
      TCHAR userName[MAX_USER_NAME];
      token = new TOTPToken(m_methodName, secretBytes, ResolveUserId(userId, userName, true), newSecret);
   }
   return token;
}

/**
 * Parse one-time code from user response. Response should contain exactly 6 decimal digits (leading and trailing spaces are ignored).
 * Returns code or -1 if response is not valid.
 */
static int32_t ParseOneTimeCode(const wchar_t *response)
{
   while(*response == L' ')
      response++;
   int32_t code = 0;
   int digits = 0;
   for(; (*response >= L'0') && (*response <= L'9'); response++, digits++)
   {
      if (digits == 6)
         return -1;
      code = code * 10 + (*response - L'0');
   }
   while(*response == L' ')
      response++;
   return ((digits == 6) && (*response == 0)) ? code : -1;
}

/**
 * Validate response from user
 */
bool TOTPAuthMethod::validateResponse(TwoFactorAuthenticationToken* token, const TCHAR* response, uint32_t userId)
{
   if (_tcscmp(token->getMethodName(), m_methodName))
      return false;

   int32_t code = ParseOneTimeCode(response);
   if (code < 0)
      return false;

   auto totpToken = static_cast<TOTPToken*>(token);
   time_t now = time(nullptr);
   for (uint64_t i = 0; i < 3; i++) // we will test current time factor, previous and next
   {
      uint64_t timeFactor = htonq(((now / _ULL(30)) + i) - _ULL(2));
      BYTE hash[SHA1_DIGEST_SIZE];
      uint32_t hashLen;
      HMAC(EVP_sha1(), totpToken->getSecret(), TOTP_SECRET_LENGTH, reinterpret_cast<const BYTE*>(&timeFactor), sizeof(uint64_t), hash, &hashLen);
      int offset = static_cast<int>(hash[SHA1_DIGEST_SIZE - 1] & 0x0F);
      uint32_t challenge;
      memcpy(&challenge, &hash[offset], sizeof(uint32_t));
      challenge = (ntohl(challenge) & 0x7FFFFFFF) % 1000000;
      if (challenge == static_cast<uint32_t>(code))
      {
         if (totpToken->isNewSecret())
         {
            shared_ptr<Config> binding = GetUser2FAMethodBinding(userId, m_methodName);
            if (binding != nullptr)
            {
               TCHAR secretText[256];
               BinToStr(totpToken->getSecret(), TOTP_SECRET_LENGTH, secretText);
               binding->setValue(_T("/MethodBinding/Secret"), secretText);
               binding->setValue(_T("/MethodBinding/Initialized"), 1);
               MarkUserDatabaseObjectAsModified(userId);
            }
         }
         return true;
      }
   }
   return false;
}

/**
 * Extract binding configuration
 */
unique_ptr<StringMap> TOTPAuthMethod::extractBindingConfiguration(const Config& binding) const
{
   auto configuration = make_unique<StringMap>();
   configuration->set(_T("Initialized"), BooleanToString(binding.getValueAsBoolean(_T("/MethodBinding/Initialized"), false)));
   return configuration;
}

/**
 * Update binding configuration
 */
void TOTPAuthMethod::updateBindingConfiguration(Config* binding, const StringMap& updates) const
{
   binding->setValue(_T("/MethodBinding/Initialized"), updates.getBoolean(_T("Initialized"), false) ? 1 : 0);
}

/**
 * Notification channel authentication class
 */
class MessageAuthMethod : public TwoFactorAuthenticationMethod
{
private:
   TCHAR m_channelName[MAX_OBJECT_NAME];

public:
   MessageAuthMethod(const TCHAR *name, const TCHAR *description, char *configuration);

   virtual const TCHAR *getDriverName() const override { return _T("Message"); }
   virtual TwoFactorAuthenticationToken* prepareChallenge(uint32_t userId) override;
   virtual bool validateResponse(TwoFactorAuthenticationToken* token, const TCHAR* response, uint32_t userId) override;
   virtual unique_ptr<StringMap> extractBindingConfiguration(const Config& binding) const override;
   virtual void updateBindingConfiguration(Config* binding, const StringMap& updates) const override;
};

/**
 * Notification channel authentication class constructor
 */
MessageAuthMethod::MessageAuthMethod(const TCHAR *name, const TCHAR *description, char *configuration) : TwoFactorAuthenticationMethod(name, description, configuration)
{
   m_channelName[0] = 0;

   Config parsedConfiguration;
   if (parsedConfiguration.loadConfigFromMemory(configuration, strlen(configuration), _T("MethodConfiguration"), nullptr, true, false))
   {
      const TCHAR *channelName = parsedConfiguration.getValue(_T("/MethodConfiguration/ChannelName"));
      if (channelName != nullptr)
      {
         _tcslcpy(m_channelName, channelName, MAX_OBJECT_NAME);
         m_isValid = true;
      }
      else
      {
         nxlog_write_tag(NXLOG_WARNING, DEBUG_TAG, _T("Missing channel name in configuration of 2FA method \"%s\""), name);
      }
   }
   else
   {
      nxlog_write_tag(NXLOG_WARNING, DEBUG_TAG, _T("Configuration parsing failed for two-factor authentication method \"%s\" (configuration: %hs)"), name, configuration);
   }
}

/**
 * Preparing challenge for user using notification channel
 */
TwoFactorAuthenticationToken* MessageAuthMethod::prepareChallenge(uint32_t userId)
{
   shared_ptr<Config> binding = GetUser2FAMethodBinding(userId, m_methodName);
   if (binding == nullptr)
      return nullptr;

   uint32_t challenge;
   GenerateRandomBytes(reinterpret_cast<BYTE*>(&challenge), sizeof(challenge));
   challenge = challenge % 1000000; // We will use 6 digits code

   // Code is sent as markdown code span, so that channels with markdown support show it as monospace text
   // (Telegram and other clients copy monospace text to clipboard on click). Channels without markdown
   // support will receive plain text rendition containing only the code itself.
   wchar_t challengeStr[16];
   nx_swprintf(challengeStr, 16, L"`%06u`", challenge);

   wchar_t userName[MAX_USER_NAME];
   wchar_t *recipient = MemCopyString(binding->getValue(L"/MethodBinding/Recipient", ResolveUserId(userId, userName, true)));
   const wchar_t *subject = binding->getValue(L"/MethodBinding/Subject", L"NetXMS two-factor authentication code");
   SendNotification(m_channelName, recipient, subject, challengeStr, 0, 0, uuid::NULL_UUID, nullptr, true);
   MemFree(recipient);

   return new MessageToken(m_methodName, challenge);
}

/**
 * Validate response from user
 */
bool MessageAuthMethod::validateResponse(TwoFactorAuthenticationToken *token, const TCHAR *response, uint32_t userId)
{
   if (_tcscmp(token->getMethodName(), m_methodName))
      return false;

   int32_t code = ParseOneTimeCode(response);
   return (code >= 0) && (static_cast<MessageToken*>(token)->getSecret() == static_cast<uint32_t>(code));
}

/**
 * Extract binding configuration
 */
unique_ptr<StringMap> MessageAuthMethod::extractBindingConfiguration(const Config& binding) const
{
   auto configuration = make_unique<StringMap>();
   configuration->set(_T("Recipient"), binding.getValue(_T("/MethodBinding/Recipient"), _T("")));
   configuration->set(_T("Subject"), binding.getValue(_T("/MethodBinding/Subject"), _T("")));
   return configuration;
}

/**
 * Update binding configuration
 */
void MessageAuthMethod::updateBindingConfiguration(Config* binding, const StringMap& updates) const
{
   binding->setValue(_T("/MethodBinding/Recipient"), CHECK_NULL_EX(updates.get(_T("Recipient"))));
   binding->setValue(_T("/MethodBinding/Subject"), CHECK_NULL_EX(updates.get(_T("Subject"))));
}

/**
 * Create new two-factor authentication driver instance based on configuration data
 */
static TwoFactorAuthenticationMethod *CreateAuthenticationMethod(const TCHAR *name, const TCHAR *driver, const TCHAR *description, char *configuration)
{
   TwoFactorAuthenticationMethod *method;
   if (!_tcscmp(driver, _T("TOTP")))
   {
      method = new TOTPAuthMethod(name, description, configuration);
   }
   else if (!_tcscmp(driver, _T("Message")))
   {
      method = new MessageAuthMethod(name, description, configuration);
   }
   else
   {
      nxlog_write_tag(NXLOG_WARNING, DEBUG_TAG, _T("Cannot find driver \"%s\" for two-factor authentication method \"%s\""), driver, name);
      MemFree(configuration);
      method = nullptr;
   }

   if ((method != nullptr) && !method->isValid())
   {
      nxlog_write_tag(NXLOG_WARNING, DEBUG_TAG, _T("Two-factor authentication method \"%s\" (driver = \"%s\") initialization failed"), name, driver);
   }

   return method;
}

/**
 * Load two-factor authentication methods from database
 */
void LoadTwoFactorAuthenticationMethods()
{
   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();

   int loaded = 0;
   int initialized = 0;
   DB_RESULT hResult = DBSelect(hdb, _T("SELECT name,driver,description,configuration FROM two_factor_auth_methods"));
   if (hResult != nullptr)
   {
      int count = DBGetNumRows(hResult);
      for (int i = 0; i < count; i++)
      {
         TCHAR name[MAX_OBJECT_NAME], driver[MAX_OBJECT_NAME], description[MAX_2FA_DESCRIPTION];
         DBGetField(hResult, i, 0, name, MAX_OBJECT_NAME);
         DBGetField(hResult, i, 1, driver, MAX_OBJECT_NAME);
         DBGetField(hResult, i, 2, description, MAX_2FA_DESCRIPTION);
         char *configuration = DBGetFieldUTF8(hResult, i, 3, nullptr, 0);  // Will be passed to method object or deallocated by CreateAuthenticationMethod
         TwoFactorAuthenticationMethod *am = CreateAuthenticationMethod(name, driver, description, configuration);
         if (am != nullptr)
         {
            s_authMethodListLock.lock();
            s_methods.set(name, am);
            s_authMethodListLock.unlock();
            loaded++;
            if (am->isValid())
            {
               initialized++;
               nxlog_debug_tag(DEBUG_TAG, 4, _T("Two-factor authentication method \"%s\" successfully loaded and initialized"), name);
            }
            else
            {
               nxlog_debug_tag(DEBUG_TAG, 4, _T("Two-factor authentication method \"%s\" loaded but failed initialization"), name);
            }
         }
      }
      DBFreeResult(hResult);
   }
   DBConnectionPoolReleaseConnection(hdb);
   nxlog_write_tag(NXLOG_INFO, DEBUG_TAG, _T("%d two-factor authentication methods loaded, %d successfully initialized"), loaded, initialized);
}

/**
 * Prepare 2FA challenge for user using selected method
 */
TwoFactorAuthenticationToken NXCORE_EXPORTABLE *Prepare2FAChallenge(const TCHAR *methodName, uint32_t userId)
{
   TwoFactorAuthenticationToken *token = nullptr;
   s_authMethodListLock.lock();
   TwoFactorAuthenticationMethod *am = s_methods.get(methodName);
   if ((am != nullptr) && am->isValid())
   {
      token = am->prepareChallenge(userId);
   }
   s_authMethodListLock.unlock();
   return token;
}

/**
 * Validate 2FA response
 */
bool NXCORE_EXPORTABLE Validate2FAResponse(TwoFactorAuthenticationToken *token, TCHAR *response, uint32_t userId, BYTE **trustedDeviceToken, size_t *trustedDeviceTokenSize)
{
   if (token == nullptr)
      return false;

   int32_t tokenTimeout = ConfigReadInt(L"Server.Security.2FA.TokenTimeout", 120);
   if ((tokenTimeout > 0) && (time(nullptr) - token->getCreationTime() > tokenTimeout))
   {
      nxlog_debug_tag(DEBUG_TAG, 4, L"Two-factor authentication response from user [%u] rejected (challenge expired)", userId);
      return false;
   }

   bool success = false;
   s_authMethodListLock.lock();
   TwoFactorAuthenticationMethod *am = s_methods.get(token->getMethodName());
   if ((am != nullptr) && am->isValid())
   {
      success = am->validateResponse(token, response, userId);
   }
   s_authMethodListLock.unlock();

   if (success && (trustedDeviceToken != nullptr) && (ConfigReadInt(L"Server.Security.2FA.TrustedDeviceTTL", 0) > 0))
   {
      BYTE rawToken[TRUSTED_DEVICE_TOKEN_SIZE];
      GenerateRandomBytes(rawToken, TRUSTED_DEVICE_TOKEN_SIZE);

      BYTE tokenHash[SHA256_DIGEST_SIZE];
      CalculateSHA256Hash(rawToken, TRUSTED_DEVICE_TOKEN_SIZE, tokenHash);

      TCHAR tokenHashHex[SHA256_DIGEST_SIZE * 2 + 1];
      BinToStr(tokenHash, SHA256_DIGEST_SIZE, tokenHashHex);

      uint32_t id = CreateUniqueId(IDG_TRUSTED_DEVICE);
      DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
      DB_STATEMENT hStmt = DBPrepare(hdb, _T("INSERT INTO trusted_devices (id,user_id,token_hash,creation_time) VALUES (?,?,?,?)"));
      if (hStmt != nullptr)
      {
         DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, id);
         DBBind(hStmt, 2, DB_SQLTYPE_INTEGER, userId);
         DBBind(hStmt, 3, DB_SQLTYPE_VARCHAR, tokenHashHex, DB_BIND_STATIC);
         DBBind(hStmt, 4, DB_SQLTYPE_INTEGER, static_cast<uint32_t>(time(nullptr)));
         if (DBExecute(hStmt))
         {
            *trustedDeviceToken = MemCopyBlock(rawToken, TRUSTED_DEVICE_TOKEN_SIZE);
            *trustedDeviceTokenSize = TRUSTED_DEVICE_TOKEN_SIZE;
            nxlog_debug_tag(DEBUG_TAG, 5, _T("Trusted device token created for user %u (id=%u)"), userId, id);
         }
         DBFreeStatement(hStmt);
      }
      DBConnectionPoolReleaseConnection(hdb);
   }
   return success;
}

/**
 * Validate trusted device token
 */
bool NXCORE_EXPORTABLE Validate2FATrustedDeviceToken(const BYTE *token, size_t size, uint32_t userId)
{
   if ((token == nullptr) || (size != TRUSTED_DEVICE_TOKEN_SIZE))
      return false;

   // Trusted devices are disabled when TTL is 0 (or negative)
   int32_t trustedDeviceTTL = ConfigReadInt(L"Server.Security.2FA.TrustedDeviceTTL", 0);
   if (trustedDeviceTTL <= 0)
      return false;

   BYTE tokenHash[SHA256_DIGEST_SIZE];
   CalculateSHA256Hash(token, TRUSTED_DEVICE_TOKEN_SIZE, tokenHash);

   TCHAR tokenHashHex[SHA256_DIGEST_SIZE * 2 + 1];
   BinToStr(tokenHash, SHA256_DIGEST_SIZE, tokenHashHex);

   bool valid = false;
   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
   DB_STATEMENT hStmt = DBPrepare(hdb, _T("SELECT id,creation_time FROM trusted_devices WHERE token_hash=? AND user_id=?"));
   if (hStmt != nullptr)
   {
      DBBind(hStmt, 1, DB_SQLTYPE_VARCHAR, tokenHashHex, DB_BIND_STATIC);
      DBBind(hStmt, 2, DB_SQLTYPE_INTEGER, userId);
      DB_RESULT hResult = DBSelectPrepared(hStmt);
      if (hResult != nullptr)
      {
         if (DBGetNumRows(hResult) > 0)
         {
            uint32_t recordId = DBGetFieldULong(hResult, 0, 0);
            uint32_t creationTime = DBGetFieldULong(hResult, 0, 1);
            if (static_cast<int64_t>(creationTime) + trustedDeviceTTL >= static_cast<int64_t>(time(nullptr)))
            {
               valid = true;
               nxlog_debug_tag(DEBUG_TAG, 5, _T("Trusted device token validated for user %u (id=%u)"), userId, recordId);
            }
            else
            {
               nxlog_debug_tag(DEBUG_TAG, 5, _T("Trusted device token expired for user %u (id=%u), deleting"), userId, recordId);
               DB_STATEMENT hDeleteStmt = DBPrepare(hdb, _T("DELETE FROM trusted_devices WHERE id=?"));
               if (hDeleteStmt != nullptr)
               {
                  DBBind(hDeleteStmt, 1, DB_SQLTYPE_INTEGER, recordId);
                  DBExecute(hDeleteStmt);
                  DBFreeStatement(hDeleteStmt);
               }
            }
         }
         DBFreeResult(hResult);
      }
      DBFreeStatement(hStmt);
   }
   DBConnectionPoolReleaseConnection(hdb);
   return valid;
}

/**
 * Revoke all trusted devices for a user
 */
void NXCORE_EXPORTABLE RevokeTrustedDevices(uint32_t userId)
{
   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
   DB_STATEMENT hStmt = DBPrepare(hdb, _T("DELETE FROM trusted_devices WHERE user_id=?"));
   if (hStmt != nullptr)
   {
      DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, userId);
      DBExecute(hStmt);
      DBFreeStatement(hStmt);
   }
   DBConnectionPoolReleaseConnection(hdb);
   nxlog_debug_tag(DEBUG_TAG, 4, _T("All trusted device tokens revoked for user %u"), userId);
}

/**
 * Cleanup expired trusted device tokens
 */
void CleanupExpiredTrustedDevices(DB_HANDLE hdb)
{
   int32_t trustedDeviceTTL = ConfigReadInt(L"Server.Security.2FA.TrustedDeviceTTL", 0);
   if (trustedDeviceTTL <= 0)
   {
      // Trusted devices are disabled, none of the stored tokens can be used. A parsed TTL of 0 purges them;
      // a negative value does not, so that a mistyped setting does not revoke every user's trusted devices.
      if (trustedDeviceTTL == 0)
         DBQuery(hdb, L"DELETE FROM trusted_devices");
      return;
   }

   int64_t cutoff = static_cast<int64_t>(time(nullptr)) - trustedDeviceTTL;
   if (cutoff <= 0)
      return;

   DB_STATEMENT hStmt = DBPrepare(hdb, L"DELETE FROM trusted_devices WHERE creation_time<?");
   if (hStmt != nullptr)
   {
      DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, static_cast<uint32_t>(cutoff));
      DBExecute(hStmt);
      DBFreeStatement(hStmt);
   }
}

/**
 * Fills message with 2FA methods list
 */
void Get2FAMethods(NXCPMessage *msg)
{
   uint32_t fieldId = VID_2FA_METHOD_LIST_BASE;
   s_authMethodListLock.lock();
   s_methods.forEach(
      [msg, &fieldId](const TCHAR *name, const TwoFactorAuthenticationMethod *method) -> EnumerationCallbackResult
      {
         msg->setField(fieldId++, name);
         msg->setField(fieldId++, method->getDescription());
         msg->setField(fieldId++, method->getDriverName());
         msg->setFieldFromUtf8String(fieldId++, method->getConfiguration());
         msg->setField(fieldId++, method->isValid());
         fieldId += 5;
         return _CONTINUE;
      });
   msg->setField(VID_2FA_METHOD_COUNT, s_methods.size());
   s_authMethodListLock.unlock();
}

/**
 * Updates or creates new authentication method
 */
uint32_t Modify2FAMethod(const wchar_t *name, const wchar_t *driver, const wchar_t *description, char *configuration)
{
   uint32_t rcc;
   TwoFactorAuthenticationMethod *am = CreateAuthenticationMethod(name, driver, description, configuration);
   if (am != nullptr)
   {
      if (am->saveToDatabase())
      {
         s_authMethodListLock.lock();
         s_methods.set(name, am);
         s_authMethodListLock.unlock();
         nxlog_debug_tag(DEBUG_TAG, 4, _T("Two-factor authentication method \"%s\" successfully registered"), name);
         rcc = RCC_SUCCESS;
         NotifyClientSessions(NX_NOTIFY_2FA_METHOD_CHANGED, 0);
      }
      else
      {
         rcc = RCC_DB_FAILURE;
         delete am;
      }
   }
   else
   {
      rcc = RCC_NO_SUCH_2FA_DRIVER;
   }
   return rcc;
}

/**
 * Rename 2FA method
 */
uint32_t Rename2FAMethod(const wchar_t *oldName, const wchar_t *newName)
{
   return RCC_NOT_IMPLEMENTED;
}

/**
 * Deletes 2FA method
 */
uint32_t Delete2FAMethod(const wchar_t *name)
{
   uint32_t rcc = RCC_DB_FAILURE;
   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
   DB_STATEMENT hStmt = DBPrepare(hdb, _T("DELETE FROM two_factor_auth_methods WHERE name=?"));
   if (hStmt != nullptr)
   {
      DBBind(hStmt, 1, DB_SQLTYPE_VARCHAR, name, DB_BIND_STATIC);
      if (DBExecute(hStmt))
      {
         s_authMethodListLock.lock();
         s_methods.remove(name);
         s_authMethodListLock.unlock();
         rcc = RCC_SUCCESS;
         NotifyClientSessions(NX_NOTIFY_2FA_METHOD_CHANGED, 0);
      }
      DBFreeStatement(hStmt);
   }
   DBConnectionPoolReleaseConnection(hdb);
   return rcc;
}

/**
 * Check if 2FA method with given name exists
 */
bool Is2FAMethodExists(const wchar_t *name)
{
   s_authMethodListLock.lock();
   bool result = s_methods.contains(name);
   s_authMethodListLock.unlock();
   return result;
}

/**
 * Extract 2FA method binding configuration prepared for sending to client
 */
unique_ptr<StringMap> Extract2FAMethodBindingConfiguration(const wchar_t *methodName, const Config& binding)
{
   unique_ptr<StringMap> configuration;
   s_authMethodListLock.lock();
   TwoFactorAuthenticationMethod *am = s_methods.get(methodName);
   if (am != nullptr)
   {
      configuration = am->extractBindingConfiguration(binding);
   }
   s_authMethodListLock.unlock();
   return configuration;
}

/**
 * Update 2FA method binding configuration
 */
bool Update2FAMethodBindingConfiguration(const wchar_t *methodName, Config *binding, const StringMap& updates)
{
   s_authMethodListLock.lock();
   TwoFactorAuthenticationMethod *am = s_methods.get(methodName);
   if (am != nullptr)
   {
      am->updateBindingConfiguration(binding, updates);
   }
   s_authMethodListLock.unlock();
   return am != nullptr;
}

/**
 * Fills message with 2FA driver list
 */
void Get2FADrivers(NXCPMessage *msg)
{
   // Currently driver list is hard-coded
   uint32_t fieldId = VID_ELEMENT_LIST_BASE;
   msg->setField(fieldId++, _T("TOTP"));
   msg->setField(fieldId++, _T("Message"));
   msg->setField(VID_DRIVER_COUNT, 2);
}

/**
 * Get 2FA drivers as JSON array
 */
json_t NXCORE_EXPORTABLE *Get2FADriversAsJson()
{
   json_t *drivers = json_array();
   json_array_append_new(drivers, json_string("TOTP"));
   json_array_append_new(drivers, json_string("Message"));
   return drivers;
}

/**
 * Get all 2FA methods as JSON array
 */
json_t NXCORE_EXPORTABLE *Get2FAMethodsAsJson()
{
   json_t *methods = json_array();
   s_authMethodListLock.lock();
   s_methods.forEach(
      [methods](const TCHAR *name, const TwoFactorAuthenticationMethod *method) -> EnumerationCallbackResult
      {
         json_array_append_new(methods, method->toJson());
         return _CONTINUE;
      });
   s_authMethodListLock.unlock();
   return methods;
}

/**
 * Get single 2FA method as JSON object (returns nullptr if not found)
 */
json_t NXCORE_EXPORTABLE *Get2FAMethodAsJson(const wchar_t *name)
{
   json_t *json = nullptr;
   s_authMethodListLock.lock();
   TwoFactorAuthenticationMethod *method = s_methods.get(name);
   if (method != nullptr)
   {
      json = method->toJson();
   }
   s_authMethodListLock.unlock();
   return json;
}
