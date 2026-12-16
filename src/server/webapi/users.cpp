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
** File: users.cpp
**
**/

#include "webapi.h"
#include <nms_users.h>

/**
 * Handler for GET /v1/users
 */
int H_Users(Context *context)
{
   if (!context->checkSystemAccessRights(SYSTEM_ACCESS_MANAGE_USERS))
      return 403;

   json_t *output = json_array();
   Iterator<UserDatabaseObject> it = OpenUserDatabase();
   while(it.hasNext())
   {
      UserDatabaseObject *object = it.next();
      if (!object->isGroup() && !object->isDeleted())
         json_array_append_new(output, object->toJson());
   }
   CloseUserDatabase();

   context->setResponseData(output);
   json_decref(output);
   return 200;
}

/**
 * Handler for GET /v1/user-directory
 */
int H_UserDirectory(Context *context)
{
   json_t *output = json_array();
   Iterator<UserDatabaseObject> it = OpenUserDatabase();
   while(it.hasNext())
   {
      UserDatabaseObject *object = it.next();
      if (object->isDeleted())
         continue;

      json_t *entry = json_object();
      json_object_set_new(entry, "id", json_integer(object->getId()));
      json_object_set_new(entry, "name", json_string_t(object->getName()));
      if (!object->isGroup())
         json_object_set_new(entry, "fullName", json_string_t(static_cast<User*>(object)->getFullName()));
      json_object_set_new(entry, "isGroup", json_boolean(object->isGroup()));
      json_object_set_new(entry, "isDisabled", json_boolean(object->isDisabled()));
      json_array_append_new(output, entry);
   }
   CloseUserDatabase();

   context->setResponseData(output);
   json_decref(output);
   return 200;
}

/**
 * Handler for GET /v1/users/:user-id
 */
int H_UserDetails(Context *context)
{
   if (!context->checkSystemAccessRights(SYSTEM_ACCESS_MANAGE_USERS))
      return 403;

   uint32_t userId = context->getPlaceholderValueAsUInt32(L"user-id");

   IntegerArray<uint32_t> ids(1);
   ids.add(userId);
   unique_ptr<ObjectArray<UserDatabaseObject>> result = FindUserDBObjects(ids);
   if (result == nullptr || result->isEmpty())
      return 404;

   UserDatabaseObject *object = result->get(0);
   if (object->isGroup() || object->isDeleted())
      return 404;

   json_t *output = object->toJson();
   context->setResponseData(output);
   json_decref(output);
   return 200;
}

/**
 * Handler for POST /v1/users
 */
int H_UserCreate(Context *context)
{
   if (!context->checkSystemAccessRights(SYSTEM_ACCESS_MANAGE_USERS))
      return 403;

   json_t *request = context->getRequestDocument();
   if (request == nullptr)
      return 400;

   json_t *nameField = json_object_get(request, "name");
   if (!json_is_string(nameField))
   {
      context->setErrorResponse("Missing or invalid \"name\" field");
      return 400;
   }

   TCHAR *name = json_object_get_string_t(request, "name", nullptr);
   if (!IsValidObjectName(name))
   {
      MemFree(name);
      context->setErrorResponse("Invalid user name");
      return 400;
   }

   uint32_t userId;
   uint32_t rcc = CreateNewUser(name, false, &userId);
   MemFree(name);

   if (rcc == RCC_OBJECT_ALREADY_EXISTS)
   {
      context->setErrorResponse("User with this name already exists");
      return 409;
   }
   if (rcc != RCC_SUCCESS)
   {
      context->setErrorResponse("Database failure");
      return 500;
   }

   // Apply remaining properties from request (same set as accepted by PUT)
   json_t *oldValue = nullptr, *newValue = nullptr;
   rcc = ModifyUserDatabaseObjectFromJson(userId, request, &oldValue, &newValue);
   if (oldValue != nullptr)
      json_decref(oldValue);
   if (rcc != RCC_SUCCESS)
   {
      if (newValue != nullptr)
         json_decref(newValue);
      DeleteUserDatabaseObject(userId);
      if (rcc == RCC_INVALID_ARGUMENT)
      {
         context->setErrorResponse("Invalid user properties");
         return 400;
      }
      context->setErrorResponse("Database failure");
      return 500;
   }

   context->writeAuditLogWithValues(AUDIT_SECURITY, true, 0, nullptr, newValue, L"User [%u] created", userId);
   context->setResponseData(newValue);
   json_decref(newValue);
   return 201;
}

