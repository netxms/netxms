/*
** NetXMS - Network Management System
** Copyright (C) 2003-2026 Victor Kirhenshtein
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
** File: userdb_objects.cpp
**/

#include "nxcore.h"
#include <nxcore_2fa.h>
#include <nms_users.h>
#if BUNDLED_LIBARGON2
#include <argon2/argon2.h>
#else
#include <argon2.h>
#endif
#include <openssl/crypto.h>

#define DEBUG_TAG _T("userdb")

bool CheckUserMembershipInternal(uint32_t userId, uint32_t groupId, GroupSearchPath *searchPath);

/**
 * User flag to JSON field name mapping
 */
static FlagNameMapping s_userFlagMapping[] =
{
   { UF_DISABLED, "disabled" },
   { UF_CHANGE_PASSWORD, "changePassword" },
   { UF_CANNOT_CHANGE_PASSWORD, "cannotChangePassword" },
   { UF_INTRUDER_LOCKOUT, "intruderLockout" },
   { UF_PASSWORD_NEVER_EXPIRES, "passwordNeverExpires" },
   { UF_LDAP_USER, "ldapUser" },
   { UF_SYNC_EXCEPTION, "syncException" },
   { UF_CLOSE_OTHER_SESSIONS, "closeOtherSessions" },
   { UF_TOKEN_AUTH_ONLY, "tokenAuthOnly" },
   { UF_2FA_EXEMPT, "twoFAExempt" },
   { UF_2FA_ENFORCE, "twoFAEnforce" },
   { UF_SERVICE_ACCOUNT, "serviceAccount" },
   { 0, nullptr }
};

/**
 * Compare user IDs (for qsort)
 */
static int CompareUserId(const void *e1, const void *e2)
{
   uint32_t id1 = *static_cast<const uint32_t*>(e1);
   uint32_t id2 = *static_cast<const uint32_t*>(e2);
   return (id1 < id2) ? -1 : ((id1 > id2) ? 1 : 0);
}

/**
 * Find user ID in sorted group member list. Returns pointer to list element or nullptr if not found.
 */
static uint32_t *FindMember(const IntegerArray<uint32_t>& members, uint32_t userId)
{
   if (members.isEmpty())
      return nullptr;   // bsearch() must not be called with null array pointer
   return static_cast<uint32_t*>(bsearch(&userId, members.getBuffer(), members.size(), sizeof(uint32_t), CompareUserId));
}

/**
 * Read Argon2id cost parameters from configuration, clamped to sane minimums
 */
static void ReadArgon2Costs(uint32_t *tCost, uint32_t *mCost, uint32_t *parallelism)
{
   int32_t t = ConfigReadInt(L"Server.Security.PasswordHash.TimeCost", 3);
   int32_t m = ConfigReadInt(L"Server.Security.PasswordHash.MemoryCostKB", 65536);
   int32_t p = ConfigReadInt(L"Server.Security.PasswordHash.Parallelism", 1);
   *tCost = (t < 1) ? 1 : static_cast<uint32_t>(t);
   *mCost = (m < 8) ? 8 : static_cast<uint32_t>(m);
   *parallelism = (p < 1) ? 1 : static_cast<uint32_t>(p);
}

/**
 * Determine if an Argon2id encoded record was hashed with weaker parameters than current configuration
 */
static bool Argon2NeedsRehash(const char *encoded)
{
   uint32_t m, t, p;
   if (sscanf(encoded, "$argon2id$v=%*u$m=%u,t=%u,p=%u$", &m, &t, &p) != 3)
      return true;
   uint32_t targetT, targetM, targetP;
   ReadArgon2Costs(&targetT, &targetM, &targetP);
   return (m < targetM) || (t < targetT) || (p != targetP);
}

/**
 * Generate hash for password
 */
static void CalculatePasswordHash(const char *password, PasswordHashType type, PasswordHash *ph, const BYTE *salt = nullptr)
{
   BYTE buffer[1024];

   memset(ph, 0, sizeof(PasswordHash));
   ph->hashType = type;
   switch(type)
   {
      case PWD_HASH_SHA1:
      	CalculateSHA1Hash(password, strlen(password), ph->hash);
         break;
      case PWD_HASH_SHA256:
         if (salt != nullptr)
            memcpy(buffer, salt, PASSWORD_SALT_LENGTH);
         else
            GenerateRandomBytes(buffer, PASSWORD_SALT_LENGTH);
         strcpy(reinterpret_cast<char*>(&buffer[PASSWORD_SALT_LENGTH]), password);
         CalculateSHA256Hash(buffer, strlen(password) + PASSWORD_SALT_LENGTH, ph->hash);
         memcpy(ph->salt, buffer, PASSWORD_SALT_LENGTH);
         break;
      case PWD_HASH_ARGON2ID:
      {
         BYTE argonSalt[ARGON2_SALT_LENGTH];
         GenerateRandomBytes(argonSalt, ARGON2_SALT_LENGTH);
         uint32_t tCost, mCost, parallelism;
         ReadArgon2Costs(&tCost, &mCost, &parallelism);
         int rc = argon2id_hash_encoded(tCost, mCost, parallelism,
            password, strlen(password),
            argonSalt, ARGON2_SALT_LENGTH,
            32 /* raw hash length */,
            ph->encoded, ARGON2_ENCODED_LENGTH);
         if (rc != ARGON2_OK)
         {
            nxlog_write_tag(NXLOG_ERROR, DEBUG_TAG, L"argon2id_hash_encoded failed: %hs", argon2_error_message(rc));
            ph->hashType = PWD_HASH_DISABLED;
            ph->encoded[0] = 0;
         }
         break;
      }
      default:
         break;
   }
}

/*****************************************************************************
 **  UserDatabaseObject
 ****************************************************************************/

/**
 * Constructor for generic user database object - create from database
 * Expects fields in the following order:
 *    id,name,system_access,flags,description,guid,ldap_dn,ui_access_rules
 */
UserDatabaseObject::UserDatabaseObject(DB_HANDLE hdb, DB_RESULT hResult, int row)
{
	m_id = DBGetFieldULong(hResult, row, 0);
	DBGetField(hResult, row, 1, m_name, MAX_USER_NAME);
	m_systemRights = DBGetFieldUInt64(hResult, row, 2);
	m_flags = DBGetFieldULong(hResult, row, 3);
	DBGetField(hResult, row, 4, m_description, MAX_USER_DESCR);
	m_guid = DBGetFieldGUID(hResult, row, 5);
	m_ldapDn = DBGetField(hResult, row, 6, nullptr, 0);
	m_ldapId = DBGetField(hResult, row, 7, nullptr, 0);
	m_created = static_cast<time_t>(DBGetFieldInt64(hResult, row, 8));
	m_uiAccessRules = DBGetField(hResult, row, 9, nullptr, 0);
}

/**
 * Default constructor for generic object
 */
UserDatabaseObject::UserDatabaseObject()
{
   m_id = 0;
   m_guid = uuid::generate();
   m_name[0] = 0;
   m_ldapDn = nullptr;
   m_ldapId = nullptr;
	m_systemRights = 0;
   m_uiAccessRules = nullptr;
	m_description[0] = 0;
	m_flags = 0;
	m_created = time(nullptr);
}

/**
 * Constructor for generic object - create new object with given id and name
 */
UserDatabaseObject::UserDatabaseObject(uint32_t id, const TCHAR *name)
{
	m_id = id;
   m_guid = uuid::generate();
	_tcslcpy(m_name, name, MAX_USER_NAME);
	m_systemRights = 0;
	m_uiAccessRules = nullptr;
	m_description[0] = 0;
	m_flags = UF_MODIFIED;
	m_ldapDn = nullptr;
	m_ldapId = nullptr;
   m_created = time(nullptr);
}

/**
 * Copy constructor for generic object
 */
UserDatabaseObject::UserDatabaseObject(const UserDatabaseObject *src)
{
   m_id = src->m_id;
   m_guid = src->m_guid;
   _tcslcpy(m_name, src->m_name, MAX_USER_NAME);
   m_systemRights = src->m_systemRights;
   m_uiAccessRules = MemCopyString(src->m_uiAccessRules);
   _tcslcpy(m_description, src->m_description, MAX_USER_DESCR);
   m_flags = src->m_flags;
   m_attributes.addAll(&src->m_attributes);
   m_ldapDn = MemCopyString(src->m_ldapDn);
   m_ldapId = MemCopyString(src->m_ldapId);
   m_created = src->m_created;
}

/**
 * Destructor for generic user database object
 */
UserDatabaseObject::~UserDatabaseObject()
{
   MemFree(m_uiAccessRules);
   MemFree(m_ldapDn);
   MemFree(m_ldapId);
}

/**
 * Save object to database
 */
bool UserDatabaseObject::saveToDatabase(DB_HANDLE hdb)
{
	return false;
}

/**
 * Delete object from database
 */
bool UserDatabaseObject::deleteFromDatabase(DB_HANDLE hdb)
{
	return false;
}

/**
 * Fill NXCP message with object data
 */
