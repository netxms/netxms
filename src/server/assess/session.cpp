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
 * Convert result of operation on local advisory rules to request completion code
 */
static uint32_t RuleOperationResultToRCC(PolicyOperationResult result)
{
   switch(result)
   {
      case PolicyOperationResult::SUCCESS:
         return RCC_SUCCESS;
      case PolicyOperationResult::INVALID_DEFINITION:
         return RCC_INVALID_ADVISORY_RULE;
      case PolicyOperationResult::NOT_FOUND:
         return RCC_INVALID_ARGUMENT;
      default:
         return RCC_DB_FAILURE;
   }
}

/**
 * Get JSON document from message field. On failure sets given completion code and error text in response.
 */
static json_t *GetJsonField(const NXCPMessage& request, uint32_t fieldId, uint32_t errorCode, NXCPMessage *response)
{
   char *text = request.getFieldAsUtf8String(fieldId);
   json_error_t error;
   json_t *json = (text != nullptr) ? json_loads(text, 0, &error) : nullptr;
   MemFree(text);
   if (json == nullptr)
   {
      response->setField(VID_RCC, errorCode);
      response->setField(VID_ERROR_TEXT, L"not a valid JSON document");
   }
   return json;
}

/**
 * Set JSON document as message field. Real numbers are written with 15 significant digits, so that a number given
 * as decimal fraction (CVSS score 9.8) is not shown to users with representation error (9.8000000000000007).
 */
static void SetJsonField(NXCPMessage *msg, uint32_t fieldId, json_t *json)
{
   char *text = json_dumps(json, JSON_COMPACT | JSON_REAL_PRECISION(15));
   msg->setFieldFromUtf8String(fieldId, text);
   MemFree(text);
}

/**
 * Get list of policies with assignments and counts of findings on objects accessible by given user
 */
static void GetPolicies(NXCPMessage *response, uint32_t userId)
{
   StringObjectMap<PolicyFindingCounts> counts(Ownership::True);
   if (!GetPolicyFindingCounts(userId, &counts))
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
   json_t *definition = GetJsonField(request, VID_POLICY_DEFINITION, RCC_INVALID_POLICY_DEFINITION, response);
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

   json_t *selection = GetJsonField(request, VID_SELECTION, RCC_INVALID_POLICY_DEFINITION, response);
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
 * Add vulnerability to message (0x20 fields are reserved for one vulnerability):
 *    +0  ID of vulnerability record
 *    +1  record is present in advisory dataset in use
 *    +2  title
 *    +3  revision of the record
 *    +4  highest CVSS score multiplied by 10, -1 if there is no score
 *    +5  CVSS vector of that score
 *    +6  publication time
 *    +7  modification time
 *    +8  record is withdrawn
 *    +9  firmware platforms the vulnerability affects
 *    +10 vulnerability is listed as known exploited
 *    +11 date of that listing
 *    +12 date remediation is due
 *    +13 known to be used in ransomware campaigns
 *    +14 EPSS score (probability of exploitation) multiplied by 100000, -1 if there is no score
 *    +15 EPSS percentile multiplied by 100000, -1 if not set
 *    +16 date of EPSS score
 *    +22 description
 * Fields +17 to +20 are set in list of vulnerabilities (number of objects by state), +21 in vulnerability details
 * (definition of the record).
 */
static void FillVulnerability(NXCPMessage *msg, uint32_t baseId, const wchar_t *id, const AdvisoryData& data)
{
   msg->setField(baseId, id);

   const VulnRecord *record = data.dataset->findRecord(id);
   msg->setField(baseId + 1, record != nullptr);
   if (record != nullptr)
   {
      msg->setField(baseId + 2, record->getTitle());
      msg->setField(baseId + 3, record->getRevision());
      msg->setField(baseId + 4, record->getCvssScore());
      msg->setField(baseId + 5, record->getCvssVector());
      msg->setFieldFromTime(baseId + 6, record->getPublicationTime());
      msg->setFieldFromTime(baseId + 7, record->getModificationTime());
      msg->setField(baseId + 8, record->isWithdrawn());

      StringList platforms;
      for(int i = 0; i < record->getAffects().size(); i++)
      {
         const AffectsEntry *entry = record->getAffects().get(i);
         if (!entry->notAffected && !platforms.contains(entry->platform))
            platforms.add(entry->platform);
      }
      msg->setField(baseId + 9, platforms);
      msg->setFieldFromUtf8String(baseId + 22, record->getDescription());
   }
   else
   {
      msg->setField(baseId + 4, static_cast<int32_t>(-1));
   }

   const VulnEnrichment *enrichment = data.enrichment->find(id);
   if (enrichment != nullptr)
   {
      msg->setField(baseId + 10, enrichment->kev);
      if (enrichment->kev)
      {
         msg->setFieldFromTime(baseId + 11, enrichment->kevAdded);
         msg->setFieldFromTime(baseId + 12, enrichment->kevDue);
         msg->setField(baseId + 13, enrichment->kevRansomware);
      }
      msg->setField(baseId + 14, enrichment->epssScore);
      msg->setField(baseId + 15, enrichment->epssPercentile);
      msg->setFieldFromTime(baseId + 16, enrichment->epssDate);
   }
   else
   {
      msg->setField(baseId + 14, static_cast<int32_t>(-1));
      msg->setField(baseId + 15, static_cast<int32_t>(-1));
   }
}

/**
 * Add findings to message, followed by vulnerabilities that advisory findings in the list refer to. Suppressions
 * should include all suppressions defined for objects the findings belong to.
 */
static void FillFindingList(NXCPMessage *response, const ObjectArray<AssessmentFinding>& findings, const ObjectArray<FindingSuppression>& suppressions, uint32_t userId, bool checkAccess)
{
   AdvisoryData advisoryData = GetAdvisoryData();
   StringList vulnerabilities;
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

      response->setField(fieldId + 18, static_cast<int16_t>(f->confidence));
      response->setField(fieldId + 19, f->priority);
      if (f->sourceType == FindingSourceType::ADVISORY)
      {
         const AffectsEntry *entry = advisoryData.dataset->findEntry(f->sourceId, f->sourceSubId);
         if (entry != nullptr)
         {
            response->setField(fieldId + 20, entry->platform);
            response->setField(fieldId + 21, entry->fixedIn);
         }
         if (!vulnerabilities.contains(f->sourceId))
            vulnerabilities.add(f->sourceId);
      }

      fieldId += 0x20;
      count++;
   }
   response->setField(VID_NUM_ELEMENTS, count);

   fieldId = VID_VULNERABILITY_LIST_BASE;
   for(int i = 0; i < vulnerabilities.size(); i++, fieldId += 0x20)
      FillVulnerability(response, fieldId, vulnerabilities.get(i), advisoryData);
   response->setField(VID_NUM_VULNERABILITIES, static_cast<uint32_t>(vulnerabilities.size()));
}

