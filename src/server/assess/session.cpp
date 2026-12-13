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
** File: session.cpp
**
**/

#include "assess.h"

/**
 * Convert result of operation on policies and assignments to request completion code
 */
static uint32_t OperationResultToRCC(PolicyOperationResult result, uint32_t notFoundCode)
{
   switch(result)
   {
      case PolicyOperationResult::SUCCESS:
         return RCC_SUCCESS;
      case PolicyOperationResult::INVALID_DEFINITION:
         return RCC_INVALID_POLICY_DEFINITION;
      case PolicyOperationResult::NOT_FOUND:
         return notFoundCode;
      default:
         return RCC_DB_FAILURE;
   }
}

/**
 * Get JSON document from message field. On failure sets completion code and error text in response.
 */
static json_t *GetJsonField(const NXCPMessage& request, uint32_t fieldId, NXCPMessage *response)
{
   char *text = request.getFieldAsUtf8String(fieldId);
   json_error_t error;
   json_t *json = (text != nullptr) ? json_loads(text, 0, &error) : nullptr;
   MemFree(text);
   if (json == nullptr)
   {
      response->setField(VID_RCC, RCC_INVALID_POLICY_DEFINITION);
      response->setField(VID_ERROR_TEXT, L"not a valid JSON document");
   }
   return json;
}

/**
 * Set JSON document as message field
 */
static void SetJsonField(NXCPMessage *msg, uint32_t fieldId, json_t *json)
{
   char *text = json_dumps(json, JSON_COMPACT);
   msg->setFieldFromUtf8String(fieldId, text);
   MemFree(text);
}

/**
 * Get list of policies with assignments and finding counts
 */
static void GetPolicies(NXCPMessage *response)
{
   StringObjectMap<PolicyFindingCounts> counts(Ownership::True);
   if (!GetPolicyFindingCounts(&counts))
   {
      response->setField(VID_RCC, RCC_DB_FAILURE);
      return;
   }

   unique_ptr<SharedObjectArray<Policy>> policies = GetPolicies();
   uint32_t policyFieldId = VID_ELEMENT_LIST_BASE;
   uint32_t assignmentFieldId = VID_ASSIGNMENT_LIST_BASE;
   uint32_t assignmentCount = 0;
   static const PolicyFindingCounts noFindings;
   for(int i = 0; i < policies->size(); i++, policyFieldId += 0x10)
   {
      const Policy *policy = policies->get(i);
      const PolicyFindingCounts *c = counts.get(policy->getId());
      if (c == nullptr)
         c = &noFindings;
      response->setField(policyFieldId, policy->getId());
      response->setField(policyFieldId + 1, policy->isEnabled());
      SetJsonField(response, policyFieldId + 2, policy->getDefinition().getJson());
      response->setField(policyFieldId + 3, c->total);
      response->setField(policyFieldId + 4, c->compliant);
      response->setField(policyFieldId + 5, c->violations);
      response->setField(policyFieldId + 6, c->notAssessable);
      response->setField(policyFieldId + 7, c->suppressed);

      for(int j = 0; j < policy->getAssignments().size(); j++, assignmentFieldId += 0x10, assignmentCount++)
      {
         const PolicyAssignment *a = policy->getAssignments().get(j);
         response->setField(assignmentFieldId, a->id);
         response->setField(assignmentFieldId + 1, policy->getId());
         SetJsonField(response, assignmentFieldId + 2, a->selectionJson);
         response->setField(assignmentFieldId + 3, static_cast<int32_t>(a->severityOverride));
         response->setField(assignmentFieldId + 4, a->enabled);
         response->setField(assignmentFieldId + 5, a->createdBy);
      }
   }
   response->setField(VID_NUM_ELEMENTS, static_cast<uint32_t>(policies->size()));
   response->setField(VID_NUM_ASSIGNMENTS, assignmentCount);
   response->setField(VID_RCC, RCC_SUCCESS);
}

/**
 * Create or update policy
 */
