/*
** NetXMS - Network Management System
** Copyright (C) 2026 Raden Solutions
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
** File: agent_policies.cpp
**
** Handlers for agent policies of templates:
**   GET/POST       /v1/objects/:object-id/agent-policies
**   POST           /v1/objects/:object-id/agent-policies/deploy
**   GET/PUT/DELETE /v1/objects/:object-id/agent-policies/:policy-guid
**   GET/PUT        /v1/objects/:object-id/agent-policies/:policy-guid/files/:file-guid
**
**/

#include "object_helpers.h"

/**
 * Load template addressed by URL placeholder "object-id" and check that the caller can manage
 * its agent policies. On failure returns nullptr and writes the HTTP status code to *httpCode.
 */
static shared_ptr<Template> LoadTemplate(Context *context, int *httpCode)
{
   shared_ptr<NetObj> object = LoadObjectForModify(context, OBJECT_ACCESS_MANAGE_POLICIES, httpCode);
   if (object == nullptr)
      return shared_ptr<Template>();

   if (object->getObjectClass() != OBJECT_TEMPLATE)
   {
      context->setErrorResponse("Agent policies are available only for template objects");
      *httpCode = 400;
      return shared_ptr<Template>();
   }

   return static_pointer_cast<Template>(object);
}

/**
 * Get GUID from URL placeholder. Returns null GUID if placeholder is missing or invalid.
 */
static uuid GetGuidPlaceholder(Context *context, const wchar_t *name)
{
   const wchar_t *value = context->getPlaceholderValue(name);
   return (value != nullptr) ? uuid::parse(value) : uuid::NULL_UUID;
}

/**
 * Schedule deployment of changed policies to nodes the template is applied to
 */
static void ScheduleDeployment(const shared_ptr<Template>& templateObject)
{
   ThreadPoolExecute(g_clientThreadPool, templateObject, &Template::applyPolicyChanges);
}

/**
 * Validate policy document from request. Name and type are mandatory on creation. Policy type
 * is not validated on update, it is checked by the caller against the type of existing policy.
 */
static bool ValidatePolicyDocument(Context *context, json_t *request, bool create)
{
   if (!json_is_object(request))
   {
      context->setErrorResponse("Request body must be a JSON object");
      return false;
   }

   json_t *name = json_object_get(request, "name");
   if (((name != nullptr) || create) && (!json_is_string(name) || (*json_string_value(name) == 0)))
   {
      context->setErrorResponse("Missing or invalid field (name)");
      return false;
   }

   if (create)
   {
      json_t *type = json_object_get(request, "type");
      if (!json_is_string(type) || !IsKnownAgentPolicyType(json_object_get_string(request, "type", L"")))
      {
         context->setErrorResponse("Missing or invalid field (type)");
         return false;
      }
   }

   json_t *content = json_object_get(request, "content");
   if ((content != nullptr) && !json_is_string(content))
   {
      context->setErrorResponse("Invalid field (content)");
      return false;
   }

   json_t *expandMacros = json_object_get(request, "expandMacros");
   if ((expandMacros != nullptr) && !json_is_boolean(expandMacros))
   {
      context->setErrorResponse("Invalid field (expandMacros)");
      return false;
   }

   return true;
}

/**
 * Handler for GET /v1/objects/:object-id/agent-policies
 */
int H_AgentPolicies(Context *context)
{
   int httpCode;
   shared_ptr<Template> templateObject = LoadTemplate(context, &httpCode);
   if (templateObject == nullptr)
      return httpCode;

   json_t *output = templateObject->getPolicyListAsJson();
   context->setResponseData(output);
   json_decref(output);
   return 200;
}

/**
 * Handler for POST /v1/objects/:object-id/agent-policies
 */
int H_AgentPolicyCreate(Context *context)
{
   int httpCode;
   shared_ptr<Template> templateObject = LoadTemplate(context, &httpCode);
   if (templateObject == nullptr)
   {
      shared_ptr<NetObj> object = (httpCode == 403) ? FindObjectById(context->getPlaceholderValueAsUInt32(L"object-id")) : shared_ptr<NetObj>();
      if (object != nullptr)
         context->writeAuditLog(AUDIT_OBJECTS, false, object->getId(), L"Access denied on creating agent policy in template %s", object->getName());
      return httpCode;
   }

   json_t *request = context->getRequestDocument();
   if (!ValidatePolicyDocument(context, request, true))
      return 400;

   uuid guid = templateObject->createPolicyFromJSON(request);
   ScheduleDeployment(templateObject);

   json_t *output = templateObject->getPolicyAsJson(guid);
   if (output == nullptr)
      return 404;  // Deleted concurrently

   context->writeAuditLogWithValues(AUDIT_OBJECTS, true, templateObject->getId(), nullptr, output, L"Agent policy %s [%s] created in template %s",
      json_object_get_string(output, "name", L"").cstr(), guid.toString().cstr(), templateObject->getName());

   context->setResponseData(output);
   json_decref(output);
   return 201;
}