/**
 * Get findings of an object (if object ID is given), or findings of a vulnerability record (if source type is
 * "advisory") or of a policy for all objects accessible by the user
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
   else if (request.getFieldAsInt32(VID_SOURCE_TYPE) == static_cast<int32_t>(FindingSourceType::ADVISORY))
   {
      // Record that is not in the dataset is not an error: it can still have findings on objects that were not evaluated since it was removed
      wchar_t recordId[MAX_FINDING_SOURCE_ID_LENGTH];
      request.getFieldAsString(VID_SOURCE_ID, recordId, MAX_FINDING_SOURCE_ID_LENGTH);
      DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
      success = LoadSourceFindings(hdb, FindingSourceType::ADVISORY, recordId, &findings) && LoadSourceSuppressions(hdb, FindingSourceType::ADVISORY, recordId, &suppressions);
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
      success = LoadSourceFindings(hdb, FindingSourceType::POLICY, policyId, &findings) && LoadSourceSuppressions(hdb, FindingSourceType::POLICY, policyId, &suppressions);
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
   json_t *definitionJson = GetJsonField(request, VID_POLICY_DEFINITION, RCC_INVALID_POLICY_DEFINITION, response);
   if (definitionJson == nullptr)
      return;

   StringBuffer error;
   unique_ptr<PolicyDefinition> definition(PolicyDefinition::parse(definitionJson, &error));
   json_decref(definitionJson);
   if ((definition != nullptr) && !definition->checkPlatforms(&error))
      definition.reset();

   unique_ptr<AssessmentSelection> selection;
   if ((definition != nullptr) && request.isFieldExist(VID_SELECTION))
   {
      json_t *selectionJson = GetJsonField(request, VID_SELECTION, RCC_INVALID_POLICY_DEFINITION, response);
      if (selectionJson == nullptr)
         return;
      selection.reset(AssessmentSelection::parse(selectionJson, &error));
      json_decref(selectionJson);
      if ((selection == nullptr) || !selection->checkPlatforms(&error))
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
 * Get vulnerabilities that have findings on objects accessible by the user, with number of such objects by state
 */