static void UpdatePolicy(const NXCPMessage& request, NXCPMessage *response, ClientSession *session)
{
   json_t *definition = GetJsonField(request, VID_POLICY_DEFINITION, response);
   if (definition == nullptr)
      return;

   String id = json_object_get_string(definition, "policy_id", L"");
   shared_ptr<Policy> current = FindPolicy(id);
   StringBuffer error;
   bool enabled = request.getFieldAsBoolean(VID_ENABLED);
   PolicyOperationResult result = UpdatePolicy(definition, enabled, &error);
   response->setField(VID_RCC, OperationResultToRCC(result, RCC_INVALID_POLICY_ID));
   if (result == PolicyOperationResult::SUCCESS)
   {
      if (current == nullptr)
      {
         session->writeAuditLogWithValues(AUDIT_SYSCFG, true, 0, nullptr, definition, L"Compliance policy \"%s\" created", id.cstr());
      }
      else
      {
         if (!json_equal(current->getDefinition().getJson(), definition))
            session->writeAuditLogWithValues(AUDIT_SYSCFG, true, 0, current->getDefinition().getJson(), definition, L"Compliance policy \"%s\" updated", id.cstr());
         if (current->isEnabled() != enabled)
            session->writeAuditLog(AUDIT_SYSCFG, true, 0, L"Compliance policy \"%s\" %s", id.cstr(), enabled ? L"enabled" : L"disabled");
      }
   }
   else if (result == PolicyOperationResult::INVALID_DEFINITION)
   {
      response->setField(VID_ERROR_TEXT, error);
   }
   json_decref(definition);
}

/**
 * Delete policy
 */
static void DeletePolicy(const NXCPMessage& request, NXCPMessage *response, ClientSession *session)
{
   wchar_t id[MAX_POLICY_ID_LENGTH];
   request.getFieldAsString(VID_POLICY_ID, id, MAX_POLICY_ID_LENGTH);
   PolicyOperationResult result = DeletePolicy(id);
   response->setField(VID_RCC, OperationResultToRCC(result, RCC_INVALID_POLICY_ID));
   if (result == PolicyOperationResult::SUCCESS)
      session->writeAuditLog(AUDIT_SYSCFG, true, 0, L"Compliance policy \"%s\" deleted", id);
}

/**
 * Create or update policy assignment
 */
static void UpdateAssignment(const NXCPMessage& request, NXCPMessage *response, ClientSession *session)
{
   wchar_t policyId[MAX_POLICY_ID_LENGTH];
   request.getFieldAsString(VID_POLICY_ID, policyId, MAX_POLICY_ID_LENGTH);
   if (FindPolicy(policyId) == nullptr)
   {
      response->setField(VID_RCC, RCC_INVALID_POLICY_ID);
      return;
   }

   json_t *selection = GetJsonField(request, VID_SELECTION, response);
   if (selection == nullptr)
      return;

   uint32_t id = request.getFieldAsUInt32(VID_RECORD_ID);
   uint32_t assignmentId = 0;
   StringBuffer error;
   PolicyOperationResult result = UpdateAssignment(id, policyId, selection, request.getFieldAsInt32(VID_SEVERITY), request.getFieldAsBoolean(VID_ENABLED),
      session->getUserId(), &assignmentId, &error);
   response->setField(VID_RCC, OperationResultToRCC(result, RCC_INVALID_ARGUMENT));
   if (result == PolicyOperationResult::SUCCESS)
   {
      response->setField(VID_RECORD_ID, assignmentId);
      session->writeAuditLog(AUDIT_SYSCFG, true, 0, L"Assignment [%u] of compliance policy \"%s\" %s", assignmentId, policyId, (id != 0) ? L"updated" : L"created");
   }
   else if (result == PolicyOperationResult::INVALID_DEFINITION)
   {
      response->setField(VID_ERROR_TEXT, error);
   }
   json_decref(selection);
}

/**
 * Delete policy assignment
 */
static void DeleteAssignment(const NXCPMessage& request, NXCPMessage *response, ClientSession *session)
{
   uint32_t id = request.getFieldAsUInt32(VID_RECORD_ID);
   PolicyOperationResult result = DeleteAssignment(id);
   response->setField(VID_RCC, OperationResultToRCC(result, RCC_INVALID_ARGUMENT));
   if (result == PolicyOperationResult::SUCCESS)
      session->writeAuditLog(AUDIT_SYSCFG, true, 0, L"Assignment [%u] of compliance policy deleted", id);
}

/**
 * Add findings to message. Suppressions should include all suppressions defined for objects the findings belong to.
 */