void UserDatabaseObject::fillMessage(NXCPMessage *msg)
{
   msg->setField(VID_USER_ID, m_id);
   msg->setField(VID_USER_NAME, m_name);
   msg->setField(VID_USER_FLAGS, static_cast<uint16_t>(m_flags));
   msg->setField(VID_USER_SYS_RIGHTS, m_systemRights);
   msg->setField(VID_UI_ACCESS_RULES, m_uiAccessRules);
   msg->setField(VID_USER_DESCRIPTION, m_description);
   msg->setField(VID_GUID, m_guid);
   msg->setField(VID_LDAP_DN, m_ldapDn);
   msg->setField(VID_LDAP_ID, m_ldapId);
   msg->setFieldFromTime(VID_CREATION_TIME, m_created);
   m_attributes.fillMessage(msg, VID_CUSTOM_ATTRIBUTES_BASE, VID_NUM_CUSTOM_ATTRIBUTES);
}

/**
 * Fill NXCP message with directory subset of object data (for sessions without user management rights)
 */
void UserDatabaseObject::fillDirectoryMessage(NXCPMessage *msg)
{
   msg->setField(VID_USER_ID, m_id);
   msg->setField(VID_USER_NAME, m_name);
   msg->setField(VID_USER_FLAGS, static_cast<uint16_t>(m_flags & (UF_DISABLED | UF_DELETED)));
   msg->setField(VID_GUID, m_guid);
}

/**
 * Modify object from NXCP message
 */
uint32_t UserDatabaseObject::modifyFromMessage(const NXCPMessage& msg, bool *membershipChanged)
{
	uint32_t fields = msg.getFieldAsUInt32(VID_FIELDS);
	nxlog_debug_tag(DEBUG_TAG, 5, _T("UserDatabaseObject::modifyFromMessage(): id=%d fields=%08X"), m_id, fields);

	if (fields & USER_MODIFY_DESCRIPTION)
	   msg.getFieldAsString(VID_USER_DESCRIPTION, m_description, MAX_USER_DESCR);
	if (fields & USER_MODIFY_LOGIN_NAME)
	   msg.getFieldAsString(VID_USER_NAME, m_name, MAX_USER_NAME);

	// Update custom attributes only if VID_NUM_CUSTOM_ATTRIBUTES exist -
	// older client versions may not be aware of custom attributes
	if ((fields & USER_MODIFY_CUSTOM_ATTRIBUTES) || msg.isFieldExist(VID_NUM_CUSTOM_ATTRIBUTES))
	{
		uint32_t count = msg.getFieldAsUInt32(VID_NUM_CUSTOM_ATTRIBUTES);
		m_attributes.clear();
		for(uint32_t i = 0, fieldId = VID_CUSTOM_ATTRIBUTES_BASE; i < count; i++)
		{
		   wchar_t *name = msg.getFieldAsString(fieldId++);
		   wchar_t *value = msg.getFieldAsString(fieldId++);
			m_attributes.setPreallocated((name != nullptr) ? name : MemCopyString(L""), (value != nullptr) ? value : MemCopyString(L""));
		}
	}

	if ((m_id != 0) && (fields & USER_MODIFY_ACCESS_RIGHTS))
		m_systemRights = msg.getFieldAsUInt64(VID_USER_SYS_RIGHTS);

   if (fields & USER_MODIFY_UI_ACCESS_RULES)
   {
      MemFree(m_uiAccessRules);
      m_uiAccessRules = msg.getFieldAsString(VID_UI_ACCESS_RULES);
   }

	if (fields & USER_MODIFY_FLAGS)
	{
      bool wasDisabled = isDisabled();
      uint32_t flags = msg.getFieldAsUInt16(VID_USER_FLAGS);
		// Modify only specific flags from message
		// Ignore all but DISABLED and CHANGE_PASSWORD flags for superuser and all but CHANGE_PASSWORD and CLOSE_OTHER_SESSIONS flags for "everyone" group
		m_flags &= ~(UF_DISABLED | UF_CHANGE_PASSWORD | UF_CANNOT_CHANGE_PASSWORD | UF_CLOSE_OTHER_SESSIONS | UF_TOKEN_AUTH_ONLY | UF_2FA_EXEMPT | UF_2FA_ENFORCE | UF_SERVICE_ACCOUNT);
		if (m_id == 0)
			m_flags |= flags & (UF_DISABLED | UF_CHANGE_PASSWORD);
		else if (m_id == GROUP_EVERYONE)
         m_flags |= flags & (UF_CHANGE_PASSWORD | UF_CLOSE_OTHER_SESSIONS);
		else
			m_flags |= flags & (UF_DISABLED | UF_CHANGE_PASSWORD | UF_CANNOT_CHANGE_PASSWORD | UF_CLOSE_OTHER_SESSIONS | UF_TOKEN_AUTH_ONLY | UF_2FA_EXEMPT | UF_2FA_ENFORCE | UF_SERVICE_ACCOUNT);
      if (isGroup() && (wasDisabled != isDisabled()))
         *membershipChanged = true;
	}

	m_flags |= UF_MODIFIED;
	return RCC_SUCCESS;
}

/**
 * Modify object from JSON (only updates fields that are present in JSON)
 */
uint32_t UserDatabaseObject::modifyFromJson(const json_t *json, bool *membershipChanged)
{
   const char *name = json_object_get_string_utf8(const_cast<json_t*>(json), "name", nullptr);
   if (name != nullptr)
      utf8_to_wchar(name, -1, m_name, MAX_USER_NAME);

   const char *description = json_object_get_string_utf8(const_cast<json_t*>(json), "description", nullptr);
   if (description != nullptr)
      utf8_to_wchar(description, -1, m_description, MAX_USER_DESCR);

   if ((m_id != 0) && (json_object_get(const_cast<json_t*>(json), "systemRights") != nullptr))
      m_systemRights = static_cast<uint64_t>(json_object_get_int64(const_cast<json_t*>(json), "systemRights", m_systemRights));

   const char *uiAccessRules = json_object_get_string_utf8(const_cast<json_t*>(json), "uiAccessRules", nullptr);
   if (uiAccessRules != nullptr)
   {
      MemFree(m_uiAccessRules);
      m_uiAccessRules = WideStringFromUTF8String(uiAccessRules);
   }

   json_t *jsonFlags = json_object_get(const_cast<json_t*>(json), "flags");
   if (json_is_object(jsonFlags))
   {
      bool wasDisabled = isDisabled();
      uint32_t flags = static_cast<uint32_t>(json_object_update_flags(jsonFlags, m_flags, s_userFlagMapping));
      // Apply only specific flags from JSON; ignore all but DISABLED and CHANGE_PASSWORD for superuser and all but CHANGE_PASSWORD and CLOSE_OTHER_SESSIONS for "everyone" group
      m_flags &= ~(UF_DISABLED | UF_CHANGE_PASSWORD | UF_CANNOT_CHANGE_PASSWORD | UF_CLOSE_OTHER_SESSIONS | UF_TOKEN_AUTH_ONLY | UF_2FA_EXEMPT | UF_2FA_ENFORCE | UF_SERVICE_ACCOUNT);
      if (m_id == 0)
         m_flags |= flags & (UF_DISABLED | UF_CHANGE_PASSWORD);
      else if (m_id == GROUP_EVERYONE)
         m_flags |= flags & (UF_CHANGE_PASSWORD | UF_CLOSE_OTHER_SESSIONS);
      else
         m_flags |= flags & (UF_DISABLED | UF_CHANGE_PASSWORD | UF_CANNOT_CHANGE_PASSWORD | UF_CLOSE_OTHER_SESSIONS | UF_TOKEN_AUTH_ONLY | UF_2FA_EXEMPT | UF_2FA_ENFORCE | UF_SERVICE_ACCOUNT);
      if (isGroup() && (wasDisabled != isDisabled()))
         *membershipChanged = true;
   }

   json_t *attributes = json_object_get(const_cast<json_t*>(json), "attributes");
   if ((attributes != nullptr) && json_is_object(attributes))
   {
      m_attributes.clear();
      const char *key;
      json_t *val;
      json_object_foreach(attributes, key, val)
      {
         if (json_is_null(val))
            continue;   // Explicit null leaves attribute unset
         m_attributes.setPreallocated(WideStringFromUTF8String(key), json_is_string(val) ? WideStringFromUTF8String(json_string_value(val)) : MemCopyString(L""));
      }
   }

   m_flags |= UF_MODIFIED;
   return RCC_SUCCESS;
}

/**
 * Detach user from LDAP user
 */
void UserDatabaseObject::detachLdapUser()
{
   m_flags &= ~UF_LDAP_USER;
   setDN(nullptr);
	m_flags |= UF_MODIFIED;
}

/**
 * Load custom attributes from database
 */
bool UserDatabaseObject::loadCustomAttributes(DB_HANDLE hdb)
{
	bool success = false;
	DB_RESULT hResult = ExecuteSelectOnObject(hdb, m_id, _T("SELECT attr_name,attr_value FROM userdb_custom_attributes WHERE object_id={id}"));
	if (hResult != nullptr)
	{
		int count = DBGetNumRows(hResult);
		for(int i = 0; i < count; i++)
		{
			TCHAR *attrName = DBGetField(hResult, i, 0, nullptr, 0);
			if (attrName == nullptr)
				attrName = MemCopyString(_T(""));

			TCHAR *attrValue = DBGetField(hResult, i, 1, nullptr, 0);
			if (attrValue == nullptr)
				attrValue = MemCopyString(_T(""));

			m_attributes.setPreallocated(attrName, attrValue);
		}
		DBFreeResult(hResult);
		success = true;
	}
	return success;
}