/**
 * Handler for GET /v1/objects/:object-id/agent-policies/:policy-guid
 */
int H_AgentPolicyDetails(Context *context)
{
   int httpCode;
   shared_ptr<Template> templateObject = LoadTemplate(context, &httpCode);
   if (templateObject == nullptr)
      return httpCode;

   uuid guid = GetGuidPlaceholder(context, L"policy-guid");
   if (guid.isNull())
   {
      context->setErrorResponse("Invalid policy GUID");
      return 400;
   }

   json_t *output = templateObject->getPolicyAsJson(guid);
   if (output == nullptr)
      return 404;

   context->setResponseData(output);
   json_decref(output);
   return 200;
}

/**
 * Handler for PUT /v1/objects/:object-id/agent-policies/:policy-guid
 */
int H_AgentPolicyUpdate(Context *context)
{
   int httpCode;
   shared_ptr<Template> templateObject = LoadTemplate(context, &httpCode);
   if (templateObject == nullptr)
   {
      shared_ptr<NetObj> object = (httpCode == 403) ? FindObjectById(context->getPlaceholderValueAsUInt32(L"object-id")) : shared_ptr<NetObj>();
      if (object != nullptr)
         context->writeAuditLog(AUDIT_OBJECTS, false, object->getId(), L"Access denied on modifying agent policy [%s] in template %s",
            GetGuidPlaceholder(context, L"policy-guid").toString().cstr(), object->getName());
      return httpCode;
   }

   uuid guid = GetGuidPlaceholder(context, L"policy-guid");
   if (guid.isNull())
   {
      context->setErrorResponse("Invalid policy GUID");
      return 400;
   }

   json_t *request = context->getRequestDocument();
   if (!ValidatePolicyDocument(context, request, false))
      return 400;

   json_t *oldValue = templateObject->getPolicyAsJson(guid);
   if (oldValue == nullptr)
      return 404;

   json_t *type = json_object_get(request, "type");
   if ((type != nullptr) && (!json_is_string(type) || strcmp(json_string_value(type), json_object_get_string_utf8(oldValue, "type", ""))))
   {
      json_decref(oldValue);
      context->setErrorResponse("Policy type cannot be changed");
      return 400;
   }

   if (!templateObject->updatePolicyFromJSON(guid, request))
   {
      json_decref(oldValue);
      return 404;  // Deleted concurrently
   }
   ScheduleDeployment(templateObject);

   json_t *newValue = templateObject->getPolicyAsJson(guid);
   if (newValue == nullptr)
   {
      json_decref(oldValue);
      return 404;  // Deleted concurrently
   }

   context->writeAuditLogWithValues(AUDIT_OBJECTS, true, templateObject->getId(), oldValue, newValue, L"Agent policy %s [%s] modified in template %s",
      json_object_get_string(newValue, "name", L"").cstr(), guid.toString().cstr(), templateObject->getName());
   json_decref(oldValue);

   context->setResponseData(newValue);
   json_decref(newValue);
   return 200;
}

/**
 * Handler for DELETE /v1/objects/:object-id/agent-policies/:policy-guid
 */
int H_AgentPolicyDelete(Context *context)
{
   int httpCode;
   shared_ptr<Template> templateObject = LoadTemplate(context, &httpCode);
   if (templateObject == nullptr)
   {
      shared_ptr<NetObj> object = (httpCode == 403) ? FindObjectById(context->getPlaceholderValueAsUInt32(L"object-id")) : shared_ptr<NetObj>();
      if (object != nullptr)
         context->writeAuditLog(AUDIT_OBJECTS, false, object->getId(), L"Access denied on deleting agent policy [%s] from template %s",
            GetGuidPlaceholder(context, L"policy-guid").toString().cstr(), object->getName());
      return httpCode;
   }

   uuid guid = GetGuidPlaceholder(context, L"policy-guid");
   if (guid.isNull())
   {
      context->setErrorResponse("Invalid policy GUID");
      return 400;
   }

   json_t *oldValue = nullptr;
   if (!templateObject->removePolicy(guid, &oldValue))
      return 404;

   context->writeAuditLogWithValues(AUDIT_OBJECTS, true, templateObject->getId(), oldValue, nullptr, L"Agent policy %s [%s] deleted from template %s",
      json_object_get_string(oldValue, "name", L"").cstr(), guid.toString().cstr(), templateObject->getName());
   json_decref(oldValue);
   return 204;
}