static void GetVulnerabilities(NXCPMessage *response, ClientSession *session)
{
   StringObjectMap<VulnerabilityExposure> exposure(Ownership::True);
   if (!GetVulnerabilityExposure(session->getUserId(), &exposure))
   {
      response->setField(VID_RCC, RCC_DB_FAILURE);
      return;
   }

   AdvisoryData advisoryData = GetAdvisoryData();
   uint32_t fieldId = VID_VULNERABILITY_LIST_BASE;
   exposure.forEach(
      [response, &advisoryData, &fieldId] (const wchar_t *id, VulnerabilityExposure *e) -> EnumerationCallbackResult
      {
         FillVulnerability(response, fieldId, id, advisoryData);
         response->setField(fieldId + 17, e->exposed);
         response->setField(fieldId + 18, e->possiblyExposed);
         response->setField(fieldId + 19, e->suppressed);
         response->setField(fieldId + 20, e->notExposed);
         fieldId += 0x20;
         return _CONTINUE;
      });
   response->setField(VID_NUM_VULNERABILITIES, static_cast<uint32_t>(exposure.size()));
   response->setField(VID_RCC, RCC_SUCCESS);
}

/**
 * Add advisory rule to message (0x10 fields are reserved for one rule): +0 rule ID, +1 origin, +2 revision,
 * +3 ID of vulnerability record, +4 ID of affects entry, +5 enabled, +6 state within rule set, +7 server can
 * evaluate the condition, +8 why it cannot, +9 definition
 */
static void FillAdvisoryRule(NXCPMessage *msg, uint32_t baseId, const AdvisoryRuleSetMember& member)
{
   const AdvisoryRule& rule = *member.rule;
   msg->setField(baseId, rule.getId());
   msg->setField(baseId + 1, static_cast<int16_t>(rule.getOrigin()));
   msg->setField(baseId + 2, rule.getRevision());
   msg->setField(baseId + 3, rule.getRecordId());
   msg->setField(baseId + 4, rule.getAid());
   msg->setField(baseId + 5, rule.isEnabled());
   msg->setField(baseId + 6, static_cast<int16_t>(member.state));
   msg->setField(baseId + 7, rule.isSupported());
   msg->setField(baseId + 8, rule.getConditionError());
   SetJsonField(msg, baseId + 9, rule.getJson());
}

/**
 * Get vulnerability record with its enrichment and advisory rules that target its affects entries
 */
static void GetVulnerabilityDetails(const NXCPMessage& request, NXCPMessage *response)
{
   wchar_t id[MAX_VULN_RECORD_ID_LENGTH];
   request.getFieldAsString(VID_SOURCE_ID, id, MAX_VULN_RECORD_ID_LENGTH);
   AdvisoryData advisoryData = GetAdvisoryData();
   const VulnRecord *record = advisoryData.dataset->findRecord(id);
   if (record == nullptr)
   {
      response->setField(VID_RCC, RCC_INVALID_ARGUMENT);
      return;
   }

   FillVulnerability(response, VID_VULNERABILITY_LIST_BASE, id, advisoryData);
   SetJsonField(response, VID_VULNERABILITY_LIST_BASE + 21, record->getJson());

   uint32_t fieldId = VID_ELEMENT_LIST_BASE;
   uint32_t count = 0;
   const ObjectArray<AdvisoryRuleSetMember>& members = advisoryData.rules->getMembers();
   for(int i = 0; i < members.size(); i++)
   {
      if (wcscmp(members.get(i)->rule->getRecordId(), id) != 0)
         continue;
      FillAdvisoryRule(response, fieldId, *members.get(i));
      fieldId += 0x10;
      count++;
   }
   response->setField(VID_NUM_ELEMENTS, count);
   response->setField(VID_RCC, RCC_SUCCESS);
}

/**
 * Get all advisory rules (rules of the bundle and local rules) with their state
 */
static void GetAdvisoryRules(NXCPMessage *response)
{
   AdvisoryData advisoryData = GetAdvisoryData();
   const ObjectArray<AdvisoryRuleSetMember>& members = advisoryData.rules->getMembers();
   uint32_t fieldId = VID_ELEMENT_LIST_BASE;
   for(int i = 0; i < members.size(); i++, fieldId += 0x10)
      FillAdvisoryRule(response, fieldId, *members.get(i));
   response->setField(VID_NUM_ELEMENTS, static_cast<uint32_t>(members.size()));
   response->setField(VID_RCC, RCC_SUCCESS);
}

/**
 * Find local rule (or local copy of bundle rule) with given ID in rule set
 */
static shared_ptr<AdvisoryRule> FindLocalRule(const AdvisoryRuleSet& rules, const wchar_t *id)
{
   for(int i = 0; i < rules.getMembers().size(); i++)
   {
      const AdvisoryRuleSetMember *m = rules.getMembers().get(i);
      if (m->rule->isLocal() && !wcscmp(m->rule->getId(), id))
         return m->rule;
   }
   return shared_ptr<AdvisoryRule>();
}