/**
 * Callback for saving custom attribute in database
 */
static EnumerationCallbackResult SaveAttributeCallback(const TCHAR *key, const void *value, void *data)
{
   DB_STATEMENT hStmt = (DB_STATEMENT)data;
   DBBind(hStmt, 2, DB_SQLTYPE_VARCHAR, key, DB_BIND_STATIC);
   DBBind(hStmt, 3, DB_SQLTYPE_VARCHAR, (const TCHAR *)value, DB_BIND_STATIC);
   return DBExecute(hStmt) ? _CONTINUE : _STOP;
}

/**
 * Save custom attributes to database
 */
bool UserDatabaseObject::saveCustomAttributes(DB_HANDLE hdb)
{
	bool success = ExecuteQueryOnObject(hdb, m_id, _T("DELETE FROM userdb_custom_attributes WHERE object_id=?"));
	if (success && !m_attributes.isEmpty())
   {
      DB_STATEMENT hStmt = DBPrepare(hdb, _T("INSERT INTO userdb_custom_attributes (object_id,attr_name,attr_value) VALUES (?,?,?)"), m_attributes.size() > 1);
      if (hStmt != nullptr)
      {
         DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, m_id);
         success = (m_attributes.forEach(SaveAttributeCallback, hStmt) == _CONTINUE);
         DBFreeStatement(hStmt);
      }
   }
	return success;
}

/**
 * Get custom attribute as 32 bit unsigned integer
 */
uint32_t UserDatabaseObject::getAttributeAsUInt32(const TCHAR *name) const
{
	const TCHAR *value = getAttribute(name);
	return (value != nullptr) ? _tcstoul(value, nullptr, 0) : 0;
}

/**
 * Set description
 */
bool UserDatabaseObject::setDescription(const TCHAR *description)
{
   if (wcsncmp(m_description, CHECK_NULL_EX(description), MAX_USER_DESCR - 1))
   {
      _tcslcpy(m_description, CHECK_NULL_EX(description), MAX_USER_DESCR);
      m_flags |= UF_MODIFIED;
      return true;
   }
   return false;
}

/**
 * Set name
 */
bool UserDatabaseObject::setName(const TCHAR *name)
{
   if (wcsncmp(m_name, CHECK_NULL_EX(name), MAX_USER_NAME - 1))
   {
      _tcslcpy(m_name, CHECK_NULL_EX(name), MAX_USER_NAME);
      m_flags |= UF_MODIFIED;
      return true;
   }
   return false;
}

/**
 * Set object's DN
 */
void UserDatabaseObject::setDN(const TCHAR *dn)
{
   if ((dn == nullptr) || ((m_ldapDn != nullptr) && !_tcscmp(m_ldapDn, dn)))
      return;
   MemFree(m_ldapDn);
   m_ldapDn = MemCopyString(dn);
   m_flags |= UF_MODIFIED;
}

/**
 * Set object's LDAP ID
 */
void UserDatabaseObject::setLdapId(const TCHAR *id)
{
   if ((m_ldapId != nullptr) && !_tcscmp(m_ldapId, id))
      return;
   MemFree(m_ldapId);
   m_ldapId = MemCopyString(id);
   m_flags |= UF_MODIFIED;
}

/**
 * Remove LDAP synchronization exception
 */
bool UserDatabaseObject::removeSyncException()
{
   if ((m_flags & UF_SYNC_EXCEPTION)> 0)
   {
      m_flags &= ~UF_SYNC_EXCEPTION;
      m_flags |= UF_MODIFIED;
      return true;
   }
   return false;
}

/**
 * Enable user account
 */
void UserDatabaseObject::enable()
{
	m_flags &= ~(UF_DISABLED);
	m_flags |= UF_MODIFIED;
   SendUserDBUpdate(USER_DB_MODIFY, m_id, this);
}

/**
 * Disable user account
 */
void UserDatabaseObject::disable()
{
   m_flags |= UF_DISABLED | UF_MODIFIED;
   SendUserDBUpdate(USER_DB_MODIFY, m_id, this);
}

/**
 * Serialize object to JSON
 */
json_t *UserDatabaseObject::toJson() const
{
   json_t *root = json_object();
   json_object_set_new(root, "id", json_integer(m_id));
   json_object_set_new(root, "guid", m_guid.toJson());
   json_object_set_new(root, "name", json_string_t(m_name));
   json_object_set_new(root, "description", json_string_t(m_description));
   json_object_set_new(root, "systemRights", json_integer(m_systemRights));
   json_object_set_new(root, "uiAccessRules", json_string_t(m_uiAccessRules));
   json_object_set_new(root, "flags", json_boolean_object(m_flags, s_userFlagMapping));
   json_object_set_new(root, "attributes", m_attributes.toJson());
   json_object_set_new(root, "ldapDn", json_string_t(m_ldapDn));
   json_object_set_new(root, "ldapId", json_string_t(m_ldapId));
   json_object_set_new(root, "created", json_integer(m_created));
   return root;
}

/**
 * Get custom attribute as NXSL value
 */
NXSL_Value *UserDatabaseObject::getCustomAttributeForNXSL(NXSL_VM *vm, const TCHAR *name) const
{
   NXSL_Value *value = nullptr;
   const TCHAR *av = m_attributes.get(name);
   if (av != nullptr)
      value = vm->createValue(av);
   return value;
}

/**
 * Create NXSL object
 */
NXSL_Value *UserDatabaseObject::createNXSLObject(NXSL_VM *vm)
{
   return vm->createValue(vm->createObject(&g_nxslUserDBObjectClass, this));
}

/*****************************************************************************
 **  User
 ****************************************************************************/

/**
 * Constructor for user object - create from database
 * Expects fields in the following order:
 *    id,name,system_access,flags,description,guid,ldap_dn,ui_access_rules,password,full_name,
 *    grace_logins,auth_method,cert_mapping_method,cert_mapping_data,
 *    auth_failures,last_passwd_change,min_passwd_length,disabled_until,
 *    last_login,email,phone_number,tfa_grace_logins
 */
User::User(DB_HANDLE hdb, DB_RESULT hResult, int row) : UserDatabaseObject(hdb, hResult, row)
{
   bool validHash = false;
   bool noPassword = false;
   TCHAR buffer[256];
   DBGetField(hResult, row, 10, buffer, 256);
   if (buffer[0] == _T('$'))
   {
      // new format - with hash type indicator
      if (!_tcsncmp(buffer, _T("$argon2id$"), 10))
      {
         m_password.hashType = PWD_HASH_ARGON2ID;
         size_t len = _tcslen(buffer);
         if (len < ARGON2_ENCODED_LENGTH)
         {
            wchar_to_utf8(buffer, -1, m_password.encoded, ARGON2_ENCODED_LENGTH);
            m_password.encoded[ARGON2_ENCODED_LENGTH - 1] = 0;
            validHash = true;
         }
      }
      else if (buffer[1] == 'A')
      {
         m_password.hashType = PWD_HASH_SHA256;
         if (_tcslen(buffer) >= 82)
         {
            if ((StrToBin(&buffer[2], m_password.salt, PASSWORD_SALT_LENGTH) == PASSWORD_SALT_LENGTH) &&
                (StrToBin(&buffer[18], m_password.hash, SHA256_DIGEST_SIZE) == SHA256_DIGEST_SIZE))
               validHash = true;
         }
      }
      else if (buffer[1] == '$')
      {
         noPassword = true;
         m_password.hashType = PWD_HASH_DISABLED;
      }
   }
   else
   {
      // old format - SHA1 hash without salt
      m_password.hashType = PWD_HASH_SHA1;
      if (StrToBin(buffer, m_password.hash, SHA1_DIGEST_SIZE) == SHA1_DIGEST_SIZE)
         validHash = true;
   }
   if (!validHash && !noPassword)
   {
      nxlog_write_tag(NXLOG_WARNING, DEBUG_TAG, L"Invalid password hash for user \"%s\"; password reset to default", m_name);
      CalculatePasswordHash("netxms", PWD_HASH_ARGON2ID, &m_password);
      m_flags |= UF_MODIFIED | UF_CHANGE_PASSWORD;
   }

   DBGetField(hResult, row, 11, m_fullName, MAX_USER_FULLNAME);
   m_graceLogins = DBGetFieldLong(hResult, row, 12);
   m_authMethod = UserAuthenticationMethodFromInt(DBGetFieldLong(hResult, row, 13));
   m_certMappingMethod = static_cast<CertificateMappingMethod>(DBGetFieldLong(hResult, row, 14));
   m_certMappingData = DBGetField(hResult, row, 15, nullptr, 0);
   m_authFailures = DBGetFieldLong(hResult, row, 16);
   m_lastPasswordChange = (time_t)DBGetFieldLong(hResult, row, 17);
   m_minPasswordLength = DBGetFieldLong(hResult, row, 18);
   m_disabledUntil = (time_t)DBGetFieldLong(hResult, row, 19);
   m_lastLogin = (time_t)DBGetFieldLong(hResult, row, 20);
   m_email = DBGetField(hResult, row, 21, nullptr, 0);
   m_phoneNumber = DBGetField(hResult, row, 22, nullptr, 0);
   m_2FAGraceLogins = DBGetFieldLong(hResult, row, 23);

   m_enableTime = 0;

   // Set full system access for superuser
   if (m_id == 0)
      m_systemRights = SYSTEM_ACCESS_FULL;

   load2FABindings(hdb);
   loadCustomAttributes(hdb);
}