/**
 * Handler for POST /v1/objects/:object-id/agent-policies/deploy
 */
int H_AgentPolicyDeploy(Context *context)
{
   int httpCode;
   shared_ptr<Template> templateObject = LoadTemplate(context, &httpCode);
   if (templateObject == nullptr)
      return httpCode;

   bool force = context->getQueryParameterAsBoolean("force");
   if (force)
      ThreadPoolExecute(g_clientThreadPool, templateObject, &Template::forceApplyPolicyChanges);
   else
      ScheduleDeployment(templateObject);

   context->writeAuditLog(AUDIT_OBJECTS, true, templateObject->getId(), L"%s deployment of agent policies from template %s initiated",
      force ? L"Forced" : L"Normal", templateObject->getName());
   return 202;
}

/**
 * Resolve local path of file referenced by file delivery policy addressed by URL placeholders
 * "policy-guid" and "file-guid". Returns 0 on success or HTTP status code on failure.
 */
static int ResolvePolicyFilePath(Context *context, const Template& templateObject, StringBuffer *path)
{
   uuid policyGuid = GetGuidPlaceholder(context, L"policy-guid");
   if (policyGuid.isNull())
   {
      context->setErrorResponse("Invalid policy GUID");
      return 400;
   }

   uuid fileGuid = GetGuidPlaceholder(context, L"file-guid");
   if (fileGuid.isNull())
   {
      context->setErrorResponse("Invalid file GUID");
      return 400;
   }

   wchar_t storedName[64];
   uint32_t rcc = templateObject.resolvePolicyFile(policyGuid, fileGuid, storedName, 64);
   if (rcc == RCC_INVALID_POLICY_ID)
   {
      context->setErrorResponse("No file delivery policy with given GUID");
      return 404;
   }
   if (rcc != RCC_SUCCESS)
   {
      context->setErrorResponse("File is not referenced by policy content");
      return 404;
   }

   path->append(g_netxmsdDataDir);
   path->append(DDIR_FILES FS_PATH_SEPARATOR);
   path->append(storedName);
   return 0;
}

/**
 * Handler for GET /v1/objects/:object-id/agent-policies/:policy-guid/files/:file-guid
 */
int H_AgentPolicyFileDownload(Context *context)
{
   int httpCode;
   shared_ptr<Template> templateObject = LoadTemplate(context, &httpCode);
   if (templateObject == nullptr)
      return httpCode;

   StringBuffer path;
   httpCode = ResolvePolicyFilePath(context, *templateObject, &path);
   if (httpCode != 0)
      return httpCode;

   size_t size;
   BYTE *data = LoadFile(path, &size);
   if (data == nullptr)
   {
      context->setErrorResponse("File content was not uploaded");
      return 404;
   }

   context->setResponseData(data, size, "application/octet-stream");
   MemFree(data);
   return 200;
}

/**
 * Handler for PUT /v1/objects/:object-id/agent-policies/:policy-guid/files/:file-guid
 */
int H_AgentPolicyFileUpload(Context *context)
{
   int httpCode;
   shared_ptr<Template> templateObject = LoadTemplate(context, &httpCode);
   if (templateObject == nullptr)
      return httpCode;

   StringBuffer path;
   httpCode = ResolvePolicyFilePath(context, *templateObject, &path);
   if (httpCode != 0)
      return httpCode;

   if (SaveFile(path, context->getRequestData(), context->getRequestDataSize()) != SaveFileStatus::SUCCESS)
   {
      context->setErrorResponse("Cannot save file");
      return 500;
   }
   ScheduleDeployment(templateObject);

   context->writeAuditLog(AUDIT_OBJECTS, true, templateObject->getId(), L"File %s of agent policy %s uploaded to template %s",
      context->getPlaceholderValue(L"file-guid"), context->getPlaceholderValue(L"policy-guid"), templateObject->getName());
   return 204;
}