/**
 * Create local advisory rule or replace local rule with the same ID
 */
static void UpdateAdvisoryRule(const NXCPMessage& request, NXCPMessage *response, ClientSession *session)
{
   json_t *definition = GetJsonField(request, VID_RULE_DEFINITION, RCC_INVALID_ADVISORY_RULE, response);
   if (definition == nullptr)
      return;

   String id = json_object_get_string(definition, "rule_id", L"");
   shared_ptr<AdvisoryRule> current = FindLocalRule(*GetAdvisoryData().rules, id);
   StringBuffer error;
   PolicyOperationResult result = UpdateLocalRule(definition, session->getUserId(), &error);
   response->setField(VID_RCC, RuleOperationResultToRCC(result));
   if (result == PolicyOperationResult::SUCCESS)
   {
      if (current == nullptr)
         session->writeAuditLogWithValues(AUDIT_SYSCFG, true, 0, nullptr, definition, L"Local advisory rule \"%s\" created", id.cstr());
      else if (!json_equal(current->getJson(), definition))
         session->writeAuditLogWithValues(AUDIT_SYSCFG, true, 0, current->getJson(), definition, L"Local advisory rule \"%s\" updated", id.cstr());
   }
   else if (result == PolicyOperationResult::INVALID_DEFINITION)
   {
      response->setField(VID_ERROR_TEXT, error);
   }
   json_decref(definition);
}

/**
 * Enable or disable advisory rule (for rule of the bundle local copy with requested state is made)
 */
static void SetAdvisoryRuleState(const NXCPMessage& request, NXCPMessage *response, ClientSession *session)
{
   wchar_t id[MAX_ADVISORY_RULE_ID_LENGTH];
   request.getFieldAsString(VID_RULE_ID, id, MAX_ADVISORY_RULE_ID_LENGTH);
   bool enabled = request.getFieldAsBoolean(VID_ENABLED);
   PolicyOperationResult result = SetRuleEnabled(id, enabled, session->getUserId());
   response->setField(VID_RCC, RuleOperationResultToRCC(result));
   if (result == PolicyOperationResult::SUCCESS)
      session->writeAuditLog(AUDIT_SYSCFG, true, 0, L"Advisory rule \"%s\" %s", id, enabled ? L"enabled" : L"disabled");
}

/**
 * Delete local advisory rule
 */
static void DeleteAdvisoryRule(const NXCPMessage& request, NXCPMessage *response, ClientSession *session)
{
   wchar_t id[MAX_ADVISORY_RULE_ID_LENGTH];
   request.getFieldAsString(VID_RULE_ID, id, MAX_ADVISORY_RULE_ID_LENGTH);
   shared_ptr<AdvisoryRule> current = FindLocalRule(*GetAdvisoryData().rules, id);
   PolicyOperationResult result = DeleteLocalRule(id, session->getUserId());
   response->setField(VID_RCC, RuleOperationResultToRCC(result));
   if (result == PolicyOperationResult::SUCCESS)
      session->writeAuditLogWithValues(AUDIT_SYSCFG, true, 0, (current != nullptr) ? current->getJson() : nullptr, nullptr, L"Local advisory rule \"%s\" deleted", id);
}

/**
 * Add record of bundle import history to message (0x20 fields are reserved for one record): +0 record ID
 * (0 if there is no record), +1 bundle type, +2 publisher, +3 pack ID, +4 sequence number, +5 ID of signing key,
 * +6 creation time, +7 import time, +8 user, +9 imported with rollback protection turned off, +10 imported
 * (false if rejected), +11 number of records, +12 number of records left out as invalid, +13 what was done with
 * enrichment data of the bundle. Field +14 is import report, set when single record is requested.
 */
static void FillBundleRecord(NXCPMessage *msg, uint32_t baseId, const BundleImportRecord& record)
{
   msg->setField(baseId, record.id);
   if (record.id == 0)
      return;
   msg->setField(baseId + 1, static_cast<int16_t>(record.type));
   msg->setField(baseId + 2, record.publisher);
   msg->setField(baseId + 3, record.packId);
   msg->setField(baseId + 4, record.sequence);
   msg->setField(baseId + 5, record.keyId);
   msg->setFieldFromTime(baseId + 6, record.creationTime);
   msg->setFieldFromTime(baseId + 7, record.importTime);
   msg->setField(baseId + 8, record.userId);
   msg->setField(baseId + 9, record.forced);
   msg->setField(baseId + 10, record.imported);
   msg->setField(baseId + 11, record.recordCount);
   msg->setField(baseId + 12, record.skippedCount);
   msg->setField(baseId + 13, static_cast<int16_t>(record.enrichment));
}