/**
 * Constructor for user object - create default system user
 */
User::User() : UserDatabaseObject()
{
	m_id = 0;
	wcscpy(m_name, L"system");
	m_flags = UF_MODIFIED | UF_CHANGE_PASSWORD;
	m_systemRights = SYSTEM_ACCESS_FULL;
	m_fullName[0] = 0;
	wcscpy(m_description, L"Built-in system account");
	CalculatePasswordHash("netxms", PWD_HASH_ARGON2ID, &m_password);
	m_graceLogins = ConfigReadInt(L"Server.Security.GraceLoginCount", 5);
	m_authMethod = UserAuthenticationMethod::LOCAL;
	m_certMappingMethod = MAP_CERTIFICATE_BY_CN;
	m_certMappingData = nullptr;
	m_authFailures = 0;
	m_lastPasswordChange = 0;
	m_minPasswordLength = -1;	// Use system-wide default
	m_disabledUntil = 0;
	m_lastLogin = 0;
	m_enableTime = 0;
   m_email = nullptr;
   m_phoneNumber = nullptr;
   m_2FAGraceLogins = ConfigReadInt(L"Server.Security.2FA.GraceLoginCount", 5);
}

/**
 * Constructor for user object - new user
 */
User::User(uint32_t id, const TCHAR *name, UserAuthenticationMethod authMethod) : UserDatabaseObject(id, name)
{
	m_fullName[0] = 0;
	m_graceLogins = ConfigReadInt(_T("Server.Security.GraceLoginCount"), 5);
	m_authMethod = authMethod;
	m_certMappingMethod = MAP_CERTIFICATE_BY_CN;
	m_certMappingData = nullptr;
	CalculatePasswordHash("", PWD_HASH_ARGON2ID, &m_password);
	m_authFailures = 0;
	m_lastPasswordChange = 0;
	m_minPasswordLength = -1;	// Use system-wide default
	m_disabledUntil = 0;
	m_lastLogin = 0;
   m_enableTime = 0;
   m_email = nullptr;
   m_phoneNumber = nullptr;
   m_2FAGraceLogins = ConfigReadInt(L"Server.Security.2FA.GraceLoginCount", 5);
}

/**
 * Copy callback for user 2FA configs
 */
static EnumerationCallbackResult User2FAMethodsCopyCallback(const TCHAR* name, const shared_ptr<Config>* value, SharedStringObjectMap<Config>* config)
{
   config->set(name, *value);
   return _CONTINUE;
}

/**
 * Copy constructor for user object
 */
User::User(const User *src) : UserDatabaseObject(src)
{
   m_password = src->m_password;

   _tcslcpy(m_fullName, src->m_fullName, MAX_USER_FULLNAME);
   m_graceLogins = src->m_graceLogins;
   m_authMethod = src->m_authMethod;
   m_certMappingMethod = src->m_certMappingMethod;
   m_certMappingData = MemCopyString(src->m_certMappingData);
   m_disabledUntil = src->m_disabledUntil;
   m_lastPasswordChange = src->m_lastPasswordChange;
   m_lastLogin = src->m_lastLogin;
   m_enableTime = src->m_enableTime;
   m_minPasswordLength = src->m_minPasswordLength;
   m_authFailures = src->m_authFailures;
   m_email = MemCopyString(src->m_email);
   m_phoneNumber = MemCopyString(src->m_phoneNumber);
   m_2FAGraceLogins = src->m_2FAGraceLogins;

   src->m_2FABindings.forEach(User2FAMethodsCopyCallback, &m_2FABindings);
}

/**
 * Destructor for user object
 */
User::~User()
{
   MemFree(m_certMappingData);
   MemFree(m_email);
   MemFree(m_phoneNumber);
}

/**
 * Save object to database
 */
bool User::saveToDatabase(DB_HANDLE hdb)
{
   // Clear modification flag
   m_flags &= ~UF_MODIFIED;

   // Create or update record in database
   TCHAR password[ARGON2_ENCODED_LENGTH];
   switch(m_password.hashType)
   {
      case PWD_HASH_SHA1:
         BinToStr(m_password.hash, SHA1_DIGEST_SIZE, password);
         break;
      case PWD_HASH_SHA256:
         _tcscpy(password, _T("$A"));
         BinToStr(m_password.salt, PASSWORD_SALT_LENGTH, &password[2]);
         BinToStr(m_password.hash, SHA256_DIGEST_SIZE, &password[18]);
         break;
      case PWD_HASH_ARGON2ID:
         utf8_to_wchar(m_password.encoded, -1, password, ARGON2_ENCODED_LENGTH);
         password[ARGON2_ENCODED_LENGTH - 1] = 0;
         break;
      default:
         _tcscpy(password, _T("$$"));
         break;
   }

   DB_STATEMENT hStmt;
   if (IsDatabaseRecordExist(hdb, _T("users"), _T("id"), m_id))
   {
      hStmt = DBPrepare(hdb,
         _T("UPDATE users SET name=?,password=?,system_access=?,flags=?,full_name=?,description=?,grace_logins=?,guid=?,")
			_T("  auth_method=?,cert_mapping_method=?,cert_mapping_data=?,auth_failures=?,last_passwd_change=?,")
         _T("  min_passwd_length=?,disabled_until=?,last_login=?,ldap_dn=?,ldap_unique_id=?,created=?,")
         _T("  email=?,phone_number=?,ui_access_rules=?,tfa_grace_logins=? WHERE id=?"));
   }
   else
   {
      hStmt = DBPrepare(hdb,
         _T("INSERT INTO users (name,password,system_access,flags,full_name,description,grace_logins,guid,auth_method,")
         _T("  cert_mapping_method,cert_mapping_data,password_history,auth_failures,last_passwd_change,min_passwd_length,")
         _T("  disabled_until,last_login,ldap_dn,ldap_unique_id,created,email,phone_number,ui_access_rules,tfa_grace_logins,id) ")
         _T("VALUES (?,?,?,?,?,?,?,?,?,?,?,'',?,?,?,?,?,?,?,?,?,?,?,?,?)"));
   }
   if (hStmt == nullptr)
      return false;

   DBBind(hStmt, 1, DB_SQLTYPE_VARCHAR, m_name, DB_BIND_STATIC);
   DBBind(hStmt, 2, DB_SQLTYPE_VARCHAR, password, DB_BIND_STATIC);
   DBBind(hStmt, 3, DB_SQLTYPE_BIGINT, m_systemRights);
   DBBind(hStmt, 4, DB_SQLTYPE_INTEGER, m_flags);
   DBBind(hStmt, 5, DB_SQLTYPE_VARCHAR, m_fullName, DB_BIND_STATIC);
   DBBind(hStmt, 6, DB_SQLTYPE_VARCHAR, m_description, DB_BIND_STATIC);
   DBBind(hStmt, 7, DB_SQLTYPE_INTEGER, m_graceLogins);
   DBBind(hStmt, 8, DB_SQLTYPE_VARCHAR, m_guid);
   DBBind(hStmt, 9, DB_SQLTYPE_INTEGER, static_cast<int32_t>(m_authMethod));
   DBBind(hStmt, 10, DB_SQLTYPE_INTEGER, m_certMappingMethod);
   DBBind(hStmt, 11, DB_SQLTYPE_VARCHAR, m_certMappingData, DB_BIND_STATIC);
   DBBind(hStmt, 12, DB_SQLTYPE_INTEGER, m_authFailures);
   DBBind(hStmt, 13, DB_SQLTYPE_INTEGER, static_cast<uint32_t>(m_lastPasswordChange));
   DBBind(hStmt, 14, DB_SQLTYPE_INTEGER, m_minPasswordLength);
   DBBind(hStmt, 15, DB_SQLTYPE_INTEGER, static_cast<uint32_t>(m_disabledUntil));
   DBBind(hStmt, 16, DB_SQLTYPE_INTEGER, static_cast<uint32_t>(m_lastLogin));
   DBBind(hStmt, 17, DB_SQLTYPE_TEXT, m_ldapDn, DB_BIND_STATIC);
   DBBind(hStmt, 18, DB_SQLTYPE_VARCHAR, m_ldapId, DB_BIND_STATIC);
   DBBind(hStmt, 19, DB_SQLTYPE_INTEGER, static_cast<uint32_t>(m_created));
   DBBind(hStmt, 20, DB_SQLTYPE_VARCHAR, m_email, DB_BIND_STATIC);
   DBBind(hStmt, 21, DB_SQLTYPE_VARCHAR, m_phoneNumber, DB_BIND_STATIC);
   DBBind(hStmt, 22, DB_SQLTYPE_VARCHAR, m_uiAccessRules, DB_BIND_STATIC);
   DBBind(hStmt, 23, DB_SQLTYPE_INTEGER, m_2FAGraceLogins);
   DBBind(hStmt, 24, DB_SQLTYPE_INTEGER, m_id);

   bool success = DBBegin(hdb);
   if (success)
      success = DBExecute(hStmt);

   if (success)
      success = saveCustomAttributes(hdb);

   if (success)
      success = ExecuteQueryOnObject(hdb, m_id, _T("DELETE FROM two_factor_auth_bindings WHERE user_id=?"));

   if (success && !m_2FABindings.isEmpty())
   {
      DBFreeStatement(hStmt);
      hStmt = DBPrepare(hdb, _T("INSERT INTO two_factor_auth_bindings (user_id,name,configuration) VALUES (?,?,?)"), m_2FABindings.size() > 1);
      if (hStmt != nullptr)
      {
         DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, m_id);
         for (const KeyValuePair<shared_ptr<Config>>* binding : m_2FABindings)
         {
            json_t *json = binding->value->get()->createJson(L"MethodBinding");
            DBBind(hStmt, 2, DB_SQLTYPE_VARCHAR, binding->key, DB_BIND_STATIC);
            DBBind(hStmt, 3, DB_SQLTYPE_TEXT, json, DB_BIND_DYNAMIC);
            success = DBExecute(hStmt);
            if (!success)
               break;
         }
      }
      else
      {
         success = false;
      }
   }

   if (success)
      DBCommit(hdb);
   else
      DBRollback(hdb);

   DBFreeStatement(hStmt);
   return success;
}