/**
 * Handler for PUT /v1/users/:user-id
 */
int H_UserUpdate(Context *context)
{
   if (!context->checkSystemAccessRights(SYSTEM_ACCESS_MANAGE_USERS))
      return 403;

   uint32_t userId = context->getPlaceholderValueAsUInt32(L"user-id");
   if (userId & GROUP_FLAG)
   {
      context->setErrorResponse("Invalid user ID");
      return 400;
   }

   json_t *request = context->getRequestDocument();
   if (request == nullptr)
      return 400;

   json_t *oldValue = nullptr, *newValue = nullptr;
   uint32_t rcc = ModifyUserDatabaseObjectFromJson(userId, request, &oldValue, &newValue);
   if (rcc == RCC_SUCCESS)
   {
      context->writeAuditLogWithValues(AUDIT_SECURITY, true, 0, oldValue, newValue, L"User [%u] updated", userId);
      json_decref(oldValue);

      context->setResponseData(newValue);
      json_decref(newValue);
      return 200;
   }

   if (oldValue != nullptr)
      json_decref(oldValue);
   if (newValue != nullptr)
      json_decref(newValue);

   if (rcc == RCC_INVALID_USER_ID)
      return 404;
   if (rcc == RCC_INVALID_OBJECT_NAME)
   {
      context->setErrorResponse("Invalid user name");
      return 400;
   }
   if (rcc == RCC_OBJECT_ALREADY_EXISTS)
   {
      context->setErrorResponse("User with this name already exists");
      return 409;
   }

   context->setErrorResponse("Database failure");
   return 500;
}

/**
 * Handler for DELETE /v1/users/:user-id
 */
int H_UserDelete(Context *context)
{
   if (!context->checkSystemAccessRights(SYSTEM_ACCESS_MANAGE_USERS))
      return 403;

   uint32_t userId = context->getPlaceholderValueAsUInt32(L"user-id");
   if (userId & GROUP_FLAG)
   {
      context->setErrorResponse("Invalid user ID");
      return 400;
   }

   if (userId == 0)
   {
      context->setErrorResponse("Cannot delete system user");
      return 400;
   }

   if (IsLoggedIn(userId))
   {
      context->setErrorResponse("User is currently logged in");
      return 409;
   }

   TCHAR userName[MAX_USER_NAME];
   ResolveUserId(userId, userName, true);

   uint32_t rcc = DeleteUserDatabaseObject(userId);
   if (rcc == RCC_SUCCESS)
   {
      context->writeAuditLog(AUDIT_SECURITY, true, 0, L"User %s [%u] deleted", userName, userId);
      return 204;
   }

   if (rcc == RCC_INVALID_USER_ID)
      return 404;

   context->setErrorResponse("Database failure");
   return 500;
}

/**
 * Handler for POST /v1/users/:user-id/password
 */
int H_UserSetPassword(Context *context)
{
   uint32_t userId = context->getPlaceholderValueAsUInt32(L"user-id");
   if (userId & GROUP_FLAG)
   {
      context->setErrorResponse("Invalid user ID");
      return 400;
   }

   bool isSelf = (context->getUserId() == userId);
   if (!isSelf && !context->checkSystemAccessRights(SYSTEM_ACCESS_MANAGE_USERS))
      return 403;

   json_t *request = context->getRequestDocument();
   if (request == nullptr)
      return 400;

   json_t *newPassField = json_object_get(request, "newPassword");
   if (!json_is_string(newPassField))
   {
      context->setErrorResponse("Missing or invalid \"newPassword\" field");
      return 400;
   }

   const char *newPassword = json_string_value(newPassField);

   const char *oldPassword = nullptr;
   json_t *oldPassField = json_object_get(request, "oldPassword");
   if (json_is_string(oldPassField))
   {
      oldPassword = json_string_value(oldPassField);
   }

   if (isSelf && (oldPassword == nullptr))
   {
      context->setErrorResponse("Missing \"oldPassword\" field");
      return 400;
   }

   uint32_t rcc = SetUserPassword(userId, newPassword, oldPassword, isSelf);

   if (rcc == RCC_SUCCESS)
   {
      context->writeAuditLog(AUDIT_SECURITY, true, 0, L"Password changed for user [%u]", userId);
      return 200;
   }

   if (rcc == RCC_INVALID_USER_ID)
      return 404;
   if (rcc == RCC_ACCESS_DENIED)
      return 403;
   if (rcc == RCC_WEAK_PASSWORD)
   {
      context->setErrorResponse("Password does not meet complexity requirements");
      return 400;
   }
   if (rcc == RCC_REUSED_PASSWORD)
   {
      context->setErrorResponse("Password was recently used");
      return 400;
   }

   context->setErrorResponse("Database failure");
   return 500;
}