/**
 * Add firmware platform to status of advisory data (0x10 fields are reserved for one platform): +0 platform ID,
 * +1 name, +2 vendor ID, +3 vendor name, +4 platform is defined by the bundle (built-in otherwise), +5 enabled
 * (false if version scheme is not known to this server, so nothing is matched), +6 name of version scheme as
 * given by the bundle, +7 number of affects entries in use
 */
static void FillAdvisoryPlatform(NXCPMessage *msg, uint32_t baseId, const wchar_t *id, const AdvisoryDataset& dataset)
{
   msg->setField(baseId, id);
   const wchar_t *vendorId = L"";
   const AdvisoryPlatform *platform = dataset.getPlatforms().get(id);
   if (platform != nullptr)
   {
      msg->setField(baseId + 1, platform->name);
      vendorId = platform->vendor;
      msg->setField(baseId + 4, true);
      msg->setField(baseId + 5, platform->enabled);
      msg->setField(baseId + 6, platform->schemeName);
   }
   else
   {
      const FirmwarePlatform *builtin = FindFirmwarePlatform(id);
      if (builtin != nullptr)
      {
         msg->setField(baseId + 1, builtin->name);
         vendorId = builtin->vendor;
      }
      msg->setField(baseId + 4, false);
      msg->setField(baseId + 5, true);
   }
   msg->setField(baseId + 2, vendorId);
   const AdvisoryVendor *vendor = dataset.getVendors().get(vendorId);
   if (vendor != nullptr)
      msg->setField(baseId + 3, vendor->name);
   const StructArray<AffectsReference> *entries = dataset.getEntriesForPlatform(id);
   msg->setField(baseId + 7, static_cast<int32_t>((entries != nullptr) ? entries->size() : 0));
}

/**
 * Get status of advisory data: bundles the data in use came from (at fixed positions: full bundle, then the
 * bundle enrichment data was taken from), size of the data, and firmware platforms it covers
 */
static void GetAdvisoryDataStatus(NXCPMessage *response)
{
   BundleImportRecord datasetBundle, enrichmentBundle;
   if (!GetLastImportedBundle(BundleType::FULL, L"", &datasetBundle) || !GetEnrichmentSourceBundle(&enrichmentBundle))
   {
      response->setField(VID_RCC, RCC_DB_FAILURE);
      return;
   }
   FillBundleRecord(response, VID_ELEMENT_LIST_BASE, datasetBundle);
   FillBundleRecord(response, VID_ELEMENT_LIST_BASE + 0x20, enrichmentBundle);

   AdvisoryData advisoryData = GetAdvisoryData();
   const AdvisoryDataset& dataset = *advisoryData.dataset;
   response->setField(VID_NUM_VULNERABILITIES, static_cast<int32_t>(dataset.getRecords().size()));
   response->setField(VID_NUM_AFFECTS_ENTRIES, static_cast<int32_t>(dataset.getEntryCount()));
   response->setField(VID_NUM_VENDORS, static_cast<int32_t>(dataset.getVendors().size()));
   response->setField(VID_NUM_RULES, static_cast<int32_t>(advisoryData.rules->getMembers().size()));
   response->setField(VID_NUM_ACTIVE_RULES, static_cast<int32_t>(advisoryData.rules->getActiveCount()));
   response->setField(VID_NUM_ENRICHMENT_RECORDS, static_cast<int32_t>(advisoryData.enrichment->size()));
   response->setField(VID_NUM_KNOWN_EXPLOITED, static_cast<int32_t>(advisoryData.enrichment->getKevCount()));

   // Platforms defined by the bundle, and built-in platforms that affects entries refer to
   StringList platforms = dataset.getPlatforms().keys();
   StringList indexedPlatforms = dataset.getIndexedPlatforms();
   for(int i = 0; i < indexedPlatforms.size(); i++)
   {
      if (!platforms.contains(indexedPlatforms.get(i)))
         platforms.add(indexedPlatforms.get(i));
   }
   platforms.sort();
   uint32_t fieldId = VID_ADVISORY_PLATFORM_LIST_BASE;
   for(int i = 0; i < platforms.size(); i++, fieldId += 0x10)
      FillAdvisoryPlatform(response, fieldId, platforms.get(i), dataset);
   response->setField(VID_NUM_PLATFORMS, static_cast<int32_t>(platforms.size()));
   response->setField(VID_RCC, RCC_SUCCESS);
}

/**
 * Get history of bundle import (latest first), or single record of it with import report if record ID is given
 */