/**
 * Delete object from database
 */
bool User::deleteFromDatabase(DB_HANDLE hdb)
{
	bool success = DBBegin(hdb);
	if (success)
	   success = ExecuteQueryOnObject(hdb, m_id, _T("DELETE FROM users WHERE id=?"));

   if (success)
      success = ExecuteQueryOnObject(hdb, m_id, _T("DELETE FROM user_profiles WHERE user_id=?"));

   if (success)
      success = ExecuteQueryOnObject(hdb, m_id, _T("DELETE FROM userdb_custom_attributes WHERE object_id=?"));

   if (success)
      success = ExecuteQueryOnObject(hdb, m_id, _T("DELETE FROM two_factor_auth_bindings WHERE user_id=?"));

   if (success)
      success = ExecuteQueryOnObject(hdb, m_id, _T("DELETE FROM dci_access WHERE user_id=?"));

   if (success)
      success = ExecuteQueryOnObject(hdb, m_id, _T("DELETE FROM auth_tokens WHERE user_id=?"));

   if (success)
      success = ExecuteQueryOnObject(hdb, m_id, _T("DELETE FROM trusted_devices WHERE user_id=?"));

   if (success)
      success = ExecuteQueryOnObject(hdb, m_id, _T("DELETE FROM ai_saved_prompts WHERE user_id=?"));

   if (success)
      success = ExecuteQueryOnObject(hdb, m_id, L"DELETE FROM ai_chat_messages WHERE chat_id IN (SELECT id FROM ai_chats WHERE user_id=?)");

   if (success)
      success = ExecuteQueryOnObject(hdb, m_id, L"DELETE FROM ai_chats WHERE user_id=?");

   if (success)
      success = ExecuteQueryOnObject(hdb, m_id, _T("DELETE FROM graph_acl WHERE user_id=?"));

   if (success)
      success = ExecuteQueryOnObject(hdb, m_id, _T("DELETE FROM object_tools_acl WHERE user_id=?"));

   if (success)
      success = ExecuteQueryOnObject(hdb, m_id, _T("DELETE FROM dci_summary_table_acl WHERE user_id=?"));

   if (success)
      success = ExecuteQueryOnObject(hdb, m_id, _T("DELETE FROM object_access_snapshot WHERE user_id=?"));

   if (success)
      DBCommit(hdb);
   else
      DBRollback(hdb);
	return success;
}

/**
 * Validate user's password
 */
bool User::validatePassword(const char *password, bool *rehash)
{
   if (password == nullptr)
      return false;

   if (m_password.hashType == PWD_HASH_DISABLED)
      return false;

   bool success;
   if (m_password.hashType == PWD_HASH_ARGON2ID)
   {
      success = (argon2id_verify(m_password.encoded, password, strlen(password)) == ARGON2_OK);
      if (success)
         *rehash = Argon2NeedsRehash(m_password.encoded);
   }
   else
   {
      PasswordHash ph;
      CalculatePasswordHash(password, m_password.hashType, &ph, m_password.salt);
      success = (CRYPTO_memcmp(ph.hash, m_password.hash, PWD_HASH_SIZE(m_password.hashType)) == 0);
      if (success)
         *rehash = true; // legacy hash, upgrade to Argon2id
   }
   return success;
}

/**
 * Set user's password
 */
void User::setPassword(const char *password, bool clearChangePasswdFlag, bool resetGraceLogins)
{
   CalculatePasswordHash(password, PWD_HASH_ARGON2ID, &m_password);
   if (resetGraceLogins)
      m_graceLogins = ConfigReadInt(L"Server.Security.GraceLoginCount", 5);
   m_flags |= UF_MODIFIED;
   if (clearChangePasswdFlag)
      m_flags &= ~UF_CHANGE_PASSWORD;
   SendUserDBUpdate(USER_DB_MODIFY, m_id, this);
}

/**
 * Fill NXCP message with user data
 */
void User::fillMessage(NXCPMessage *msg)
{
   UserDatabaseObject::fillMessage(msg);

   msg->setField(VID_USER_FULL_NAME, m_fullName);
   msg->setField(VID_AUTH_METHOD, static_cast<uint16_t>(m_authMethod));
	msg->setField(VID_CERT_MAPPING_METHOD, static_cast<uint16_t>(m_certMappingMethod));
	msg->setField(VID_CERT_MAPPING_DATA, CHECK_NULL_EX(m_certMappingData));
	msg->setFieldFromTime(VID_LAST_LOGIN, m_lastLogin);
	msg->setFieldFromTime(VID_LAST_PASSWORD_CHANGE, m_lastPasswordChange);
	msg->setField(VID_MIN_PASSWORD_LENGTH, static_cast<uint16_t>(m_minPasswordLength));
	msg->setFieldFromTime(VID_DISABLED_UNTIL, m_disabledUntil);
	msg->setField(VID_AUTH_FAILURES, m_authFailures);
   msg->setField(VID_EMAIL, CHECK_NULL_EX(m_email));
   msg->setField(VID_PHONE_NUMBER, CHECK_NULL_EX(m_phoneNumber));
   msg->setField(VID_2FA_GRACE_LOGINS, static_cast<int32_t>(m_2FAGraceLogins));

   FillGroupMembershipInfo(msg, m_id);

   fill2FAMethodBindingInfo(msg);
}

/**
 * Fill NXCP message with directory subset of user data
 */
void User::fillDirectoryMessage(NXCPMessage *msg)
{
   UserDatabaseObject::fillDirectoryMessage(msg);
   msg->setField(VID_USER_FULL_NAME, m_fullName);
}

/**
 * Modify user object from NXCP message
 */