static void FillFindingList(NXCPMessage *response, const ObjectArray<AssessmentFinding>& findings, const ObjectArray<FindingSuppression>& suppressions, uint32_t userId, bool checkAccess)
{
   uint32_t fieldId = VID_ELEMENT_LIST_BASE;
   uint32_t count = 0;
   for(int i = 0; i < findings.size(); i++)
   {
      const AssessmentFinding *f = findings.get(i);
      if (checkAccess)
      {
         shared_ptr<NetObj> object = FindObjectById(f->objectId);
         if ((object == nullptr) || !object->checkAccessRights(userId, OBJECT_ACCESS_READ))
            continue;
      }

      response->setField(fieldId, f->id);
      response->setField(fieldId + 1, f->objectId);
      response->setField(fieldId + 2, f->componentIndex);
      response->setField(fieldId + 3, static_cast<int16_t>(f->sourceType));
      response->setField(fieldId + 4, f->sourceId);
      response->setField(fieldId + 5, f->sourceSubId);
      response->setField(fieldId + 6, static_cast<int16_t>(f->result));
      response->setField(fieldId + 7, f->reason);
      response->setField(fieldId + 8, f->severity);
      response->setField(fieldId + 9, static_cast<int16_t>(GetEffectiveFindingState(*f, suppressions)));
      response->setFieldFromUtf8String(fieldId + 10, f->evidence.c_str());
      response->setFieldFromTime(fieldId + 11, f->firstSeen);
      response->setFieldFromTime(fieldId + 12, f->lastChanged);
      response->setFieldFromTime(fieldId + 13, f->lastEvaluated);

      const FindingSuppression *suppression = nullptr;
      for(int j = 0; j < suppressions.size(); j++)
      {
         if (suppressions.get(j)->matches(*f))
         {
            suppression = suppressions.get(j);
            break;
         }
      }
      response->setField(fieldId + 14, suppression != nullptr);
      if (suppression != nullptr)
      {
         response->setField(fieldId + 15, suppression->userId);
         response->setFieldFromTime(fieldId + 16, suppression->timestamp);
         response->setField(fieldId + 17, suppression->comments);
      }

      fieldId += 0x20;
      count++;
   }
   response->setField(VID_NUM_ELEMENTS, count);
}

/**
 * Get findings of an object (if object ID is given) or findings of a policy for all objects accessible by the user
 */
static void GetFindings(const NXCPMessage& request, NXCPMessage *response, ClientSession *session)
{
   ObjectArray<AssessmentFinding> findings(0, 64, Ownership::True);
   ObjectArray<FindingSuppression> suppressions(0, 16, Ownership::True);
   bool success;

   uint32_t objectId = request.getFieldAsUInt32(VID_OBJECT_ID);
   if (objectId != 0)
   {
      shared_ptr<NetObj> object = FindObjectById(objectId);
      if (object == nullptr)
      {
         response->setField(VID_RCC, RCC_INVALID_OBJECT_ID);
         return;
      }
      if (!object->checkAccessRights(session->getUserId(), OBJECT_ACCESS_READ))
      {
         response->setField(VID_RCC, RCC_ACCESS_DENIED);
         return;
      }

      DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
      success = LoadObjectFindings(hdb, objectId, &findings) && LoadObjectSuppressions(hdb, objectId, &suppressions);
      DBConnectionPoolReleaseConnection(hdb);
   }
   else
   {
      wchar_t policyId[MAX_POLICY_ID_LENGTH];
      request.getFieldAsString(VID_POLICY_ID, policyId, MAX_POLICY_ID_LENGTH);
      if (FindPolicy(policyId) == nullptr)
      {
         response->setField(VID_RCC, RCC_INVALID_POLICY_ID);
         return;
      }

      DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
      success = LoadPolicyFindings(hdb, policyId, &findings) && LoadPolicySuppressions(hdb, policyId, &suppressions);
      DBConnectionPoolReleaseConnection(hdb);
   }

   if (success)
   {
      FillFindingList(response, findings, suppressions, session->getUserId(), objectId == 0);
      response->setField(VID_RCC, RCC_SUCCESS);
   }
   else
   {
      response->setField(VID_RCC, RCC_DB_FAILURE);
   }
}

/**
 * Suppress finding source for an object as false positive or remove suppression
 */