static void GetBundles(const NXCPMessage& request, NXCPMessage *response)
{
   uint32_t recordId = request.getFieldAsUInt32(VID_RECORD_ID);
   if (recordId != 0)
   {
      BundleImportRecord record;
      std::string report;
      if (!GetBundleImportRecord(recordId, &record, &report))
      {
         response->setField(VID_RCC, RCC_DB_FAILURE);
         return;
      }
      if (record.id == 0)
      {
         response->setField(VID_RCC, RCC_INVALID_ARGUMENT);
         return;
      }
      FillBundleRecord(response, VID_ELEMENT_LIST_BASE, record);
      response->setFieldFromUtf8String(VID_ELEMENT_LIST_BASE + 14, report.c_str());
      response->setField(VID_NUM_ELEMENTS, static_cast<uint32_t>(1));
      response->setField(VID_RCC, RCC_SUCCESS);
      return;
   }

   StructArray<BundleImportRecord> history(0, 64);
   if (!GetBundleImportHistory(&history))
   {
      response->setField(VID_RCC, RCC_DB_FAILURE);
      return;
   }
   uint32_t fieldId = VID_ELEMENT_LIST_BASE;
   for(int i = 0; i < history.size(); i++, fieldId += 0x20)
      FillBundleRecord(response, fieldId, *history.get(i));
   response->setField(VID_NUM_ELEMENTS, static_cast<uint32_t>(history.size()));
   response->setField(VID_RCC, RCC_SUCCESS);
}

/**
 * Import bundle received from client and send result of import as second response to the request
 */
static void ImportReceivedBundle(ClientSession *session, uint32_t requestId, const wchar_t *fileName, bool force)
{
   BundleImportOutcome outcome;
   ImportBundle(fileName, force, session->getUserId(), &outcome);
   _wremove(fileName);

   NXCPMessage response(CMD_REQUEST_COMPLETED, requestId);
   response.setField(VID_IS_VERIFIED, outcome.verified);
   response.setField(VID_ERROR_TEXT, outcome.message);
   if (outcome.verified)
   {
      response.setField(VID_PUBLISHER_CHANGED, outcome.publisherChanged);

      // Record is missing only if it could not be written; what is known from the bundle itself is sent then
      BundleImportRecord record;
      std::string report;
      if (!GetBundleImportRecord(outcome.historyRecordId, &record, &report) || (record.id == 0))
      {
         memset(&record, 0, sizeof(BundleImportRecord));
         record.type = outcome.type;
         wcslcpy(record.publisher, outcome.publisher, MAX_BUNDLE_PUBLISHER_LENGTH);
         record.sequence = outcome.sequence;
         response.setField(VID_ELEMENT_LIST_BASE + 1, static_cast<int16_t>(record.type));
         response.setField(VID_ELEMENT_LIST_BASE + 2, record.publisher);
         response.setField(VID_ELEMENT_LIST_BASE + 4, record.sequence);
      }
      else
      {
         FillBundleRecord(&response, VID_ELEMENT_LIST_BASE, record);
         response.setFieldFromUtf8String(VID_ELEMENT_LIST_BASE + 14, report.c_str());
      }

      if (outcome.imported)
      {
         session->writeAuditLog(AUDIT_SYSCFG, true, 0, L"Assessment bundle of type \"%s\" of publisher \"%s\" with sequence number " INT64_FMT L" imported%s",
            BundleTypeName(outcome.type), outcome.publisher, outcome.sequence, force ? L" with rollback protection turned off" : L"");
      }
      else
      {
         session->writeAuditLog(AUDIT_SYSCFG, false, 0, L"Assessment bundle of type \"%s\" of publisher \"%s\" with sequence number " INT64_FMT L" rejected (%s)",
            BundleTypeName(outcome.type), outcome.publisher, outcome.sequence, outcome.message.cstr());
      }
   }
   else
   {
      session->writeAuditLog(AUDIT_SYSCFG, false, 0, L"File offered for import as assessment bundle is not accepted (%s)", outcome.message.cstr());
   }
   response.setField(VID_RCC, RCC_SUCCESS);
   session->sendMessage(response);
}

/**
 * Import bundle: prepare for receiving bundle file from client. Import is done when file is received, and its
 * result is sent as one more response to this request.
 */
static void StartBundleImport(const NXCPMessage& request, NXCPMessage *response, ClientSession *session)
{
   wchar_t fileName[MAX_PATH];
   nx_swprintf(fileName, MAX_PATH, L"%s" FS_PATH_SEPARATOR L"assess-bundle-%s", g_netxmsdDataDir, uuid::generate().toString().cstr());

   uint32_t requestId = request.getId();
   bool force = request.getFieldAsBoolean(VID_FORCE_IMPORT);
   bool success = session->receiveFile(requestId, fileName,
      [session, requestId, force] (const wchar_t *fileName, bool success) -> void
      {
         if (success)
            ImportReceivedBundle(session, requestId, fileName, force);
      });
   response->setField(VID_RCC, success ? RCC_SUCCESS : RCC_IO_ERROR);
}