uint32_t User::modifyFromMessage(const NXCPMessage& msg, bool *membershipChanged)
{
   uint32_t fields = msg.getFieldAsUInt32(VID_FIELDS);

   // Validate certificate mapping before making any changes
   CertificateMappingMethod certMappingMethod = m_certMappingMethod;
   wchar_t *certMappingData = nullptr;
   if (fields & USER_MODIFY_CERT_MAPPING)
   {
      certMappingMethod = static_cast<CertificateMappingMethod>(msg.getFieldAsUInt16(VID_CERT_MAPPING_METHOD));
      wchar_t *data = msg.getFieldAsString(VID_CERT_MAPPING_DATA);
      bool valid = NormalizeCertificateMappingData(certMappingMethod, data, &certMappingData);
      MemFree(data);
      if (!valid)
         return RCC_INVALID_ARGUMENT;
   }

   if (fields & USER_MODIFY_FLAGS)
   {
      uint32_t flags = msg.getFieldAsUInt16(VID_USER_FLAGS);
      if (((m_flags & UF_DISABLED) != 0) && ((flags & UF_DISABLED) == 0))
      {
         // user is being enabled, update enable time so it will not be disabled again immediately by inactivity timer
         m_enableTime = time(nullptr);
      }
   }

   UserDatabaseObject::modifyFromMessage(msg, membershipChanged);

	if (fields & USER_MODIFY_FULL_NAME)
		msg.getFieldAsString(VID_USER_FULL_NAME, m_fullName, MAX_USER_FULLNAME);
	if (fields & USER_MODIFY_AUTH_METHOD)
	   m_authMethod = UserAuthenticationMethodFromInt(msg.getFieldAsUInt16(VID_AUTH_METHOD));
	if (fields & USER_MODIFY_PASSWD_LENGTH)
	   m_minPasswordLength = msg.getFieldAsUInt16(VID_MIN_PASSWORD_LENGTH);
	if (fields & USER_MODIFY_TEMP_DISABLE)
	   m_disabledUntil = (time_t)msg.getFieldAsUInt32(VID_DISABLED_UNTIL);
	if (fields & USER_MODIFY_CERT_MAPPING)
	{
		m_certMappingMethod = certMappingMethod;
		MemFree(m_certMappingData);
		m_certMappingData = certMappingData;
	}
   if (fields & USER_MODIFY_EMAIL)
      msg.getFieldAsString(VID_EMAIL, &m_email);
   if (fields & USER_MODIFY_PHONE_NUMBER)
      msg.getFieldAsString(VID_PHONE_NUMBER, &m_phoneNumber);

   if (fields & USER_MODIFY_GROUP_MEMBERSHIP)
   {
      size_t count = msg.getFieldAsUInt32(VID_NUM_GROUPS);
      uint32_t *groups = nullptr;
      if (count > 0)
      {
         groups = MemAllocArrayNoInit<uint32_t>(count);
         msg.getFieldAsInt32Array(VID_GROUPS, count, groups);
      }
      if (UpdateGroupMembership(m_id, count, groups))
         *membershipChanged = true;
      MemFree(groups);
   }

   if (fields & USER_MODIFY_2FA_BINDINGS)
   {
      StringSet currentMethods;
      size_t count = msg.getFieldAsUInt32(VID_2FA_METHOD_COUNT);
      uint32_t fieldId = VID_2FA_METHOD_LIST_BASE;
      for(size_t i = 0; i < count; i++)
      {
         TCHAR methodName[MAX_OBJECT_NAME];
         msg.getFieldAsString(fieldId, methodName, MAX_OBJECT_NAME);
         currentMethods.add(methodName);

         StringMap configuration(msg, fieldId + 10, fieldId + 9);
         bool newBinding = false;
         shared_ptr<Config> binding = m_2FABindings.getShared(methodName);
         if (binding == nullptr)
         {
            binding = make_shared<Config>();
            newBinding = true;
         }
         if (Update2FAMethodBindingConfiguration(methodName, binding.get(), configuration))
         {
            if (newBinding)
               m_2FABindings.set(methodName, binding);
         }
         else
         {
            nxlog_write_tag(NXLOG_WARNING, DEBUG_TAG, _T("Attempt to configure binding for non-existing 2FA method %s for user %s [%u]"), methodName, m_name, m_id);
         }
         fieldId += 1000;
      }

      // Delete existing methods that are no longer configured
      m_2FABindings.filterElements([](const TCHAR *name, const void *binding, void *context) { return static_cast<StringSet*>(context)->contains(name); }, &currentMethods);
   }

   // Clear intruder lockout flag if user is not disabled anymore
   if (!(m_flags & UF_DISABLED))
      m_flags &= ~UF_INTRUDER_LOCKOUT;

   return RCC_SUCCESS;
}

/**
 * Modify user object from JSON (only updates fields that are present in JSON)
 */
uint32_t User::modifyFromJson(const json_t *json, bool *membershipChanged)
{
   // Validate certificate mapping before making any changes
   bool updateCertMapping = (json_object_get(const_cast<json_t*>(json), "certMappingMethod") != nullptr);
   CertificateMappingMethod certMappingMethod = m_certMappingMethod;
   wchar_t *certMappingData = nullptr;
   if (updateCertMapping)
   {
      certMappingMethod = static_cast<CertificateMappingMethod>(json_object_get_int32(const_cast<json_t*>(json), "certMappingMethod", static_cast<int>(m_certMappingMethod)));
      const char *dataUtf8 = json_object_get_string_utf8(const_cast<json_t*>(json), "certMappingData", nullptr);
      wchar_t *data = (dataUtf8 != nullptr) ? WideStringFromUTF8String(dataUtf8) : nullptr;
      bool valid = NormalizeCertificateMappingData(certMappingMethod, data, &certMappingData);
      MemFree(data);
      if (!valid)
         return RCC_INVALID_ARGUMENT;
   }

   if (json_object_get(const_cast<json_t*>(json), "flags") != nullptr)
   {
      uint32_t flags = json_object_get_uint32(const_cast<json_t*>(json), "flags", m_flags);
      if (((m_flags & UF_DISABLED) != 0) && ((flags & UF_DISABLED) == 0))
      {
         // user is being enabled, update enable time so it will not be disabled again immediately by inactivity timer
         m_enableTime = time(nullptr);
      }
   }

   UserDatabaseObject::modifyFromJson(json, membershipChanged);

   const char *fullName = json_object_get_string_utf8(const_cast<json_t*>(json), "fullName", nullptr);
   if (fullName != nullptr)
      utf8_to_wchar(fullName, -1, m_fullName, MAX_USER_FULLNAME);

   if (json_object_get(const_cast<json_t*>(json), "authMethod") != nullptr)
      m_authMethod = UserAuthenticationMethodFromInt(json_object_get_int32(const_cast<json_t*>(json), "authMethod", static_cast<int>(m_authMethod)));

   if (json_object_get(const_cast<json_t*>(json), "minPasswordLength") != nullptr)
      m_minPasswordLength = json_object_get_int32(const_cast<json_t*>(json), "minPasswordLength", m_minPasswordLength);

   if (json_object_get(const_cast<json_t*>(json), "disabledUntil") != nullptr)
      m_disabledUntil = static_cast<time_t>(json_object_get_int64(const_cast<json_t*>(json), "disabledUntil", static_cast<int64_t>(m_disabledUntil)));

   if (updateCertMapping)
   {
      m_certMappingMethod = certMappingMethod;
      MemFree(m_certMappingData);
      m_certMappingData = certMappingData;
   }

   const char *email = json_object_get_string_utf8(const_cast<json_t*>(json), "email", nullptr);
   if (email != nullptr)
   {
      MemFree(m_email);
      m_email = WideStringFromUTF8String(email);
   }

   const char *phoneNumber = json_object_get_string_utf8(const_cast<json_t*>(json), "phoneNumber", nullptr);
   if (phoneNumber != nullptr)
   {
      MemFree(m_phoneNumber);
      m_phoneNumber = WideStringFromUTF8String(phoneNumber);
   }

   json_t *groupMembership = json_object_get(const_cast<json_t*>(json), "groupMembership");
   if ((groupMembership != nullptr) && json_is_array(groupMembership))
   {
      size_t count = json_array_size(groupMembership);
      uint32_t *groups = nullptr;
      if (count > 0)
      {
         groups = MemAllocArrayNoInit<uint32_t>(count);
         for(size_t i = 0; i < count; i++)
            groups[i] = static_cast<uint32_t>(json_integer_value(json_array_get(groupMembership, i)));
      }
      if (UpdateGroupMembership(m_id, count, groups))
         *membershipChanged = true;
      MemFree(groups);
   }

   // Clear intruder lockout flag if user is not disabled anymore
   if (!(m_flags & UF_DISABLED))
      m_flags &= ~UF_INTRUDER_LOCKOUT;

   return RCC_SUCCESS;
}

/**
 * Increase auth failures and lockout account if threshold reached
 */
void User::increaseAuthFailures()
{
	m_authFailures++;

	int lockoutThreshold = ConfigReadInt(_T("Server.Security.IntruderLockoutThreshold"), 0);
	if ((lockoutThreshold > 0) && (m_authFailures >= lockoutThreshold))
	{
		m_disabledUntil = time(NULL) + ConfigReadInt(_T("Server.Security.IntruderLockoutTime"), 30) * 60;
		m_flags |= UF_DISABLED | UF_INTRUDER_LOCKOUT;
	}

	m_flags |= UF_MODIFIED;
   SendUserDBUpdate(USER_DB_MODIFY, m_id, this);
}

/**
 * Enable user account
 */
void User::enable()
{
	m_authFailures = 0;
	m_graceLogins = ConfigReadInt(_T("Server.Security.GraceLoginCount"), 5);
	m_disabledUntil = 0;
	m_flags &= ~(UF_DISABLED | UF_INTRUDER_LOCKOUT);
	m_flags |= UF_MODIFIED;
   SendUserDBUpdate(USER_DB_MODIFY, m_id, this);
}

/**
 * Set user's full name
 */
void User::setFullName(const TCHAR *fullName)
{
   if (_tcscmp(m_fullName, CHECK_NULL_EX(fullName)))
   {
      _tcslcpy(m_fullName, CHECK_NULL_EX(fullName), MAX_USER_FULLNAME);
      m_flags |= UF_MODIFIED;
   }
}

/**
 * Set user's email
 */
void User::setEmail(const TCHAR *email)
{
   if (_tcscmp(CHECK_NULL_EX(m_email), CHECK_NULL_EX(email)))
   {
      MemFree(m_email);
      m_email = MemCopyString(email);
      m_flags |= UF_MODIFIED;
   }
}

/**
 * Set user's phone number
 */
void User::setPhoneNumber(const TCHAR *phoneNumber)
{
   if (_tcscmp(CHECK_NULL_EX(m_phoneNumber), CHECK_NULL_EX(phoneNumber)))
   {
      MemFree(m_phoneNumber);
      m_phoneNumber = MemCopyString(phoneNumber);
      m_flags |= UF_MODIFIED;
   }
}

/**
 * Serialize object to JSON
 */