/**
 * Check whether the caller may access per-user resources (authentication tokens, variables)
 * of the given user. Allowed for the user themselves or holders of the "manage users" right.
 */
static bool CheckSelfServiceAccess(Context *context, uint32_t userId)
{
   return (context->getUserId() == userId) || context->checkSystemAccessRights(SYSTEM_ACCESS_MANAGE_USERS);
}

/**
 * Handler for GET /v1/users/:user-id/tokens
 * Returns the user's active authentication tokens. Clear-text token values are
 * included only for tokens still held in memory; persistent tokens reloaded from
 * the database after a restart no longer carry them.
 */
int H_UserTokens(Context *context)
{
   uint32_t userId = context->getPlaceholderValueAsUInt32(L"user-id");
   if (userId & GROUP_FLAG)
   {
      context->setErrorResponse("Invalid user ID");
      return 400;
   }
   if (!CheckSelfServiceAccess(context, userId))
      return 403;

   json_t *output = AuthenticationTokensToJson(userId);
   context->setResponseData(output);
   json_decref(output);
   return 200;
}

/**
 * Handler for POST /v1/users/:user-id/tokens
 * Issues a new authentication token for the user. Body:
 * { "validFor": <seconds>, "persistent": bool, "singleUse": bool, "description": "...", "scope": "..." }.
 * The clear-text token value is returned in this response and, while the token is
 * still held in memory, in subsequent listings.
 */
int H_UserTokenCreate(Context *context)
{
   uint32_t userId = context->getPlaceholderValueAsUInt32(L"user-id");
   if (userId & GROUP_FLAG)
   {
      context->setErrorResponse("Invalid user ID");
      return 400;
   }
   if (!CheckSelfServiceAccess(context, userId))
      return 403;

   json_t *request = context->getRequestDocument();
   if ((request == nullptr) || !json_is_object(request))
   {
      context->setErrorResponse("Request body must be a JSON object");
      return 400;
   }

   json_t *jsonValidFor = json_object_get(request, "validFor");
   json_int_t validityTime = json_is_integer(jsonValidFor) ? json_integer_value(jsonValidFor) : 0;
   if ((validityTime <= 0) || (validityTime > UINT32_MAX))
   {
      context->setErrorResponse("Field \"validFor\" is required and must be a number of seconds in range 1..4294967295");
      return 400;
   }
   uint32_t validFor = static_cast<uint32_t>(validityTime);

   bool persistent = json_object_get_boolean(request, "persistent", true);
   bool singleUse = json_object_get_boolean(request, "singleUse", false);
   if (persistent && singleUse)
   {
      // Single-use tokens are kept in memory only and cannot be persistent. Note that
      // "persistent" defaults to true, so a body containing only "singleUse" lands here.
      context->setErrorResponse("Field \"singleUse\" requires \"persistent\" to be set to false");
      return 400;
   }
   if (persistent && (static_cast<int64_t>(time(nullptr)) + validFor > MAX_PERSISTENT_TOKEN_EXPIRATION_TIME))
   {
      // Such token would be stored with truncated expiration time and become unusable after server restart
      context->setErrorResponse("Field \"validFor\" is too large for a persistent token: expiration time must not be later than 2038-01-19T03:14:07Z");
      return 400;
   }

   wchar_t *description = json_object_get_string_t(request, "description", L"");
   if (wcslen(description) >= MAX_TOKEN_DESCRIPTION_LENGTH)
   {
      // Description of a persistent token is stored in a fixed size database column, and an
      // oversized value would fail the INSERT, leaving a token that disappears on server restart.
      // Memory-only tokens hold the description in the descriptor until they expire, so the same
      // limit keeps a client from parking arbitrary amounts of data on the server.
      MemFree(description);
      context->setErrorResponse("Field \"description\" is too long: maximum length is 127 characters");
      return 400;
   }

   const char *scope = json_object_get_string_utf8(request, "scope", "");
   if (*scope != 0)
   {
      if (singleUse)
      {
         // Single-use token is spent by client login, which does not accept tokens restricted to a scope
         MemFree(description);
         context->setErrorResponse("Field \"scope\" cannot be set for single-use token");
         return 400;
      }
      if ((strlen(scope) >= MAX_TOKEN_SCOPE_LENGTH) || !IsAuthenticationTokenScopeRegistered(scope))
      {
         MemFree(description);
         context->setErrorResponse("Field \"scope\" does not contain a known scope");
         return 400;
      }
   }

   AuthenticationTokenType type = persistent ? AuthenticationTokenType::PERSISTENT :
      (singleUse ? AuthenticationTokenType::SINGLE_USE : AuthenticationTokenType::EPHEMERAL);
   shared_ptr<AuthenticationTokenDescriptor> token = IssueAuthenticationToken(userId, validFor, type, description, 0, scope);
   MemFree(description);
   if (token == nullptr)
   {
      context->setErrorResponse("Cannot issue token for this user");
      return 404;
   }

   context->writeAuditLog(AUDIT_SECURITY, true, 0, L"Issued %s authentication token [%u] for user [%u] (scope: %hs)",
      AuthenticationTokenTypeName(type), token->tokenId, userId, (*scope != 0) ? scope : "none");

   // Clear-text value is returned here and nowhere else, and is dropped from the
   // descriptor as soon as it is copied into the response document
   json_t *output = token->toIssueResponseJson();
   token->wipeValue();
   context->setResponseData(output);
   json_decref(output);
   return 201;
}