/**
 * Convert result of operation on trust store to request completion code
 */
static uint32_t TrustStoreResultToRCC(TrustStoreResult result)
{
   switch(result)
   {
      case TrustStoreResult::SUCCESS:
         return RCC_SUCCESS;
      case TrustStoreResult::INVALID_KEY:
         return RCC_INVALID_PUBLIC_KEY;
      case TrustStoreResult::ALREADY_EXISTS:
         return RCC_KEY_ALREADY_EXISTS;
      case TrustStoreResult::INVALID_PUBLISHER:
      case TrustStoreResult::NOT_FOUND:
         return RCC_INVALID_ARGUMENT;
      default:
         return RCC_DB_FAILURE;
   }
}

/**
 * Get keys trusted for signatures of bundles (0x10 fields are reserved for one key): +0 key ID, +1 publisher,
 * +2 public key (base64 encoded), +3 enabled, +4 user that added the key, +5 time when key was added
 */
static void GetTrustedKeys(NXCPMessage *response)
{
   StructArray<TrustedKey> keys(0, 16);
   if (!GetTrustedKeys(&keys))
   {
      response->setField(VID_RCC, RCC_DB_FAILURE);
      return;
   }

   uint32_t fieldId = VID_ELEMENT_LIST_BASE;
   for(int i = 0; i < keys.size(); i++, fieldId += 0x10)
   {
      const TrustedKey *key = keys.get(i);
      char publicKey[64];
      base64_encode(reinterpret_cast<const char*>(key->publicKey), ED25519_KEY_SIZE, publicKey, sizeof(publicKey));
      response->setField(fieldId, key->keyId);
      response->setField(fieldId + 1, key->publisher);
      response->setFieldFromMBString(fieldId + 2, publicKey);
      response->setField(fieldId + 3, key->enabled);
      response->setField(fieldId + 4, key->createdBy);
      response->setFieldFromTime(fieldId + 5, key->creationTime);
   }
   response->setField(VID_NUM_ELEMENTS, static_cast<uint32_t>(keys.size()));
   response->setField(VID_RCC, RCC_SUCCESS);
}

/**
 * Add key to trust store
 */
static void AddTrustedKey(const NXCPMessage& request, NXCPMessage *response, ClientSession *session)
{
   wchar_t publisher[256], publicKey[256], keyId[BUNDLE_KEY_ID_LENGTH + 1];
   request.getFieldAsString(VID_PUBLISHER, publisher, 256);
   request.getFieldAsString(VID_PUBLIC_KEY, publicKey, 256);
   TrustStoreResult result = AddTrustedKey(publisher, publicKey, session->getUserId(), keyId);
   response->setField(VID_RCC, TrustStoreResultToRCC(result));
   if (result == TrustStoreResult::SUCCESS)
   {
      response->setField(VID_KEY_ID, keyId);
      session->writeAuditLog(AUDIT_SYSCFG, true, 0, L"Key %s of publisher \"%s\" added to trust store of assessment bundles", keyId, publisher);
   }
}

/**
 * Enable, disable or delete key in trust store
 */
static void ChangeTrustedKey(uint32_t command, const NXCPMessage& request, NXCPMessage *response, ClientSession *session)
{
   wchar_t keyId[BUNDLE_KEY_ID_LENGTH + 1];
   request.getFieldAsString(VID_KEY_ID, keyId, BUNDLE_KEY_ID_LENGTH + 1);
   wcslwr(keyId);
   if (command == CMD_DELETE_TRUSTED_BUNDLE_KEY)
   {
      TrustStoreResult result = DeleteTrustedKey(keyId, session->getUserId());
      response->setField(VID_RCC, TrustStoreResultToRCC(result));
      if (result == TrustStoreResult::SUCCESS)
         session->writeAuditLog(AUDIT_SYSCFG, true, 0, L"Key %s deleted from trust store of assessment bundles", keyId);
   }
   else
   {
      bool enabled = request.getFieldAsBoolean(VID_ENABLED);
      TrustStoreResult result = SetTrustedKeyState(keyId, enabled, session->getUserId());
      response->setField(VID_RCC, TrustStoreResultToRCC(result));
      if (result == TrustStoreResult::SUCCESS)
         session->writeAuditLog(AUDIT_SYSCFG, true, 0, L"Key %s in trust store of assessment bundles %s", keyId, enabled ? L"enabled" : L"disabled");
   }
}

/**
 * Handler for client commands
 */