static void SetSuppression(const NXCPMessage& request, NXCPMessage *response, ClientSession *session)
{
   shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID));
   if (object == nullptr)
   {
      response->setField(VID_RCC, RCC_INVALID_OBJECT_ID);
      return;
   }

   // Only nodes are evaluated, and only node deletion removes stored suppressions
   if (object->getObjectClass() != OBJECT_NODE)
   {
      response->setField(VID_RCC, RCC_INCOMPATIBLE_OPERATION);
      return;
   }

   wchar_t sourceId[MAX_FINDING_SOURCE_ID_LENGTH], sourceSubId[MAX_FINDING_SOURCE_ID_LENGTH];
   request.getFieldAsString(VID_SOURCE_ID, sourceId, MAX_FINDING_SOURCE_ID_LENGTH);
   request.getFieldAsString(VID_SOURCE_SUB_ID, sourceSubId, MAX_FINDING_SOURCE_ID_LENGTH);
   bool suppress = request.getFieldAsBoolean(VID_SUPPRESSED);
   if (!object->checkAccessRights(session->getUserId(), OBJECT_ACCESS_MODIFY))
   {
      response->setField(VID_RCC, RCC_ACCESS_DENIED);
      session->writeAuditLog(AUDIT_OBJECTS, false, object->getId(), L"Access denied on changing suppression of assessment finding \"%s\"", sourceId);
      return;
   }

   // Suppression is accepted only for a source that exists: a policy, or a vulnerability record known to the server
   int32_t sourceTypeCode = request.getFieldAsInt32(VID_SOURCE_TYPE);
   if ((sourceTypeCode != static_cast<int32_t>(FindingSourceType::POLICY)) && (sourceTypeCode != static_cast<int32_t>(FindingSourceType::ADVISORY)))
   {
      response->setField(VID_RCC, RCC_INVALID_ARGUMENT);
      return;
   }
   FindingSourceType sourceType = static_cast<FindingSourceType>(sourceTypeCode);
   if ((sourceType == FindingSourceType::POLICY) && (FindPolicy(sourceId) == nullptr))
   {
      response->setField(VID_RCC, RCC_INVALID_POLICY_ID);
      return;
   }
   if ((sourceType == FindingSourceType::ADVISORY) && (GetAdvisoryDataset()->findRecord(sourceId) == nullptr))
   {
      response->setField(VID_RCC, RCC_INVALID_ARGUMENT);
      return;
   }

   int32_t componentIndex = request.getFieldAsInt32(VID_COMPONENT_INDEX);
   bool success, changed;
   if (suppress)
   {
      wchar_t *comments = request.getFieldAsString(VID_COMMENTS);
      success = changed = SuppressFinding(object->getId(), componentIndex, sourceType, sourceId, sourceSubId, session->getUserId(), CHECK_NULL_EX(comments));
      MemFree(comments);
   }
   else
   {
      // Finding that is not suppressed is not an error (suppression of all affects entries of a vulnerability record
      // can be removed by request for another entry of the same record), but nothing was changed
      PolicyOperationResult result = UnsuppressFinding(object->getId(), componentIndex, sourceType, sourceId, sourceSubId);
      changed = (result == PolicyOperationResult::SUCCESS);
      success = changed || (result == PolicyOperationResult::NOT_FOUND);
   }
   response->setField(VID_RCC, success ? RCC_SUCCESS : RCC_DB_FAILURE);
   if (changed)
   {
      const wchar_t *sourceName = (sourceType == FindingSourceType::POLICY) ? L"compliance policy" : L"vulnerability record";
      session->writeAuditLog(AUDIT_OBJECTS, true, object->getId(), suppress ? L"Assessment finding of %s \"%s\" suppressed" :
         L"Suppression of assessment finding of %s \"%s\" removed", sourceName, sourceId);
   }
}

/**
 * Dry run: evaluate policy definition against selection of objects (or all objects the policy is applicable to)
 * without storing anything
 */