/**
 * Handler for GET /v1/token-scopes
 * Returns list of scopes authentication token can be restricted to (declared by registered routes).
 */
int H_TokenScopes(Context *context)
{
   json_t *output = json_array();
   StringList scopes = GetAuthenticationTokenScopes();
   for(int i = 0; i < scopes.size(); i++)
      json_array_append_new(output, json_string_w(scopes.get(i)));
   context->setResponseData(output);
   json_decref(output);
   return 200;
}

/**
 * Handler for DELETE /v1/users/:user-id/tokens/:token-id
 * Revokes an authentication token belonging to the user.
 */
int H_UserTokenDelete(Context *context)
{
   uint32_t userId = context->getPlaceholderValueAsUInt32(L"user-id");
   if (userId & GROUP_FLAG)
   {
      context->setErrorResponse("Invalid user ID");
      return 400;
   }
   if (!CheckSelfServiceAccess(context, userId))
      return 403;

   uint32_t tokenId = context->getPlaceholderValueAsUInt32(L"token-id");
   if (tokenId == 0)
      return 400;

   // Scope revocation to the target user's own tokens; a token belonging to a
   // different user is reported as not found within this collection.
   if (RevokeAuthenticationToken(tokenId, userId) != RCC_SUCCESS)
      return 404;

   context->writeAuditLog(AUDIT_SECURITY, true, 0, L"Revoked authentication token [%u] of user [%u]", tokenId, userId);
   return 204;
}

/**
 * Handler for GET /v1/users/:user-id/variables
 */
int H_UserVariables(Context *context)
{
   uint32_t userId = context->getPlaceholderValueAsUInt32(L"user-id");
   if (userId & GROUP_FLAG)
   {
      context->setErrorResponse("Invalid user ID");
      return 400;
   }
   if (!CheckSelfServiceAccess(context, userId))
      return 403;

   const char *p = context->getQueryParameter("pattern");
   wchar_t *pattern = (p != nullptr) ? WideStringFromUTF8String(p) : nullptr;
   StringMap variables;
   uint32_t rcc = EnumerateUserVariables(userId, pattern, &variables);
   MemFree(pattern);
   if (rcc != RCC_SUCCESS)
   {
      context->setErrorResponse("Database failure");
      return 500;
   }

   json_t *output = variables.toJson();
   context->setResponseData(output);
   json_decref(output);
   return 200;
}

/**
 * Build response document for single user variable
 */
static json_t *UserVariableToJson(const wchar_t *name, const wchar_t *value)
{
   json_t *output = json_object();
   json_object_set_new(output, "name", json_string_w(name));
   json_object_set_new(output, "value", json_string_w(value));
   return output;
}

/**
 * Handler for GET /v1/users/:user-id/variables/:variable-name
 */