int ProcessClientCommand(uint32_t command, NXCPMessage *request, ClientSession *session)
{
   bool managementCommand;   // Requires system access right "manage compliance policies"
   switch(command)
   {
      case CMD_GET_COMPLIANCE_POLICIES:
      case CMD_GET_ASSESSMENT_FINDINGS:
      case CMD_SET_FINDING_SUPPRESSION:
      case CMD_GET_VULNERABILITIES:
      case CMD_GET_VULNERABILITY_DETAILS:
      case CMD_GET_ADVISORY_RULES:
      case CMD_GET_ADVISORY_DATA_STATUS:
         managementCommand = false;
         break;
      case CMD_UPDATE_COMPLIANCE_POLICY:
      case CMD_DELETE_COMPLIANCE_POLICY:
      case CMD_EVALUATE_COMPLIANCE_POLICY:
      case CMD_UPDATE_POLICY_ASSIGNMENT:
      case CMD_DELETE_POLICY_ASSIGNMENT:
      case CMD_UPDATE_ADVISORY_RULE:
      case CMD_SET_ADVISORY_RULE_STATE:
      case CMD_DELETE_ADVISORY_RULE:
      case CMD_GET_ASSESSMENT_BUNDLES:
      case CMD_IMPORT_ASSESSMENT_BUNDLE:
      case CMD_GET_TRUSTED_BUNDLE_KEYS:
      case CMD_ADD_TRUSTED_BUNDLE_KEY:
      case CMD_SET_TRUSTED_BUNDLE_KEY_STATE:
      case CMD_DELETE_TRUSTED_BUNDLE_KEY:
         managementCommand = true;
         break;
      default:
         return NXMOD_COMMAND_IGNORED;
   }

   NXCPMessage response(CMD_REQUEST_COMPLETED, request->getId());
   if (managementCommand && !session->checkSystemAccessRights(SYSTEM_ACCESS_MANAGE_COMPLIANCE_POLICIES))
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
      session->writeAuditLog(AUDIT_SYSCFG, false, 0, L"Access denied on managing compliance policies, advisory rules or assessment bundles");
      session->sendMessage(response);
      return NXMOD_COMMAND_PROCESSED;
   }

   switch(command)
   {
      case CMD_GET_COMPLIANCE_POLICIES:
         GetPolicies(&response, session->getUserId());
         break;
      case CMD_GET_ASSESSMENT_FINDINGS:
         GetFindings(*request, &response, session);
         break;
      case CMD_SET_FINDING_SUPPRESSION:
         SetSuppression(*request, &response, session);
         break;
      case CMD_UPDATE_COMPLIANCE_POLICY:
         UpdatePolicy(*request, &response, session);
         break;
      case CMD_DELETE_COMPLIANCE_POLICY:
         DeletePolicy(*request, &response, session);
         break;
      case CMD_EVALUATE_COMPLIANCE_POLICY:
         EvaluatePolicy(*request, &response, session);
         break;
      case CMD_UPDATE_POLICY_ASSIGNMENT:
         UpdateAssignment(*request, &response, session);
         break;
      case CMD_DELETE_POLICY_ASSIGNMENT:
         DeleteAssignment(*request, &response, session);
         break;
      case CMD_GET_VULNERABILITIES:
         GetVulnerabilities(&response, session);
         break;
      case CMD_GET_VULNERABILITY_DETAILS:
         GetVulnerabilityDetails(*request, &response);
         break;
      case CMD_GET_ADVISORY_RULES:
         GetAdvisoryRules(&response);
         break;
      case CMD_UPDATE_ADVISORY_RULE:
         UpdateAdvisoryRule(*request, &response, session);
         break;
      case CMD_SET_ADVISORY_RULE_STATE:
         SetAdvisoryRuleState(*request, &response, session);
         break;
      case CMD_DELETE_ADVISORY_RULE:
         DeleteAdvisoryRule(*request, &response, session);
         break;
      case CMD_GET_ADVISORY_DATA_STATUS:
         GetAdvisoryDataStatus(&response);
         break;
      case CMD_GET_ASSESSMENT_BUNDLES:
         GetBundles(*request, &response);
         break;
      case CMD_IMPORT_ASSESSMENT_BUNDLE:
         StartBundleImport(*request, &response, session);
         break;
      case CMD_GET_TRUSTED_BUNDLE_KEYS:
         GetTrustedKeys(&response);
         break;
      case CMD_ADD_TRUSTED_BUNDLE_KEY:
         AddTrustedKey(*request, &response, session);
         break;
      default:
         ChangeTrustedKey(command, *request, &response, session);
         break;
   }
   session->sendMessage(response);
   return NXMOD_COMMAND_PROCESSED;
}