json_t *User::toJson() const
{
   json_t *root = UserDatabaseObject::toJson();
   json_object_set_new(root, "fullName", json_string_t(m_fullName));
   json_object_set_new(root, "graceLogins", json_integer(m_graceLogins));
   json_object_set_new(root, "twoFAGraceLogins", json_integer(m_2FAGraceLogins));
   json_object_set_new(root, "authMethod", json_integer(static_cast<int>(m_authMethod)));
   json_object_set_new(root, "certMappingMethod", json_integer(m_certMappingMethod));
   json_object_set_new(root, "certMappingData", json_string_t(m_certMappingData));
   json_object_set_new(root, "disabledUntil", json_integer(m_disabledUntil));
   json_object_set_new(root, "lastPasswordChange", json_integer(m_lastPasswordChange));
   json_object_set_new(root, "lastLogin", json_integer(m_lastLogin));
   json_object_set_new(root, "minPasswordLength", json_integer(m_minPasswordLength));
   json_object_set_new(root, "authFailures", json_integer(m_authFailures));
   json_object_set_new(root, "email", json_string_t(m_email));
   json_object_set_new(root, "phoneNumber", json_string_t(m_phoneNumber));
   json_object_set_new(root, "groups", GroupMembershipInfoToJson(m_id));
   return root;
}

/**
 * Create NXSL object
 */
NXSL_Value *User::createNXSLObject(NXSL_VM *vm)
{
   return vm->createValue(vm->createObject(&g_nxslUserClass, this));
}

/**
 * Load 2FA methods bindings for user from DB
 */
void User::load2FABindings(DB_HANDLE hdb)
{
   DB_STATEMENT hStmt = DBPrepare(hdb, L"SELECT name,configuration FROM two_factor_auth_bindings WHERE user_id=?");
   if (hStmt == nullptr)
      return;

   DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, m_id);
   DB_RESULT hResult = DBSelectPrepared(hStmt);
   if (hResult != nullptr)
   {
      int bindingCount = 0;
      int rowCount = DBGetNumRows(hResult);
      for (int i = 0; i < rowCount; i++)
      {
         TCHAR methodName[MAX_OBJECT_NAME];
         DBGetField(hResult, i, 0, methodName, MAX_OBJECT_NAME);
         char* configuration = DBGetFieldUTF8(hResult, i, 1, nullptr, 0);
         auto binding = make_shared<Config>();
         if (binding->loadConfigFromMemory(configuration, strlen(configuration), _T("MethodBinding"), nullptr, true, false))
         {
            m_2FABindings.set(methodName, binding);
            bindingCount++;
            nxlog_debug_tag(DEBUG_TAG, 5, _T("Loaded binding for two-factor authentication method %s for user %s"), methodName, m_name);
         }
         else
         {
            nxlog_write_tag(NXLOG_WARNING, DEBUG_TAG, _T("Binding for two-factor authentication method %s for user %s failed to load"), methodName, m_name);
         }
         MemFree(configuration);
      }
      DBFreeResult(hResult);
      nxlog_debug_tag(DEBUG_TAG, 5, _T("%d two-factor authentication method binding%s added for user %s"), bindingCount, (bindingCount == 1) ? _T("") : _T("s"), m_name);
   }
   DBFreeStatement(hStmt);
}

/**
 * Get method names
 */
unique_ptr<StringList> User::getConfigured2FAMethods() const
{
   auto methods = make_unique<StringList>();
   for (const KeyValuePair<shared_ptr<Config>>* binding : m_2FABindings)
      methods->add(binding->key);
   return methods;
}

/**
 * Fill NXCP message with 2FA method bindings
 */
void User::fill2FAMethodBindingInfo(NXCPMessage *msg) const
{
   uint32_t count = 0;
   uint32_t fieldId = VID_2FA_METHOD_LIST_BASE;
   for (const KeyValuePair<shared_ptr<Config>>* binding : m_2FABindings)
   {
      msg->setField(fieldId, binding->key);
      unique_ptr<StringMap> configuration = Extract2FAMethodBindingConfiguration(binding->key, **binding->value);
      if (configuration != nullptr)
      {
         configuration->fillMessage(msg, fieldId + 10, fieldId + 9);
      }
      else
      {
         msg->setField(fieldId + 1, static_cast<uint32_t>(0));
      }
      fieldId += 1000;
      count++;
   }
   msg->setField(VID_2FA_METHOD_COUNT, count);
}

/**
 * Get 2FA method bindings as JSON array
 */
json_t *User::get2FABindingsAsJson() const
{
   json_t *bindings = json_array();
   for (const KeyValuePair<shared_ptr<Config>>* binding : m_2FABindings)
   {
      json_t *entry = json_object();
      json_object_set_new(entry, "methodName", json_string_w(binding->key));
      unique_ptr<StringMap> configuration = Extract2FAMethodBindingConfiguration(binding->key, **binding->value);
      if (configuration != nullptr)
      {
         json_object_set_new(entry, "configuration", configuration->toJson());
      }
      else
      {
         json_object_set_new(entry, "configuration", json_object());
      }
      json_array_append_new(bindings, entry);
   }
   return bindings;
}

/**
 * Create/modify 2FA method binding for user
 */
uint32_t User::modify2FAMethodBinding(const TCHAR* methodName, const StringMap& configuration)
{
   uint32_t rcc;
   bool newBinding = false;
   bool wasEmpty = m_2FABindings.isEmpty();
   shared_ptr<Config> binding = m_2FABindings.getShared(methodName);
   if (binding == nullptr)
   {
      binding = make_shared<Config>();
      newBinding = true;
   }
   if (Update2FAMethodBindingConfiguration(methodName, binding.get(), configuration))
   {
      if (newBinding)
         m_2FABindings.set(methodName, binding);
      // Reset 2FA grace logins when first binding is added
      if (wasEmpty && newBinding)
         m_2FAGraceLogins = ConfigReadInt(L"Server.Security.2FA.GraceLoginCount", 5);
      m_flags |= UF_MODIFIED;
      rcc = RCC_SUCCESS;
   }
   else
   {
      rcc = RCC_NO_SUCH_2FA_METHOD;
   }
   return rcc;
}

/**
 * Delete 2FA binding for user
 */
uint32_t User::delete2FAMethodBinding(const TCHAR* methodName)
{
   if (!m_2FABindings.contains(methodName))
      return RCC_NO_SUCH_2FA_BINDING;

   m_2FABindings.remove(methodName);
   m_flags |= UF_MODIFIED;
   return RCC_SUCCESS;
}

/*****************************************************************************
 **  Group
 ****************************************************************************/

/**
 * Constructor for group object - create from database
 * Expects fields in the following order:
 *    id,name,system_access,flags,description,guid,ldap_dn,ui_access_rules
 */
Group::Group(DB_HANDLE hdb, DB_RESULT hr, int row) : UserDatabaseObject(hdb, hr, row)
{
   DB_RESULT hResult = ExecuteSelectOnObject(hdb, m_id, _T("SELECT user_id FROM user_group_members WHERE group_id={id}"));
   if (hResult != nullptr)
	{
		int count = DBGetNumRows(hResult);
		if (count > 0)
		{
			for(int i = 0; i < count; i++)
				m_members.add(DBGetFieldULong(hResult, i, 0));
			m_members.sort(CompareUserId);
		}
		DBFreeResult(hResult);
	}

	loadCustomAttributes(hdb);
}

/**
 * Constructor for group object - create "Everyone" group
 */
Group::Group() : UserDatabaseObject()
{
	m_id = GROUP_EVERYONE;
	_tcscpy(m_name, _T("Everyone"));
	m_flags = UF_MODIFIED;
	m_systemRights = (SYSTEM_ACCESS_VIEW_EVENT_DB | SYSTEM_ACCESS_VIEW_ALL_ALARMS);
	_tcscpy(m_description, _T("Built-in everyone group"));
}

/**
 * Constructor for group object - create new group
 */
Group::Group(uint32_t id, const TCHAR *name) : UserDatabaseObject(id, name)
{
}

/**
 * Copy constructor for group object
 */
Group::Group(const Group *src) : UserDatabaseObject(src), m_members(src->m_members)
{
}

/**
 * Destructor for group object
 */
Group::~Group()
{
}

/**
 * Save object to database
 */