int H_UserVariable(Context *context)
{
   uint32_t userId = context->getPlaceholderValueAsUInt32(L"user-id");
   if (userId & GROUP_FLAG)
   {
      context->setErrorResponse("Invalid user ID");
      return 400;
   }
   if (!CheckSelfServiceAccess(context, userId))
      return 403;

   const wchar_t *name = context->getPlaceholderValue(L"variable-name");
   wchar_t *value = nullptr;
   uint32_t rcc = GetUserVariable(userId, name, &value);
   if (rcc == RCC_VARIABLE_NOT_FOUND)
   {
      context->setErrorResponse("Variable not found");
      return 404;
   }
   if (rcc != RCC_SUCCESS)
   {
      context->setErrorResponse("Database failure");
      return 500;
   }

   json_t *output = UserVariableToJson(name, value);
   MemFree(value);
   context->setResponseData(output);
   json_decref(output);
   return 200;
}

/**
 * Handler for PUT /v1/users/:user-id/variables/:variable-name
 */
int H_UserVariableUpdate(Context *context)
{
   uint32_t userId = context->getPlaceholderValueAsUInt32(L"user-id");
   if (userId & GROUP_FLAG)
   {
      context->setErrorResponse("Invalid user ID");
      return 400;
   }
   if (!CheckSelfServiceAccess(context, userId))
      return 403;

   json_t *request = context->getRequestDocument();
   if (request == nullptr)
   {
      context->setErrorResponse("Invalid request document");
      return 400;
   }

   json_t *value = json_object_get(request, "value");
   if (!json_is_string(value))
   {
      context->setErrorResponse("Missing or non-string value");
      return 400;
   }

   const wchar_t *name = context->getPlaceholderValue(L"variable-name");
   wchar_t *wvalue = WideStringFromUTF8String(json_string_value(value));
   uint32_t rcc = SetUserVariable(userId, name, wvalue);
   if (rcc == RCC_INVALID_OBJECT_NAME)
   {
      MemFree(wvalue);
      context->setErrorResponse("Invalid variable name");
      return 400;
   }
   if (rcc != RCC_SUCCESS)
   {
      MemFree(wvalue);
      context->setErrorResponse("Database failure");
      return 500;
   }

   json_t *output = UserVariableToJson(name, wvalue);
   MemFree(wvalue);
   context->setResponseData(output);
   json_decref(output);
   return 200;
}

/**
 * Handler for DELETE /v1/users/:user-id/variables/:variable-name
 */
int H_UserVariableDelete(Context *context)
{
   uint32_t userId = context->getPlaceholderValueAsUInt32(L"user-id");
   if (userId & GROUP_FLAG)
   {
      context->setErrorResponse("Invalid user ID");
      return 400;
   }
   if (!CheckSelfServiceAccess(context, userId))
      return 403;

   if (DeleteUserVariable(userId, context->getPlaceholderValue(L"variable-name")) != RCC_SUCCESS)
   {
      context->setErrorResponse("Database failure");
      return 500;
   }
   return 204;
}

/**
 * Handler for GET /v1/user-groups
 */
int H_UserGroups(Context *context)
{
   if (!context->checkSystemAccessRights(SYSTEM_ACCESS_MANAGE_USERS))
      return 403;

   json_t *output = json_array();
   Iterator<UserDatabaseObject> it = OpenUserDatabase();
   while(it.hasNext())
   {
      UserDatabaseObject *object = it.next();
      if (object->isGroup() && !object->isDeleted())
         json_array_append_new(output, object->toJson());
   }
   CloseUserDatabase();

   context->setResponseData(output);
   json_decref(output);
   return 200;
}

/**
 * Handler for GET /v1/user-groups/:group-id
 */
int H_UserGroupDetails(Context *context)
{
   if (!context->checkSystemAccessRights(SYSTEM_ACCESS_MANAGE_USERS))
      return 403;

   uint32_t groupId = context->getPlaceholderValueAsUInt32(L"group-id");
   if (!(groupId & GROUP_FLAG))
   {
      context->setErrorResponse("Invalid group ID");
      return 400;
   }

   IntegerArray<uint32_t> ids(1);
   ids.add(groupId);
   unique_ptr<ObjectArray<UserDatabaseObject>> result = FindUserDBObjects(ids);
   if (result == nullptr || result->isEmpty())
      return 404;

   UserDatabaseObject *object = result->get(0);
   if (!object->isGroup() || object->isDeleted())
      return 404;

   json_t *output = object->toJson();
   context->setResponseData(output);
   json_decref(output);
   return 200;
}

/**
 * Handler for POST /v1/user-groups
 */