static void EvaluatePolicy(const NXCPMessage& request, NXCPMessage *response, ClientSession *session)
{
   json_t *definitionJson = GetJsonField(request, VID_POLICY_DEFINITION, response);
   if (definitionJson == nullptr)
      return;

   StringBuffer error;
   unique_ptr<PolicyDefinition> definition(PolicyDefinition::parse(definitionJson, &error));
   json_decref(definitionJson);

   unique_ptr<AssessmentSelection> selection;
   if ((definition != nullptr) && request.isFieldExist(VID_SELECTION))
   {
      json_t *selectionJson = GetJsonField(request, VID_SELECTION, response);
      if (selectionJson == nullptr)
         return;
      selection.reset(AssessmentSelection::parse(selectionJson, &error));
      json_decref(selectionJson);
      if (selection == nullptr)
         definition.reset();
   }

   if (definition == nullptr)
   {
      response->setField(VID_RCC, RCC_INVALID_POLICY_DEFINITION);
      response->setField(VID_ERROR_TEXT, error);
      return;
   }

   DryRunResult result;
   RunPolicyDryRun(*definition, selection.get(), session->getUserId(), &result);
   response->setField(VID_NUM_OBJECTS, result.examined);
   response->setField(VID_NUM_IN_SCOPE, result.inScope);
   response->setField(VID_NUM_PASSED, result.passed);
   response->setField(VID_NUM_FAILED, result.failed);
   response->setField(VID_NUM_NOT_ASSESSABLE, result.notAssessable);
   response->setField(VID_NUM_NOT_EVALUATED, result.notEvaluated);
   response->setField(VID_NUM_ELEMENTS, static_cast<uint32_t>(result.examples.size()));
   uint32_t fieldId = VID_ELEMENT_LIST_BASE;
   for(int i = 0; i < result.examples.size(); i++, fieldId += 0x10)
   {
      const DryRunExample *e = result.examples.get(i);
      response->setField(fieldId, e->objectId);
      response->setField(fieldId + 1, static_cast<int16_t>(e->result));
      response->setField(fieldId + 2, e->reason);
      response->setFieldFromUtf8String(fieldId + 3, e->evidence);
   }
   response->setField(VID_RCC, RCC_SUCCESS);
   session->writeAuditLog(AUDIT_SYSCFG, true, 0, L"Dry run of compliance policy \"%s\" executed", definition->getId());
}

/**
 * Handler for client commands
 */
int ProcessClientCommand(uint32_t command, NXCPMessage *request, ClientSession *session)
{
   if ((command != CMD_GET_COMPLIANCE_POLICIES) && (command != CMD_UPDATE_COMPLIANCE_POLICY) && (command != CMD_DELETE_COMPLIANCE_POLICY) &&
       (command != CMD_UPDATE_POLICY_ASSIGNMENT) && (command != CMD_DELETE_POLICY_ASSIGNMENT) && (command != CMD_GET_ASSESSMENT_FINDINGS) &&
       (command != CMD_SET_FINDING_SUPPRESSION) && (command != CMD_EVALUATE_COMPLIANCE_POLICY))
      return NXMOD_COMMAND_IGNORED;

   NXCPMessage response(CMD_REQUEST_COMPLETED, request->getId());
   if (command == CMD_GET_COMPLIANCE_POLICIES)
   {
      GetPolicies(&response);
   }
   else if (command == CMD_GET_ASSESSMENT_FINDINGS)
   {
      GetFindings(*request, &response, session);
   }
   else if (command == CMD_SET_FINDING_SUPPRESSION)
   {
      SetSuppression(*request, &response, session);
   }
   else if (!session->checkSystemAccessRights(SYSTEM_ACCESS_MANAGE_COMPLIANCE_POLICIES))
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
      session->writeAuditLog(AUDIT_SYSCFG, false, 0, L"Access denied on changing or evaluating compliance policies");
   }
   else if (command == CMD_UPDATE_COMPLIANCE_POLICY)
   {
      UpdatePolicy(*request, &response, session);
   }
   else if (command == CMD_DELETE_COMPLIANCE_POLICY)
   {
      DeletePolicy(*request, &response, session);
   }
   else if (command == CMD_EVALUATE_COMPLIANCE_POLICY)
   {
      EvaluatePolicy(*request, &response, session);
   }
   else if (command == CMD_UPDATE_POLICY_ASSIGNMENT)
   {
      UpdateAssignment(*request, &response, session);
   }
   else
   {
      DeleteAssignment(*request, &response, session);
   }
   session->sendMessage(response);
   return NXMOD_COMMAND_PROCESSED;
}