bool Group::saveToDatabase(DB_HANDLE hdb)
{
   // Clear modification flag
   m_flags &= ~UF_MODIFIED;

   DB_STATEMENT hStmt;
   if (IsDatabaseRecordExist(hdb, _T("user_groups"), _T("id"), m_id))
   {
      hStmt = DBPrepare(hdb, _T("UPDATE user_groups SET name=?,system_access=?,flags=?,description=?,guid=?,ldap_dn=?,ldap_unique_id=?,created=?,ui_access_rules=? WHERE id=?"));
   }
   else
   {
      hStmt = DBPrepare(hdb, _T("INSERT INTO user_groups (name,system_access,flags,description,guid,ldap_dn,ldap_unique_id,created,ui_access_rules,id) VALUES (?,?,?,?,?,?,?,?,?,?)"));
   }
   if (hStmt == nullptr)
      return false;

   DBBind(hStmt, 1, DB_SQLTYPE_VARCHAR, m_name, DB_BIND_STATIC);
   DBBind(hStmt, 2, DB_SQLTYPE_BIGINT, m_systemRights);
   DBBind(hStmt, 3, DB_SQLTYPE_INTEGER, m_flags);
   DBBind(hStmt, 4, DB_SQLTYPE_VARCHAR, m_description, DB_BIND_STATIC);
   DBBind(hStmt, 5, DB_SQLTYPE_VARCHAR, m_guid);
   DBBind(hStmt, 6, DB_SQLTYPE_TEXT, m_ldapDn, DB_BIND_STATIC);
   DBBind(hStmt, 7, DB_SQLTYPE_VARCHAR, m_ldapId, DB_BIND_STATIC);
   DBBind(hStmt, 8, DB_SQLTYPE_INTEGER, static_cast<uint32_t>(m_created));
   DBBind(hStmt, 9, DB_SQLTYPE_VARCHAR, m_uiAccessRules, DB_BIND_STATIC);
   DBBind(hStmt, 10, DB_SQLTYPE_INTEGER, m_id);

   bool success = DBBegin(hdb);
	if (success)
      success = DBExecute(hStmt);

   if (success)
      success = ExecuteQueryOnObject(hdb, m_id, _T("DELETE FROM user_group_members WHERE group_id=?"));

   if (success && !m_members.isEmpty())
   {
      DBFreeStatement(hStmt);
      hStmt = DBPrepare(hdb, _T("INSERT INTO user_group_members (group_id,user_id) VALUES (?,?)"), m_members.size() > 1);
      if (hStmt != nullptr)
      {
         DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, m_id);
         for(int i = 0; (i < m_members.size()) && success; i++)
         {
            DBBind(hStmt, 2, DB_SQLTYPE_INTEGER, m_members.get(i));
            success = DBExecute(hStmt);
         }
      }
      else
      {
         success = false;
      }
   }

   if (success)
      success = saveCustomAttributes(hdb);

   if (success)
      DBCommit(hdb);
   else
      DBRollback(hdb);

   DBFreeStatement(hStmt);
   return success;
}

/**
 * Delete object from database
 */
bool Group::deleteFromDatabase(DB_HANDLE hdb)
{
	bool success = DBBegin(hdb);
	if (success)
	   success = ExecuteQueryOnObject(hdb, m_id, _T("DELETE FROM user_groups WHERE id=?"));

   if (success)
      success = ExecuteQueryOnObject(hdb, m_id, _T("DELETE FROM user_group_members WHERE group_id=?"));

   if (success)
      success = ExecuteQueryOnObject(hdb, m_id, _T("DELETE FROM userdb_custom_attributes WHERE object_id=?"));

   if (success)
      success = ExecuteQueryOnObject(hdb, m_id, _T("DELETE FROM dci_access WHERE user_id=?"));

   if (success)
      success = ExecuteQueryOnObject(hdb, m_id, _T("DELETE FROM two_factor_auth_bindings WHERE user_id=?"));

   if (success)
      success = ExecuteQueryOnObject(hdb, m_id, _T("DELETE FROM graph_acl WHERE user_id=?"));

   if (success)
      success = ExecuteQueryOnObject(hdb, m_id, _T("DELETE FROM object_tools_acl WHERE user_id=?"));

   if (success)
      success = ExecuteQueryOnObject(hdb, m_id, _T("DELETE FROM dci_summary_table_acl WHERE user_id=?"));

   if (success)
      DBCommit(hdb);
   else
      DBRollback(hdb);

	return success;
}

/**
 * Check if given user is a member
 */
bool Group::isMember(uint32_t userId, GroupSearchPath *searchPath) const
{
   if (m_id == GROUP_EVERYONE)
      return true;

   if (isDisabled() || isDeleted())
      return false;

   if (FindMember(m_members, userId) != nullptr)
      return true;

   if (searchPath != nullptr)
   {
      // To avoid going into a recursive loop (e.g. A->B->C->A)
      if (searchPath->contains(m_id))
         return false;

      searchPath->add(m_id);

      // Loops backwards because groups will be at the end of the list, if userId is encountered, normal bsearch takes place
      for(int i = m_members.size() - 1; i >= 0; i--)
      {
         uint32_t gid = m_members.get(i);
         if (!(gid & GROUP_FLAG))
            break;
         if (CheckUserMembershipInternal(userId, gid, searchPath))
            return true;
      }
   }

   return false;
}

/**
 * Add user to group. Returns true if member list was changed.
 * Caller is responsible for sending user database update notification.
 */
bool Group::addUser(uint32_t userId)
{
   if (FindMember(m_members, userId) != nullptr)
      return false;  // already added

   // Not in group, add it
   m_members.add(userId);
   m_members.sort(CompareUserId);
   m_flags |= UF_MODIFIED;
   return true;
}

/**
 * Delete user from group. Returns true if member list was changed.
 * Caller is responsible for sending user database update notification.
 */
bool Group::deleteUser(uint32_t userId)
{
   uint32_t *e = FindMember(m_members, userId);
   if (e == nullptr)
      return false;  // not a member

   int index = (int)((char *)e - (char *)m_members.getBuffer()) / sizeof(uint32_t);
   m_members.remove(index);
   m_flags |= UF_MODIFIED;
   return true;
}

/**
 * Fill NXCP message with user group data
 */
void Group::fillMessage(NXCPMessage *msg)
{
	UserDatabaseObject::fillMessage(msg);

   msg->setField(VID_NUM_MEMBERS, static_cast<uint32_t>(m_members.size()));
   uint32_t fieldId = VID_GROUP_MEMBER_BASE;
   for(int i = 0; i < m_members.size(); i++)
      msg->setField(fieldId++, m_members.get(i));
}

/**
 * Modify group object from NXCP message
 */
uint32_t Group::modifyFromMessage(const NXCPMessage& msg, bool *membershipChanged)
{
	uint32_t rcc = UserDatabaseObject::modifyFromMessage(msg, membershipChanged);
	if (rcc != RCC_SUCCESS)
	   return rcc;

	uint32_t fields = msg.getFieldAsUInt32(VID_FIELDS);
	if (fields & USER_MODIFY_MEMBERS)
	{
      IntegerArray<uint32_t> members;
		int count = msg.getFieldAsInt32(VID_NUM_MEMBERS);
      uint32_t fieldId = VID_GROUP_MEMBER_BASE;
      for(int i = 0; i < count; i++, fieldId++)
         members.add(msg.getFieldAsUInt32(fieldId));
      if (setMembers(&members))
         *membershipChanged = true;
	}
	return RCC_SUCCESS;
}

/**
 * Replace member list with given one and send user database update notification to every user added to
 * or removed from the group. Given list is sorted, has duplicates removed and receives the old member list.
 * Notifications are sent only after the new list is in place and sorted, because they carry group membership
 * of the user, which is resolved through isMember().
 */
bool Group::setMembers(IntegerArray<uint32_t> *members)
{
   members->sort(CompareUserId);
   uint32_t *ids = members->getBuffer();
   int count = 0;
   for(int i = 0; i < members->size(); i++)
   {
      if ((count == 0) || (ids[i] != ids[count - 1]))
         ids[count++] = ids[i];
   }
   members->shrinkTo(count);

   if (m_members.equals(*members))
      return false;
   m_members.swap(*members);

   // Both lists are sorted, so a single merge pass finds users present in only one of them
   const IntegerArray<uint32_t>& oldMembers = *members;
   int i = 0, j = 0;
   while((i < oldMembers.size()) && (j < m_members.size()))
   {
      uint32_t oldId = oldMembers.get(i);
      uint32_t newId = m_members.get(j);
      if (oldId == newId)
      {
         i++;
         j++;
      }
      else if (oldId < newId)
      {
         SendUserDBUpdate(USER_DB_MODIFY, oldId);  // removed
         i++;
      }
      else
      {
         SendUserDBUpdate(USER_DB_MODIFY, newId);  // added
         j++;
      }
   }
   for(; i < oldMembers.size(); i++)
      SendUserDBUpdate(USER_DB_MODIFY, oldMembers.get(i));
   for(; j < m_members.size(); j++)
      SendUserDBUpdate(USER_DB_MODIFY, m_members.get(j));
   return true;
}

/**
 * Modify group object from JSON (only updates fields that are present in JSON)
 */
uint32_t Group::modifyFromJson(const json_t *json, bool *membershipChanged)
{
   uint32_t rcc = UserDatabaseObject::modifyFromJson(json, membershipChanged);
   if (rcc != RCC_SUCCESS)
      return rcc;

   json_t *membersJson = json_object_get(const_cast<json_t*>(json), "members");
   if ((membersJson != nullptr) && json_is_array(membersJson))
   {
      IntegerArray<uint32_t> members;
      size_t count = json_array_size(membersJson);
      for(size_t i = 0; i < count; i++)
         members.add(static_cast<uint32_t>(json_integer_value(json_array_get(membersJson, i))));
      if (setMembers(&members))
         *membershipChanged = true;
   }
   return RCC_SUCCESS;
}

/**
 * Serialize object to JSON
 */
json_t *Group::toJson() const
{
   json_t *root = UserDatabaseObject::toJson();
   json_object_set_new(root, "members", json_integer_array(m_members));
   return root;
}

/**
 * Create NXSL object
 */
NXSL_Value *Group::createNXSLObject(NXSL_VM *vm)
{
   return vm->createValue(vm->createObject(&g_nxslUserGroupClass, this));
}