int H_UserGroupCreate(Context *context)
{
   if (!context->checkSystemAccessRights(SYSTEM_ACCESS_MANAGE_USERS))
      return 403;

   json_t *request = context->getRequestDocument();
   if (request == nullptr)
      return 400;

   json_t *nameField = json_object_get(request, "name");
   if (!json_is_string(nameField))
   {
      context->setErrorResponse("Missing or invalid \"name\" field");
      return 400;
   }

   TCHAR *name = json_object_get_string_t(request, "name", nullptr);
   if (!IsValidObjectName(name))
   {
      MemFree(name);
      context->setErrorResponse("Invalid group name");
      return 400;
   }

   uint32_t groupId;
   uint32_t rcc = CreateNewUser(name, true, &groupId);
   MemFree(name);

   if (rcc == RCC_OBJECT_ALREADY_EXISTS)
   {
      context->setErrorResponse("Group with this name already exists");
      return 409;
   }
   if (rcc != RCC_SUCCESS)
   {
      context->setErrorResponse("Database failure");
      return 500;
   }

   // Apply remaining properties from request (same set as accepted by PUT)
   json_t *oldValue = nullptr, *newValue = nullptr;
   rcc = ModifyUserDatabaseObjectFromJson(groupId, request, &oldValue, &newValue);
   if (oldValue != nullptr)
      json_decref(oldValue);
   if (rcc != RCC_SUCCESS)
   {
      if (newValue != nullptr)
         json_decref(newValue);
      DeleteUserDatabaseObject(groupId);
      if (rcc == RCC_INVALID_ARGUMENT)
      {
         context->setErrorResponse("Invalid group properties");
         return 400;
      }
      context->setErrorResponse("Database failure");
      return 500;
   }

   context->writeAuditLogWithValues(AUDIT_SECURITY, true, 0, nullptr, newValue, L"User group [%u] created", groupId);
   context->setResponseData(newValue);
   json_decref(newValue);
   return 201;
}

/**
 * Handler for PUT /v1/user-groups/:group-id
 */
int H_UserGroupUpdate(Context *context)
{
   if (!context->checkSystemAccessRights(SYSTEM_ACCESS_MANAGE_USERS))
      return 403;

   uint32_t groupId = context->getPlaceholderValueAsUInt32(L"group-id");
   if (!(groupId & GROUP_FLAG))
   {
      context->setErrorResponse("Invalid group ID");
      return 400;
   }

   json_t *request = context->getRequestDocument();
   if (request == nullptr)
      return 400;

   json_t *oldValue = nullptr, *newValue = nullptr;
   uint32_t rcc = ModifyUserDatabaseObjectFromJson(groupId, request, &oldValue, &newValue);
   if (rcc == RCC_SUCCESS)
   {
      context->writeAuditLogWithValues(AUDIT_SECURITY, true, 0, oldValue, newValue, L"User group [%u] updated", groupId);
      json_decref(oldValue);

      context->setResponseData(newValue);
      json_decref(newValue);
      return 200;
   }

   if (oldValue != nullptr)
      json_decref(oldValue);
   if (newValue != nullptr)
      json_decref(newValue);

   if (rcc == RCC_INVALID_USER_ID)
      return 404;
   if (rcc == RCC_INVALID_OBJECT_NAME)
   {
      context->setErrorResponse("Invalid group name");
      return 400;
   }
   if (rcc == RCC_OBJECT_ALREADY_EXISTS)
   {
      context->setErrorResponse("Group with this name already exists");
      return 409;
   }

   context->setErrorResponse("Database failure");
   return 500;
}

/**
 * Handler for DELETE /v1/user-groups/:group-id
 */
int H_UserGroupDelete(Context *context)
{
   if (!context->checkSystemAccessRights(SYSTEM_ACCESS_MANAGE_USERS))
      return 403;

   uint32_t groupId = context->getPlaceholderValueAsUInt32(L"group-id");
   if (!(groupId & GROUP_FLAG))
   {
      context->setErrorResponse("Invalid group ID");
      return 400;
   }

   if (groupId == GROUP_EVERYONE)
   {
      context->setErrorResponse("Cannot delete \"Everyone\" group");
      return 400;
   }

   TCHAR groupName[MAX_USER_NAME];
   ResolveUserId(groupId, groupName, true);

   uint32_t rcc = DeleteUserDatabaseObject(groupId);
   if (rcc == RCC_SUCCESS)
   {
      context->writeAuditLog(AUDIT_SECURITY, true, 0, L"User group %s [%u] deleted", groupName, groupId);
      return 204;
   }

   if (rcc == RCC_INVALID_USER_ID)
      return 404;

   context->setErrorResponse("Database failure");
   return 500;
}
