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
** File: retention_policies.cpp
**
**/

#include "webapi.h"

/**
 * Send policy with given ID as response
 */
static void SetPolicyResponse(Context *context, uint32_t policyId)
{
   unique_ptr<RetentionPolicy> policy = FindRetentionPolicyById(policyId);
   if (policy != nullptr)
   {
      json_t *output = policy->toJson();
      context->setResponseData(output);
      json_decref(output);
   }
}

/**
 * Convert retention policy create/update/delete RCC into HTTP response code
 */
static int RetentionPolicyRCCToHttpCode(Context *context, uint32_t rcc)
{
   switch(rcc)
   {
      case RCC_SUCCESS:
         return 200;
      case RCC_INVALID_RETENTION_POLICY_ID:
         return 404;
      case RCC_NAME_ALEARDY_EXISTS:
         context->setErrorResponse("Retention policy with same name already exists");
         return 409;
      case RCC_INVALID_OBJECT_NAME:
         context->setErrorResponse("Retention policy name cannot be empty");
         return 400;
      case RCC_INVALID_ARGUMENT:
         context->setErrorResponse("Retention values must be at least 1 day");
         return 400;
      default:
         context->setErrorResponse("Database failure");
         return 500;
   }
}

/**
 * Handler for GET /v1/dci-retention-policies
 * Policies are needed for configuring and displaying DCIs, so (same as in NXCP) no system access right is required.
 */
int H_RetentionPolicies(Context *context)
{
   json_t *output = GetRetentionPoliciesAsJson();
   context->setResponseData(output);
   json_decref(output);
   return 200;
}

/**
 * Handler for GET /v1/dci-retention-policies/:policy-id
 */
int H_RetentionPolicyDetails(Context *context)
{
   uint32_t policyId = context->getPlaceholderValueAsUInt32(L"policy-id");
   if (policyId == 0)
      return 400;

   unique_ptr<RetentionPolicy> policy = FindRetentionPolicyById(policyId);
   if (policy == nullptr)
      return 404;

   json_t *output = policy->toJson();
   context->setResponseData(output);
   json_decref(output);
   return 200;
}

/**
 * Handler for POST /v1/dci-retention-policies
 */
int H_RetentionPolicyCreate(Context *context)
{
   if (!context->checkSystemAccessRights(SYSTEM_ACCESS_SERVER_CONFIG))
   {
      context->writeAuditLog(AUDIT_SYSCFG, false, 0, L"Access denied on creating DCI retention policy");
      return 403;
   }

   json_t *request = context->getRequestDocument();
   if (!json_is_object(request))
   {
      context->setErrorResponse("Request body must be a JSON object");
      return 400;
   }

   RetentionPolicy policy;
   if (!policy.updateFromJson(request))
   {
      context->setErrorResponse("Invalid field type");
      return 400;
   }

   uint32_t policyId;
   uint32_t rcc = ModifyRetentionPolicy(policy, &policyId, context);
   if (rcc != RCC_SUCCESS)
      return RetentionPolicyRCCToHttpCode(context, rcc);

   SetPolicyResponse(context, policyId);
   return 201;
}

/**
 * Handler for PUT /v1/dci-retention-policies/:policy-id
 */
int H_RetentionPolicyUpdate(Context *context)
{
   uint32_t policyId = context->getPlaceholderValueAsUInt32(L"policy-id");
   if (!context->checkSystemAccessRights(SYSTEM_ACCESS_SERVER_CONFIG))
   {
      context->writeAuditLog(AUDIT_SYSCFG, false, 0, L"Access denied on modifying DCI retention policy [%u]", policyId);
      return 403;
   }

   if (policyId == 0)
      return 400;

   json_t *request = context->getRequestDocument();
   if (!json_is_object(request))
   {
      context->setErrorResponse("Request body must be a JSON object");
      return 400;
   }

   unique_ptr<RetentionPolicy> policy = FindRetentionPolicyById(policyId);
   if (policy == nullptr)
      return 404;

   String oldName(policy->getName());
   if (!policy->updateFromJson(request))
   {
      context->setErrorResponse("Invalid field type");
      return 400;
   }
   if ((policyId == DEFAULT_RETENTION_POLICY_ID) && wcscmp(oldName, policy->getName()))
   {
      context->setErrorResponse("Built-in retention policy cannot be renamed");
      return 400;
   }

   uint32_t rcc = ModifyRetentionPolicy(*policy, &policyId, context);
   if (rcc != RCC_SUCCESS)
      return RetentionPolicyRCCToHttpCode(context, rcc);

   SetPolicyResponse(context, policyId);
   return 200;
}

/**
 * Handler for DELETE /v1/dci-retention-policies/:policy-id
 */
int H_RetentionPolicyDelete(Context *context)
{
   uint32_t policyId = context->getPlaceholderValueAsUInt32(L"policy-id");
   if (!context->checkSystemAccessRights(SYSTEM_ACCESS_SERVER_CONFIG))
   {
      context->writeAuditLog(AUDIT_SYSCFG, false, 0, L"Access denied on deleting DCI retention policy [%u]", policyId);
      return 403;
   }

   if (policyId == 0)
      return 400;

   if (policyId == DEFAULT_RETENTION_POLICY_ID)
   {
      context->setErrorResponse("Built-in retention policy cannot be deleted");
      return 400;
   }

   uint32_t rcc = DeleteRetentionPolicy(policyId, context);
   return (rcc == RCC_SUCCESS) ? 204 : RetentionPolicyRCCToHttpCode(context, rcc);
}
