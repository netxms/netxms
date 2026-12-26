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
** File: webapi.cpp
**
**/

#include "assess.h"

/*
 * Documents of policies, rules and vulnerability records are shared between threads, and reference counts of JSON
 * values may be not atomic, so only copies of those documents are placed into responses.
 */

/**
 * Create JSON value for date kept as start of the day in UTC (null if date is not set)
 */
static json_t *AdvisoryDateToJson(time_t date)
{
   return (date != 0) ? json_string_t(FormatAdvisoryDate(date)) : json_null();
}

/**
 * Create JSON object for vulnerability: summary of vulnerability record (only ID if record is not in the
 * dataset in use) with its enrichment
 */
static json_t *VulnerabilityToJson(const wchar_t *id, const AdvisoryData& data)
{
   json_t *json = json_object();
   json_object_set_new(json, "id", json_string_t(id));

   const VulnRecord *record = data.dataset->findRecord(id);
   json_object_set_new(json, "known", json_boolean(record != nullptr));
   json_t *platforms = json_array();
   if (record != nullptr)
   {
      json_object_set_new(json, "title", json_string_t(record->getTitle()));
      json_object_set_new(json, "description", (*record->getDescription() != 0) ? json_string(record->getDescription()) : json_null());
      json_object_set_new(json, "revision", json_integer(record->getRevision()));
      json_object_set_new(json, "cvssScore", (record->getCvssScore() >= 0) ? json_real(record->getCvssScore() / 10.0) : json_null());
      json_object_set_new(json, "cvssVector", (*record->getCvssVector() != 0) ? json_string_t(record->getCvssVector()) : json_null());
      json_object_set_new(json, "published", json_time_string(record->getPublicationTime()));
      json_object_set_new(json, "modified", json_time_string(record->getModificationTime()));
      json_object_set_new(json, "withdrawn", json_boolean(record->isWithdrawn()));

      StringList platformIds;
      for(int i = 0; i < record->getAffects().size(); i++)
      {
         const AffectsEntry *entry = record->getAffects().get(i);
         if (!entry->notAffected && !platformIds.contains(entry->platform))
         {
            platformIds.add(entry->platform);
            json_array_append_new(platforms, json_string_t(entry->platform));
         }
      }
   }
   else
   {
      json_object_set_new(json, "title", json_string(""));
      json_object_set_new(json, "description", json_null());
      json_object_set_new(json, "revision", json_integer(0));
      json_object_set_new(json, "cvssScore", json_null());
      json_object_set_new(json, "cvssVector", json_null());
      json_object_set_new(json, "published", json_null());
      json_object_set_new(json, "modified", json_null());
      json_object_set_new(json, "withdrawn", json_false());
   }
   json_object_set_new(json, "platforms", platforms);

   const VulnEnrichment *enrichment = data.enrichment->find(id);
   if ((enrichment != nullptr) && enrichment->kev)
   {
      json_t *kev = json_object();
      json_object_set_new(kev, "added", AdvisoryDateToJson(enrichment->kevAdded));
      json_object_set_new(kev, "due", AdvisoryDateToJson(enrichment->kevDue));
      json_object_set_new(kev, "ransomware", json_boolean(enrichment->kevRansomware));
      json_object_set_new(json, "knownExploited", kev);
   }
   else
   {
      json_object_set_new(json, "knownExploited", json_null());
   }
   if ((enrichment != nullptr) && (enrichment->epssScore >= 0))
   {
      json_t *epss = json_object();
      json_object_set_new(epss, "score", json_real(static_cast<double>(enrichment->epssScore) / EPSS_SCALE));
      json_object_set_new(epss, "percentile", (enrichment->epssPercentile >= 0) ? json_real(static_cast<double>(enrichment->epssPercentile) / EPSS_SCALE) : json_null());
      json_object_set_new(epss, "date", AdvisoryDateToJson(enrichment->epssDate));
      json_object_set_new(json, "epss", epss);
   }
   else
   {
      json_object_set_new(json, "epss", json_null());
   }
   return json;
}

/**
 * Create JSON object for advisory rule
 */
static json_t *AdvisoryRuleToJson(const AdvisoryRuleSetMember& member)
{
   static const char *originNames[] = { "bundle", "local", "local-copy" };
   static const char *stateNames[] = { "active", "disabled", "replaced", "no-target" };

   const AdvisoryRule& rule = *member.rule;
   json_t *json = json_object();
   json_object_set_new(json, "id", json_string_t(rule.getId()));
   json_object_set_new(json, "origin", json_string(originNames[static_cast<int>(rule.getOrigin())]));
   json_object_set_new(json, "revision", json_integer(rule.getRevision()));
   json_object_set_new(json, "vulnerabilityId", json_string_t(rule.getRecordId()));
   json_object_set_new(json, "affectsEntryId", json_string_t(rule.getAid()));
   json_object_set_new(json, "enabled", json_boolean(rule.isEnabled()));
   json_object_set_new(json, "state", json_string(stateNames[static_cast<int>(member.state)]));
   json_object_set_new(json, "supported", json_boolean(rule.isSupported()));
   json_object_set_new(json, "conditionError", rule.isSupported() ? json_null() : json_string_t(rule.getConditionError()));
   json_object_set_new(json, "definition", json_deep_copy(rule.getJson()));
   return json;
}

/**
 * Create JSON object for finding
 */
static json_t *FindingToJson(const FindingDetails& d, const AdvisoryData& advisoryData)
{
   json_t *json = json_object();
   json_object_set_new(json, "id", json_integer(d.finding.id));
   json_object_set_new(json, "objectId", json_integer(d.finding.objectId));
   json_object_set_new(json, "componentIndex", json_integer(d.finding.componentIndex));
   json_object_set_new(json, "sourceType", json_string_t(FindingSourceTypeName(d.finding.sourceType)));
   json_object_set_new(json, "sourceId", json_string_t(d.finding.sourceId));
   json_object_set_new(json, "sourceSubId", json_string_t(d.finding.sourceSubId));
   json_object_set_new(json, "title", json_string_t(d.title));
   json_object_set_new(json, "state", json_string_t(FindingStateName(d.state)));
   json_object_set_new(json, "result", json_string_t(FindingResultName(d.finding.result)));
   json_object_set_new(json, "reason", d.reason.isEmpty() ? json_null() : json_string_t(d.reason));
   json_object_set_new(json, "severity", json_string(PolicySeverityName(d.finding.severity)));
   json_object_set_new(json, "confidence", json_string_t(FindingConfidenceName(d.finding.confidence)));
   json_object_set_new(json, "priority", json_integer(d.finding.priority));
   if (d.finding.sourceType == FindingSourceType::ADVISORY)
   {
      json_object_set_new(json, "platform", !d.platform.isEmpty() ? json_string_t(d.platform) : json_null());
      json_object_set_new(json, "fixedVersions", d.fixedVersions.toJson());
      json_object_set_new(json, "vulnerability", VulnerabilityToJson(d.finding.sourceId, advisoryData));
   }
   else
   {
      json_object_set_new(json, "platform", json_null());
      json_object_set_new(json, "fixedVersions", json_array());
      json_object_set_new(json, "vulnerability", json_null());
   }

   json_error_t error;
   json_t *evidence = json_loads(d.finding.evidence.c_str(), 0, &error);
   json_object_set_new(json, "evidence", (evidence != nullptr) ? evidence : json_array());

   json_object_set_new(json, "firstSeen", json_time_string(d.finding.firstSeen));
   json_object_set_new(json, "lastChanged", json_time_string(d.finding.lastChanged));
   json_object_set_new(json, "lastEvaluated", json_time_string(d.finding.lastEvaluated));

   if (d.suppressionDefined)
   {
      json_t *suppression = json_object();
      json_object_set_new(suppression, "userId", json_integer(d.suppressionUserId));
      json_object_set_new(suppression, "time", json_time_string(d.suppressionTime));
      json_object_set_new(suppression, "comments", json_string_t(d.suppressionComments));
      json_object_set_new(json, "suppression", suppression);
   }
   else
   {
      json_object_set_new(json, "suppression", json_null());
   }
   return json;
}

/**
 * Create JSON object for policy assignment
 */
static json_t *AssignmentToJson(const PolicyAssignment& a)
{
   json_t *json = json_object();
   json_object_set_new(json, "id", json_integer(a.id));
   json_object_set_new(json, "selection", json_deep_copy(a.selectionJson));
   json_object_set_new(json, "severityOverride", (a.severityOverride != -1) ? json_string(PolicySeverityName(a.severityOverride)) : json_null());
   json_object_set_new(json, "enabled", json_boolean(a.enabled));
   json_object_set_new(json, "createdBy", json_integer(a.createdBy));
   return json;
}

/**
 * Create JSON object for policy
 */
static json_t *PolicyToJson(const Policy& policy, const PolicyFindingCounts *counts)
{
   static const PolicyFindingCounts noFindings;
   if (counts == nullptr)
      counts = &noFindings;

   json_t *json = json_object();
   json_object_set_new(json, "id", json_string_t(policy.getId()));
   json_object_set_new(json, "enabled", json_boolean(policy.isEnabled()));
   json_object_set_new(json, "definition", json_deep_copy(policy.getDefinition().getJson()));

   json_t *assignments = json_array();
   for(int i = 0; i < policy.getAssignments().size(); i++)
      json_array_append_new(assignments, AssignmentToJson(*policy.getAssignments().get(i)));
   json_object_set_new(json, "assignments", assignments);

   json_t *findings = json_object();
   json_object_set_new(findings, "total", json_integer(counts->total));
   json_object_set_new(findings, "compliant", json_integer(counts->compliant));
   json_object_set_new(findings, "violations", json_integer(counts->violations));
   json_object_set_new(findings, "notAssessable", json_integer(counts->notAssessable));
   json_object_set_new(findings, "suppressed", json_integer(counts->suppressed));
   json_object_set_new(json, "findings", findings);
   return json;
}

/**
 * Handler for GET /v1/objects/:object-id/assessment-findings
 */
static int H_ObjectFindings(Context *context)
{
   uint32_t objectId = context->getPlaceholderValueAsUInt32(L"object-id");
   if (objectId == 0)
      return 400;

   shared_ptr<NetObj> object = FindObjectById(objectId);
   if ((object == nullptr) || object->isDeleted())
      return 404;

   if (!object->checkAccessRights(context->getUserId(), OBJECT_ACCESS_READ))
      return 403;

   ObjectArray<FindingDetails> details(0, 32, Ownership::True);
   if (!LoadObjectFindingDetails(objectId, &details))
      return 500;

   AdvisoryData advisoryData = GetAdvisoryData();
   json_t *output = json_array();
   for(int i = 0; i < details.size(); i++)
      json_array_append_new(output, FindingToJson(*details.get(i), advisoryData));
   context->setResponseData(output);
   json_decref(output);
   return 200;
}

/**
 * Find finding with given ID in the list. Returns nullptr if there is no such finding.
 */
static const FindingDetails *FindFindingById(const ObjectArray<FindingDetails>& details, int64_t id)
{
   for(int i = 0; i < details.size(); i++)
   {
      if (details.get(i)->finding.id == id)
         return details.get(i);
   }
   return nullptr;
}

/**
 * Get finding that request for change of suppression refers to, and check that user is allowed to change it.
 * Returns HTTP response code, 200 if the change can be made.
 */
static int GetFindingForSuppressionChange(Context *context, AssessmentFinding *finding)
{
   uint32_t objectId = context->getPlaceholderValueAsUInt32(L"object-id");
   const wchar_t *idText = context->getPlaceholderValue(L"finding-id");
   if ((objectId == 0) || (idText == nullptr))
      return 400;

   wchar_t *eptr;
   int64_t findingId = wcstoll(idText, &eptr, 10);
   if ((findingId <= 0) || (*eptr != 0))
      return 400;

   shared_ptr<NetObj> object = FindObjectById(objectId);
   if ((object == nullptr) || object->isDeleted())
      return 404;

   if (!object->checkAccessRights(context->getUserId(), OBJECT_ACCESS_READ | OBJECT_ACCESS_MODIFY))
   {
      context->writeAuditLog(AUDIT_OBJECTS, false, objectId, L"Access denied on changing suppression of assessment finding [" INT64_FMT L"]", findingId);
      return 403;
   }

   ObjectArray<FindingDetails> details(0, 32, Ownership::True);
   if (!LoadObjectFindingDetails(objectId, &details))
      return 500;

   const FindingDetails *d = FindFindingById(details, findingId);
   if (d == nullptr)
      return 404;

   *finding = d->finding;
   return 200;
}

/**
 * Get name of finding source for audit log
 */
static inline const wchar_t *AuditSourceName(const AssessmentFinding& finding)
{
   return (finding.sourceType == FindingSourceType::POLICY) ? L"compliance policy" : L"vulnerability record";
}

/**
 * Handler for PUT /v1/objects/:object-id/assessment-findings/:finding-id/suppression
 */
static int H_SuppressFinding(Context *context)
{
   if (context->getRequestDataSize() > 0)
   {
      json_t *request = context->getRequestDocument();
      if (!json_is_object(request))
         return 400;
      json_t *value = json_object_get(request, "comments");
      if ((value != nullptr) && !json_is_string(value) && !json_is_null(value))
         return 400;
   }

   AssessmentFinding finding;
   int responseCode = GetFindingForSuppressionChange(context, &finding);
   if (responseCode != 200)
      return responseCode;

   // Finding can refer to a source that does not exist anymore until its object is evaluated again
   if ((finding.sourceType == FindingSourceType::POLICY) ? (FindPolicy(finding.sourceId) == nullptr) : (GetAdvisoryDataset()->findRecord(finding.sourceId) == nullptr))
      return 409;

   if (!SuppressFinding(finding.objectId, finding.componentIndex, finding.sourceType, finding.sourceId, finding.sourceSubId, context->getUserId(),
            json_object_get_string(context->getRequestDocument(), "comments", L"")))
      return 500;
   context->writeAuditLog(AUDIT_OBJECTS, true, finding.objectId, L"Assessment finding of %s \"%s\" suppressed", AuditSourceName(finding), finding.sourceId);

   ObjectArray<FindingDetails> details(0, 32, Ownership::True);
   if (!LoadObjectFindingDetails(finding.objectId, &details))
      return 500;

   const FindingDetails *updated = FindFindingById(details, finding.id);
   if (updated == nullptr)
      return 404;   // Deleted by evaluation that was running at the same time

   json_t *output = FindingToJson(*updated, GetAdvisoryData());
   context->setResponseData(output);
   json_decref(output);
   return 200;
}

/**
 * Handler for DELETE /v1/objects/:object-id/assessment-findings/:finding-id/suppression
 */
static int H_UnsuppressFinding(Context *context)
{
   AssessmentFinding finding;
   int responseCode = GetFindingForSuppressionChange(context, &finding);
   if (responseCode != 200)
      return responseCode;

   switch(UnsuppressFinding(finding.objectId, finding.componentIndex, finding.sourceType, finding.sourceId, finding.sourceSubId))
   {
      case PolicyOperationResult::SUCCESS:
         context->writeAuditLog(AUDIT_OBJECTS, true, finding.objectId, L"Suppression of assessment finding of %s \"%s\" removed", AuditSourceName(finding), finding.sourceId);
         return 204;
      case PolicyOperationResult::NOT_FOUND:
         return 204;   // Finding is not suppressed, which is what was requested
      default:
         return 500;
   }
}

/**
 * Create JSON array of findings, leaving out findings of objects that are not accessible by the user
 */
static json_t *AccessibleFindingsToJson(const ObjectArray<FindingDetails>& details, uint32_t userId)
{
   AdvisoryData advisoryData = GetAdvisoryData();
   json_t *output = json_array();
   for(int i = 0; i < details.size(); i++)
   {
      const FindingDetails *d = details.get(i);
      shared_ptr<NetObj> object = FindObjectById(d->finding.objectId);
      if ((object != nullptr) && object->checkAccessRights(userId, OBJECT_ACCESS_READ))
         json_array_append_new(output, FindingToJson(*d, advisoryData));
   }
   return output;
}

/**
 * Handler for GET /v1/compliance-policies
 */
static int H_Policies(Context *context)
{
   StringObjectMap<PolicyFindingCounts> counts(Ownership::True);
   if (!GetPolicyFindingCounts(context->getUserId(), &counts))
      return 500;

   unique_ptr<SharedObjectArray<Policy>> policies = GetPolicies();
   json_t *output = json_array();
   for(int i = 0; i < policies->size(); i++)
      json_array_append_new(output, PolicyToJson(*policies->get(i), counts.get(policies->get(i)->getId())));
   context->setResponseData(output);
   json_decref(output);
   return 200;
}

/**
 * Handler for GET /v1/compliance-policies/:policy-id
 */
static int H_PolicyDetails(Context *context)
{
   shared_ptr<Policy> policy = FindPolicy(context->getPlaceholderValue(L"policy-id"));
   if (policy == nullptr)
      return 404;

   StringObjectMap<PolicyFindingCounts> counts(Ownership::True);
   if (!GetPolicyFindingCounts(context->getUserId(), &counts))
      return 500;

   json_t *output = PolicyToJson(*policy, counts.get(policy->getId()));
   context->setResponseData(output);
   json_decref(output);
   return 200;
}

/**
 * Handler for GET /v1/compliance-policies/:policy-id/findings
 */
static int H_PolicyFindings(Context *context)
{
   shared_ptr<Policy> policy = FindPolicy(context->getPlaceholderValue(L"policy-id"));
   if (policy == nullptr)
      return 404;

   ObjectArray<FindingDetails> details(0, 256, Ownership::True);
   if (!LoadSourceFindingDetails(FindingSourceType::POLICY, policy->getId(), &details))
      return 500;

   json_t *output = AccessibleFindingsToJson(details, context->getUserId());
   context->setResponseData(output);
   json_decref(output);
   return 200;
}

/**
 * Handler for GET /v1/vulnerabilities
 */
static int H_Vulnerabilities(Context *context)
{
   StringObjectMap<VulnerabilityExposure> exposure(Ownership::True);
   if (!GetVulnerabilityExposure(context->getUserId(), &exposure))
      return 500;

   AdvisoryData advisoryData = GetAdvisoryData();
   json_t *output = json_array();
   exposure.forEach(
      [output, &advisoryData] (const wchar_t *id, VulnerabilityExposure *e) -> EnumerationCallbackResult
      {
         json_t *vulnerability = VulnerabilityToJson(id, advisoryData);
         json_t *counts = json_object();
         json_object_set_new(counts, "exposed", json_integer(e->exposed));
         json_object_set_new(counts, "possiblyExposed", json_integer(e->possiblyExposed));
         json_object_set_new(counts, "suppressed", json_integer(e->suppressed));
         json_object_set_new(counts, "notExposed", json_integer(e->notExposed));
         json_object_set_new(vulnerability, "objects", counts);
         json_array_append_new(output, vulnerability);
         return _CONTINUE;
      });
   context->setResponseData(output);
   json_decref(output);
   return 200;
}

/**
 * Handler for GET /v1/vulnerabilities/:vulnerability-id
 */
static int H_VulnerabilityDetails(Context *context)
{
   const wchar_t *id = context->getPlaceholderValue(L"vulnerability-id");
   AdvisoryData advisoryData = GetAdvisoryData();
   const VulnRecord *record = (id != nullptr) ? advisoryData.dataset->findRecord(id) : nullptr;
   if (record == nullptr)
      return 404;

   json_t *output = VulnerabilityToJson(id, advisoryData);
   json_object_set_new(output, "definition", json_deep_copy(record->getJson()));
   json_t *rules = json_array();
   const ObjectArray<AdvisoryRuleSetMember>& members = advisoryData.rules->getMembers();
   for(int i = 0; i < members.size(); i++)
   {
      if (!wcscmp(members.get(i)->rule->getRecordId(), id))
         json_array_append_new(rules, AdvisoryRuleToJson(*members.get(i)));
   }
   json_object_set_new(output, "rules", rules);
   context->setResponseData(output);
   json_decref(output);
   return 200;
}

/**
 * Handler for GET /v1/vulnerabilities/:vulnerability-id/findings
 */
static int H_VulnerabilityFindings(Context *context)
{
   const wchar_t *id = context->getPlaceholderValue(L"vulnerability-id");
   if ((id == nullptr) || (GetAdvisoryDataset()->findRecord(id) == nullptr))
      return 404;

   ObjectArray<FindingDetails> details(0, 256, Ownership::True);
   if (!LoadSourceFindingDetails(FindingSourceType::ADVISORY, id, &details))
      return 500;

   json_t *output = AccessibleFindingsToJson(details, context->getUserId());
   context->setResponseData(output);
   json_decref(output);
   return 200;
}

/**
 * Check that user can manage compliance policies, advisory rules, assessment bundles and trust store. Access
 * denial is written to audit log.
 */
static bool CheckManagementAccess(Context *context)
{
   if (context->checkSystemAccessRights(SYSTEM_ACCESS_MANAGE_COMPLIANCE_POLICIES))
      return true;
   context->writeAuditLog(AUDIT_SYSCFG, false, 0, L"Access denied on managing compliance policies, advisory rules or assessment bundles");
   return false;
}

/**
 * Get request document that should be JSON object. Sets error response and returns nullptr if it is not.
 */
static json_t *GetRequestObject(Context *context)
{
   json_t *request = context->getRequestDocument();
   if (!json_is_object(request))
   {
      context->setErrorResponse("Request body should be a JSON object");
      return nullptr;
   }
   return request;
}

/**
 * Get optional JSON object property of request. Returns false and sets error response if property is present
 * and is not an object.
 */
static bool GetObjectProperty(Context *context, json_t *request, const char *name, json_t **value)
{
   *value = json_object_get(request, name);
   if ((*value == nullptr) || json_is_object(*value))
      return true;
   char reason[128];
   snprintf(reason, sizeof(reason), "Property \"%s\" should be a JSON object", name);
   context->setErrorResponse(reason);
   return false;
}

/**
 * Read optional boolean property of request. Returns false and sets error response if property is present and
 * is not a boolean.
 */
static bool GetBooleanProperty(Context *context, json_t *request, const char *name, bool *value)
{
   if (json_object_update_boolean(request, name, value))
      return true;
   char reason[128];
   snprintf(reason, sizeof(reason), "Property \"%s\" should be a boolean", name);
   context->setErrorResponse(reason);
   return false;
}

/**
 * Convert failed result of operation on policies, assignments and local advisory rules to HTTP response code,
 * setting error text of invalid definition as error response
 */
static int OperationErrorToResponseCode(Context *context, PolicyOperationResult result, const StringBuffer& error)
{
   switch(result)
   {
      case PolicyOperationResult::INVALID_DEFINITION:
         context->setErrorResponse(error);
         return 400;
      case PolicyOperationResult::NOT_FOUND:
         return 404;
      default:
         return 500;
   }
}

/**
 * Check that ID in definition matches ID given in request path. Sets error response if it does not.
 */
static bool CheckDefinitionId(Context *context, json_t *definition, const char *property, const wchar_t *id)
{
   String definitionId = json_object_get_string(definition, property, L"");
   if (!wcscmp(definitionId, id))
      return true;
   char reason[128];
   snprintf(reason, sizeof(reason), "Property \"%s\" of definition does not match ID given in request path", property);
   context->setErrorResponse(reason);
   return false;
}

/**
 * Set policy with given ID as response document and return given response code (or error code if policy cannot
 * be read)
 */
static int SendPolicy(Context *context, const wchar_t *id, int responseCode)
{
   shared_ptr<Policy> policy = FindPolicy(id);
   if (policy == nullptr)
      return 404;   // Deleted by concurrent request

   StringObjectMap<PolicyFindingCounts> counts(Ownership::True);
   if (!GetPolicyFindingCounts(context->getUserId(), &counts))
      return 500;

   json_t *output = PolicyToJson(*policy, counts.get(policy->getId()));
   context->setResponseData(output);
   json_decref(output);
   return responseCode;
}

/**
 * Handler for POST /v1/compliance-policies
 */
static int H_PolicyCreate(Context *context)
{
   if (!CheckManagementAccess(context))
      return 403;

   json_t *request = GetRequestObject(context);
   if (request == nullptr)
      return 400;

   json_t *definition;
   if (!GetObjectProperty(context, request, "definition", &definition))
      return 400;
   if (definition == nullptr)
   {
      context->setErrorResponse("Policy definition is missing");
      return 400;
   }

   bool enabled = true;
   if (!GetBooleanProperty(context, request, "enabled", &enabled))
      return 400;

   String id = json_object_get_string(definition, "policy_id", L"");
   if (FindPolicy(id) != nullptr)
   {
      context->setErrorResponse("Compliance policy with given ID already exists");
      return 409;
   }

   StringBuffer error;
   PolicyOperationResult result = UpdatePolicy(definition, enabled, &error);
   if (result != PolicyOperationResult::SUCCESS)
      return OperationErrorToResponseCode(context, result, error);

   context->writeAuditLogWithValues(AUDIT_SYSCFG, true, 0, nullptr, definition, L"Compliance policy \"%s\" created", id.cstr());
   return SendPolicy(context, id, 201);
}

/**
 * Handler for PUT /v1/compliance-policies/:policy-id
 */
static int H_PolicyUpdate(Context *context)
{
   if (!CheckManagementAccess(context))
      return 403;

   const wchar_t *id = context->getPlaceholderValue(L"policy-id");
   shared_ptr<Policy> current = FindPolicy(id);
   if (current == nullptr)
      return 404;

   json_t *request = GetRequestObject(context);
   if (request == nullptr)
      return 400;

   json_t *definition;
   if (!GetObjectProperty(context, request, "definition", &definition))
      return 400;

   bool enabled = current->isEnabled();
   if (!GetBooleanProperty(context, request, "enabled", &enabled))
      return 400;

   if (definition != nullptr)
   {
      if (!CheckDefinitionId(context, definition, "policy_id", id))
         return 400;

      StringBuffer error;
      PolicyOperationResult result = UpdatePolicy(definition, enabled, &error);
      if (result != PolicyOperationResult::SUCCESS)
         return OperationErrorToResponseCode(context, result, error);

      if (!json_equal(current->getDefinition().getJson(), definition))
         context->writeAuditLogWithValues(AUDIT_SYSCFG, true, 0, current->getDefinition().getJson(), definition, L"Compliance policy \"%s\" updated", id);
   }
   else
   {
      PolicyOperationResult result = SetPolicyEnabled(id, enabled);
      if (result != PolicyOperationResult::SUCCESS)
         return OperationErrorToResponseCode(context, result, StringBuffer());
   }
   if (current->isEnabled() != enabled)
      context->writeAuditLog(AUDIT_SYSCFG, true, 0, L"Compliance policy \"%s\" %s", id, enabled ? L"enabled" : L"disabled");

   return SendPolicy(context, id, 200);
}

/**
 * Handler for DELETE /v1/compliance-policies/:policy-id
 */
static int H_PolicyDelete(Context *context)
{
   if (!CheckManagementAccess(context))
      return 403;

   const wchar_t *id = context->getPlaceholderValue(L"policy-id");
   PolicyOperationResult result = DeletePolicy(id);
   if (result != PolicyOperationResult::SUCCESS)
      return OperationErrorToResponseCode(context, result, StringBuffer());

   context->writeAuditLog(AUDIT_SYSCFG, true, 0, L"Compliance policy \"%s\" deleted", id);
   return 204;
}

/**
 * Handler for POST /v1/compliance-policies/:policy-id/dry-run
 */
static int H_PolicyDryRun(Context *context)
{
   if (!CheckManagementAccess(context))
      return 403;

   const wchar_t *id = context->getPlaceholderValue(L"policy-id");

   json_t *definitionJson = nullptr, *selectionJson = nullptr;
   if (context->getRequestDataSize() > 0)
   {
      json_t *request = GetRequestObject(context);
      if (request == nullptr)
         return 400;
      if (!GetObjectProperty(context, request, "definition", &definitionJson) || !GetObjectProperty(context, request, "selection", &selectionJson))
         return 400;
   }

   // Definition given in request is used as is, so that changes can be checked before the policy is saved
   StringBuffer error;
   shared_ptr<Policy> policy;
   unique_ptr<PolicyDefinition> parsedDefinition;
   const PolicyDefinition *definition;
   if (definitionJson != nullptr)
   {
      if (!CheckDefinitionId(context, definitionJson, "policy_id", id))
         return 400;
      parsedDefinition.reset(PolicyDefinition::parse(definitionJson, &error));
      if ((parsedDefinition == nullptr) || !parsedDefinition->checkPlatforms(&error))
      {
         context->setErrorResponse(error);
         return 400;
      }
      definition = parsedDefinition.get();
   }
   else
   {
      policy = FindPolicy(id);
      if (policy == nullptr)
         return 404;
      definition = &policy->getDefinition();
   }

   unique_ptr<AssessmentSelection> selection;
   if (selectionJson != nullptr)
   {
      selection.reset(AssessmentSelection::parse(selectionJson, &error));
      if ((selection == nullptr) || !selection->checkPlatforms(&error))
      {
         context->setErrorResponse(error);
         return 400;
      }
   }

   DryRunResult result;
   RunPolicyDryRun(*definition, selection.get(), context->getUserId(), &result);
   context->writeAuditLog(AUDIT_SYSCFG, true, 0, L"Dry run of compliance policy \"%s\" executed", id);

   json_t *output = json_object();
   json_object_set_new(output, "examined", json_integer(result.examined));
   json_object_set_new(output, "inScope", json_integer(result.inScope));
   json_object_set_new(output, "passed", json_integer(result.passed));
   json_object_set_new(output, "failed", json_integer(result.failed));
   json_object_set_new(output, "notAssessable", json_integer(result.notAssessable));
   json_object_set_new(output, "notEvaluated", json_integer(result.notEvaluated));
   json_t *examples = json_array();
   for(int i = 0; i < result.examples.size(); i++)
   {
      const DryRunExample *e = result.examples.get(i);
      json_t *example = json_object();
      json_object_set_new(example, "objectId", json_integer(e->objectId));
      json_object_set_new(example, "result", json_string_t(FindingResultName(e->result)));
      AssessmentReason reason = static_cast<AssessmentReason>(e->reason);
      json_object_set_new(example, "reason", (reason != AssessmentReason::NONE) ? json_string(AssessmentReasonName(reason)) : json_null());
      json_error_t jsonError;
      json_t *evidence = (e->evidence != nullptr) ? json_loads(e->evidence, 0, &jsonError) : nullptr;
      json_object_set_new(example, "evidence", (evidence != nullptr) ? evidence : json_array());
      json_array_append_new(examples, example);
   }
   json_object_set_new(output, "examples", examples);
   context->setResponseData(output);
   json_decref(output);
   return 200;
}

/**
 * Read severity override of policy assignment from request. Property that is not present leaves value
 * unchanged, null means no override. Returns false and sets error response if value is not valid.
 */
static bool GetSeverityOverride(Context *context, json_t *request, int *severity)
{
   json_t *value = json_object_get(request, "severityOverride");
   if (value == nullptr)
      return true;
   if (json_is_null(value))
   {
      *severity = -1;
      return true;
   }
   int s = json_is_string(value) ? PolicySeverityFromName(json_string_value(value)) : -1;
   if (s == -1)
   {
      context->setErrorResponse("Property \"severityOverride\" should be null or one of normal, warning, minor, major, critical");
      return false;
   }
   *severity = s;
   return true;
}

/**
 * Set policy assignment with given ID as response document and return given response code
 */
static int SendAssignment(Context *context, const wchar_t *policyId, uint32_t assignmentId, int responseCode)
{
   shared_ptr<Policy> policy = FindPolicy(policyId);
   int index = (policy != nullptr) ? policy->findAssignment(assignmentId) : -1;
   if (index == -1)
      return 404;   // Deleted by concurrent request

   json_t *output = AssignmentToJson(*policy->getAssignments().get(index));
   context->setResponseData(output);
   json_decref(output);
   return responseCode;
}

/**
 * Handler for POST /v1/compliance-policies/:policy-id/assignments
 */
static int H_AssignmentCreate(Context *context)
{
   if (!CheckManagementAccess(context))
      return 403;

   const wchar_t *policyId = context->getPlaceholderValue(L"policy-id");
   if (FindPolicy(policyId) == nullptr)
      return 404;

   json_t *request = GetRequestObject(context);
   if (request == nullptr)
      return 400;

   json_t *selection;
   if (!GetObjectProperty(context, request, "selection", &selection))
      return 400;
   if (selection == nullptr)
   {
      context->setErrorResponse("Selection is missing");
      return 400;
   }

   int severityOverride = -1;
   bool enabled = true;
   if (!GetSeverityOverride(context, request, &severityOverride) || !GetBooleanProperty(context, request, "enabled", &enabled))
      return 400;

   uint32_t assignmentId = 0;
   StringBuffer error;
   PolicyOperationResult result = UpdateAssignment(0, policyId, selection, severityOverride, enabled, context->getUserId(), &assignmentId, &error);
   if (result != PolicyOperationResult::SUCCESS)
      return OperationErrorToResponseCode(context, result, error);

   context->writeAuditLogWithValues(AUDIT_SYSCFG, true, 0, nullptr, selection, L"Assignment [%u] of compliance policy \"%s\" created", assignmentId, policyId);
   return SendAssignment(context, policyId, assignmentId, 201);
}

/**
 * Find assignment given in request path. Returns copy of its properties or nullptr if there is no such assignment
 * of the policy given in request path.
 */
static shared_ptr<PolicyAssignment> FindRequestedAssignment(Context *context, uint32_t *assignmentId)
{
   *assignmentId = context->getPlaceholderValueAsUInt32(L"assignment-id");
   shared_ptr<Policy> policy = FindPolicy(context->getPlaceholderValue(L"policy-id"));
   int index = ((policy != nullptr) && (*assignmentId != 0)) ? policy->findAssignment(*assignmentId) : -1;
   return (index != -1) ? policy->getAssignments().getShared(index) : shared_ptr<PolicyAssignment>();
}

/**
 * Handler for PUT /v1/compliance-policies/:policy-id/assignments/:assignment-id
 */
static int H_AssignmentUpdate(Context *context)
{
   if (!CheckManagementAccess(context))
      return 403;

   uint32_t assignmentId;
   shared_ptr<PolicyAssignment> current = FindRequestedAssignment(context, &assignmentId);
   if (current == nullptr)
      return 404;

   json_t *request = GetRequestObject(context);
   if (request == nullptr)
      return 400;

   json_t *selection;
   if (!GetObjectProperty(context, request, "selection", &selection))
      return 400;

   int severityOverride = current->severityOverride;
   bool enabled = current->enabled;
   if (!GetSeverityOverride(context, request, &severityOverride) || !GetBooleanProperty(context, request, "enabled", &enabled))
      return 400;

   const wchar_t *policyId = context->getPlaceholderValue(L"policy-id");
   StringBuffer error;
   PolicyOperationResult result = UpdateAssignment(assignmentId, policyId, (selection != nullptr) ? selection : current->selectionJson,
      severityOverride, enabled, context->getUserId(), &assignmentId, &error);
   if (result != PolicyOperationResult::SUCCESS)
      return OperationErrorToResponseCode(context, result, error);

   if (selection != nullptr)
      context->writeAuditLogWithValues(AUDIT_SYSCFG, true, 0, current->selectionJson, selection, L"Assignment [%u] of compliance policy \"%s\" updated", assignmentId, policyId);
   else
      context->writeAuditLog(AUDIT_SYSCFG, true, 0, L"Assignment [%u] of compliance policy \"%s\" updated", assignmentId, policyId);
   return SendAssignment(context, policyId, assignmentId, 200);
}

/**
 * Handler for DELETE /v1/compliance-policies/:policy-id/assignments/:assignment-id
 */
static int H_AssignmentDelete(Context *context)
{
   if (!CheckManagementAccess(context))
      return 403;

   uint32_t assignmentId;
   if (FindRequestedAssignment(context, &assignmentId) == nullptr)
      return 404;

   PolicyOperationResult result = DeleteAssignment(assignmentId);
   if (result != PolicyOperationResult::SUCCESS)
      return OperationErrorToResponseCode(context, result, StringBuffer());

   context->writeAuditLog(AUDIT_SYSCFG, true, 0, L"Assignment [%u] of compliance policy \"%s\" deleted", assignmentId, context->getPlaceholderValue(L"policy-id"));
   return 204;
}

/**
 * Find rule with given ID in rule set: local rule (or local copy of rule of the bundle) if there is one,
 * otherwise rule of the bundle. Returns nullptr if there is no rule with that ID.
 */
static const AdvisoryRuleSetMember *FindRule(const AdvisoryRuleSet& rules, const wchar_t *id, bool localOnly)
{
   const AdvisoryRuleSetMember *bundleRule = nullptr;
   const ObjectArray<AdvisoryRuleSetMember>& members = rules.getMembers();
   for(int i = 0; i < members.size(); i++)
   {
      const AdvisoryRuleSetMember *m = members.get(i);
      if (wcscmp(m->rule->getId(), id))
         continue;
      if (m->rule->isLocal())
         return m;
      bundleRule = m;
   }
   return localOnly ? nullptr : bundleRule;
}

/**
 * Set rule with given ID (local one if there is one) as response document and return given response code
 */
static int SendRule(Context *context, const wchar_t *id, int responseCode)
{
   AdvisoryData advisoryData = GetAdvisoryData();
   const AdvisoryRuleSetMember *member = FindRule(*advisoryData.rules, id, false);
   if (member == nullptr)
      return 404;   // Deleted by concurrent request

   json_t *output = AdvisoryRuleToJson(*member);
   context->setResponseData(output);
   json_decref(output);
   return responseCode;
}

/**
 * Handler for GET /v1/advisory-rules
 */
static int H_AdvisoryRules(Context *context)
{
   AdvisoryData advisoryData = GetAdvisoryData();
   const ObjectArray<AdvisoryRuleSetMember>& members = advisoryData.rules->getMembers();
   json_t *output = json_array();
   for(int i = 0; i < members.size(); i++)
      json_array_append_new(output, AdvisoryRuleToJson(*members.get(i)));
   context->setResponseData(output);
   json_decref(output);
   return 200;
}

/**
 * Handler for GET /v1/advisory-rules/:rule-id
 */
static int H_AdvisoryRuleDetails(Context *context)
{
   return SendRule(context, context->getPlaceholderValue(L"rule-id"), 200);
}

/**
 * Handler for POST /v1/advisory-rules
 */
static int H_AdvisoryRuleCreate(Context *context)
{
   if (!CheckManagementAccess(context))
      return 403;

   json_t *request = GetRequestObject(context);
   if (request == nullptr)
      return 400;

   json_t *definition;
   if (!GetObjectProperty(context, request, "definition", &definition))
      return 400;
   if (definition == nullptr)
   {
      context->setErrorResponse("Rule definition is missing");
      return 400;
   }

   String id = json_object_get_string(definition, "rule_id", L"");
   if (FindRule(*GetAdvisoryData().rules, id, true) != nullptr)
   {
      context->setErrorResponse("Local advisory rule with given ID already exists");
      return 409;
   }

   StringBuffer error;
   PolicyOperationResult result = UpdateLocalRule(definition, context->getUserId(), &error);
   if (result != PolicyOperationResult::SUCCESS)
      return OperationErrorToResponseCode(context, result, error);

   context->writeAuditLogWithValues(AUDIT_SYSCFG, true, 0, nullptr, definition, L"Local advisory rule \"%s\" created", id.cstr());
   return SendRule(context, id, 201);
}

/**
 * Handler for PUT /v1/advisory-rules/:rule-id
 */
static int H_AdvisoryRuleUpdate(Context *context)
{
   if (!CheckManagementAccess(context))
      return 403;

   const wchar_t *id = context->getPlaceholderValue(L"rule-id");
   AdvisoryData advisoryData = GetAdvisoryData();
   const AdvisoryRuleSetMember *current = FindRule(*advisoryData.rules, id, false);
   if (current == nullptr)
      return 404;

   json_t *request = GetRequestObject(context);
   if (request == nullptr)
      return 400;

   json_t *definition;
   if (!GetObjectProperty(context, request, "definition", &definition))
      return 400;

   bool enabled = current->rule->isEnabled();
   if (!GetBooleanProperty(context, request, "enabled", &enabled))
      return 400;

   if (definition != nullptr)
   {
      // Rule of the bundle is replaced by creating local rule with its ID
      if (!current->rule->isLocal())
      {
         context->setErrorResponse("Rule is defined by assessment bundle; create local rule with the same ID to replace it");
         return 409;
      }
      if (!CheckDefinitionId(context, definition, "rule_id", id))
         return 400;

      json_t *newDefinition = json_deep_copy(definition);
      if (json_object_get(request, "enabled") != nullptr)
         json_object_set_new(newDefinition, "enabled", json_boolean(enabled));

      StringBuffer error;
      PolicyOperationResult result = UpdateLocalRule(newDefinition, context->getUserId(), &error);
      if (result != PolicyOperationResult::SUCCESS)
      {
         json_decref(newDefinition);
         return OperationErrorToResponseCode(context, result, error);
      }
      if (!json_equal(current->rule->getJson(), newDefinition))
         context->writeAuditLogWithValues(AUDIT_SYSCFG, true, 0, current->rule->getJson(), newDefinition, L"Local advisory rule \"%s\" updated", id);
      json_decref(newDefinition);
   }
   else if (enabled != current->rule->isEnabled())
   {
      PolicyOperationResult result = SetRuleEnabled(id, enabled, context->getUserId());
      if (result != PolicyOperationResult::SUCCESS)
         return OperationErrorToResponseCode(context, result, StringBuffer());
      context->writeAuditLog(AUDIT_SYSCFG, true, 0, L"Advisory rule \"%s\" %s", id, enabled ? L"enabled" : L"disabled");
   }

   return SendRule(context, id, 200);
}

/**
 * Handler for DELETE /v1/advisory-rules/:rule-id
 */
static int H_AdvisoryRuleDelete(Context *context)
{
   if (!CheckManagementAccess(context))
      return 403;

   const wchar_t *id = context->getPlaceholderValue(L"rule-id");
   AdvisoryData advisoryData = GetAdvisoryData();
   const AdvisoryRuleSetMember *current = FindRule(*advisoryData.rules, id, true);
   if (current == nullptr)
      return 404;

   PolicyOperationResult result = DeleteLocalRule(id, context->getUserId());
   if (result != PolicyOperationResult::SUCCESS)
      return OperationErrorToResponseCode(context, result, StringBuffer());

   context->writeAuditLogWithValues(AUDIT_SYSCFG, true, 0, current->rule->getJson(), nullptr, L"Local advisory rule \"%s\" deleted", id);
   return 204;
}

/**
 * Create JSON object for record of bundle import history (null if record ID is 0). Import report is added when
 * given.
 */
static json_t *BundleRecordToJson(const BundleImportRecord& record, const std::string *report)
{
   static const char *enrichmentStateNames[] = { "none", "imported", "outdated" };

   if (record.id == 0)
      return json_null();

   json_t *json = json_object();
   json_object_set_new(json, "id", json_integer(record.id));
   json_object_set_new(json, "type", json_string_t(BundleTypeName(record.type)));
   json_object_set_new(json, "publisher", json_string_t(record.publisher));
   json_object_set_new(json, "packId", (record.packId[0] != 0) ? json_string_t(record.packId) : json_null());
   json_object_set_new(json, "sequence", json_integer(record.sequence));
   json_object_set_new(json, "keyId", json_string_t(record.keyId));
   json_object_set_new(json, "creationTime", json_time_string(record.creationTime));
   json_object_set_new(json, "importTime", json_time_string(record.importTime));
   json_object_set_new(json, "userId", json_integer(record.userId));
   json_object_set_new(json, "forced", json_boolean(record.forced));
   json_object_set_new(json, "imported", json_boolean(record.imported));
   json_object_set_new(json, "recordCount", json_integer(record.recordCount));
   json_object_set_new(json, "skippedRecordCount", json_integer(record.skippedCount));
   json_object_set_new(json, "enrichmentState", json_string(enrichmentStateNames[static_cast<int>(record.enrichment)]));
   if (report != nullptr)
   {
      json_error_t error;
      json_t *reportJson = !report->empty() ? json_loads(report->c_str(), 0, &error) : nullptr;
      json_object_set_new(json, "report", (reportJson != nullptr) ? reportJson : json_null());
   }
   return json;
}

/**
 * Create JSON object for firmware platform in status of advisory data
 */
static json_t *AdvisoryPlatformToJson(const wchar_t *id, const AdvisoryDataset& dataset)
{
   json_t *json = json_object();
   json_object_set_new(json, "id", json_string_t(id));

   const wchar_t *vendorId = L"";
   const AdvisoryPlatform *platform = dataset.getPlatforms().get(id);
   if (platform != nullptr)
   {
      json_object_set_new(json, "name", json_string_t(platform->name));
      vendorId = platform->vendor;
      json_object_set_new(json, "definedByBundle", json_true());
      json_object_set_new(json, "enabled", json_boolean(platform->enabled));
      json_object_set_new(json, "versionScheme", json_string_t(platform->schemeName));
   }
   else
   {
      const FirmwarePlatform *builtin = FindFirmwarePlatform(id);
      if (builtin != nullptr)
      {
         json_object_set_new(json, "name", json_string_t(builtin->name));
         vendorId = builtin->vendor;
         json_object_set_new(json, "versionScheme", json_string_t(FirmwareVersionSchemeName(builtin->scheme)));
      }
      else
      {
         json_object_set_new(json, "name", json_null());
         json_object_set_new(json, "versionScheme", json_null());
      }
      json_object_set_new(json, "definedByBundle", json_false());
      json_object_set_new(json, "enabled", json_true());
   }
   json_object_set_new(json, "vendorId", (*vendorId != 0) ? json_string_t(vendorId) : json_null());
   const AdvisoryVendor *vendor = dataset.getVendors().get(vendorId);
   json_object_set_new(json, "vendorName", (vendor != nullptr) ? json_string_t(vendor->name) : json_null());
   const StructArray<AffectsReference> *entries = dataset.getEntriesForPlatform(id);
   json_object_set_new(json, "affectsEntries", json_integer((entries != nullptr) ? entries->size() : 0));
   return json;
}

/**
 * Handler for GET /v1/advisory-data
 */
static int H_AdvisoryDataStatus(Context *context)
{
   BundleImportRecord datasetBundle, enrichmentBundle;
   if (!GetLastImportedBundle(BundleType::FULL, L"", &datasetBundle) || !GetEnrichmentSourceBundle(&enrichmentBundle))
      return 500;

   AdvisoryData advisoryData = GetAdvisoryData();
   const AdvisoryDataset& dataset = *advisoryData.dataset;

   json_t *output = json_object();
   json_object_set_new(output, "datasetBundle", BundleRecordToJson(datasetBundle, nullptr));
   json_object_set_new(output, "enrichmentBundle", BundleRecordToJson(enrichmentBundle, nullptr));
   json_object_set_new(output, "vulnerabilities", json_integer(dataset.getRecords().size()));
   json_object_set_new(output, "affectsEntries", json_integer(dataset.getEntryCount()));
   json_object_set_new(output, "vendors", json_integer(dataset.getVendors().size()));
   json_object_set_new(output, "rules", json_integer(advisoryData.rules->getMembers().size()));
   json_object_set_new(output, "activeRules", json_integer(advisoryData.rules->getActiveCount()));
   json_object_set_new(output, "enrichmentRecords", json_integer(advisoryData.enrichment->size()));
   json_object_set_new(output, "knownExploited", json_integer(advisoryData.enrichment->getKevCount()));

   // Platforms defined by the bundle, and built-in platforms that affects entries refer to
   StringList platformIds = dataset.getPlatforms().keys();
   StringList indexedPlatforms = dataset.getIndexedPlatforms();
   for(int i = 0; i < indexedPlatforms.size(); i++)
   {
      if (!platformIds.contains(indexedPlatforms.get(i)))
         platformIds.add(indexedPlatforms.get(i));
   }
   platformIds.sort();
   json_t *platforms = json_array();
   for(int i = 0; i < platformIds.size(); i++)
      json_array_append_new(platforms, AdvisoryPlatformToJson(platformIds.get(i), dataset));
   json_object_set_new(output, "platforms", platforms);

   context->setResponseData(output);
   json_decref(output);
   return 200;
}

/**
 * Handler for GET /v1/assessment-bundles
 */
static int H_Bundles(Context *context)
{
   if (!CheckManagementAccess(context))
      return 403;

   StructArray<BundleImportRecord> history(0, 64);
   if (!GetBundleImportHistory(&history))
      return 500;

   json_t *output = json_array();
   for(int i = 0; i < history.size(); i++)
      json_array_append_new(output, BundleRecordToJson(*history.get(i), nullptr));
   context->setResponseData(output);
   json_decref(output);
   return 200;
}

/**
 * Handler for GET /v1/assessment-bundles/:record-id
 */
static int H_BundleDetails(Context *context)
{
   if (!CheckManagementAccess(context))
      return 403;

   uint32_t recordId = context->getPlaceholderValueAsUInt32(L"record-id");
   if (recordId == 0)
      return 400;

   BundleImportRecord record;
   std::string report;
   if (!GetBundleImportRecord(recordId, &record, &report))
      return 500;
   if (record.id == 0)
      return 404;

   json_t *output = BundleRecordToJson(record, &report);
   context->setResponseData(output);
   json_decref(output);
   return 200;
}

/**
 * Handler for POST /v1/assessment-bundles: import bundle given as request body
 */
static int H_BundleImport(Context *context)
{
   if (!CheckManagementAccess(context))
      return 403;

   if (context->getRequestDataSize() == 0)
   {
      context->setErrorResponse("Request body should contain bundle file");
      return 400;
   }

   wchar_t fileName[MAX_PATH];
   nx_swprintf(fileName, MAX_PATH, L"%s" FS_PATH_SEPARATOR L"assess-bundle-%s", g_netxmsdDataDir, uuid::generate().toString().cstr());
   FILE *file = _wfopen(fileName, L"wb");
   if (file == nullptr)
   {
      nxlog_debug_tag(DEBUG_TAG_ASSESS, 4, L"H_BundleImport: cannot create file \"%s\" (%s)", fileName, _wcserror(errno));
      return 500;
   }
   bool written = (fwrite(context->getRequestData(), 1, context->getRequestDataSize(), file) == context->getRequestDataSize());
   written = (fclose(file) == 0) && written;
   if (!written)
   {
      nxlog_debug_tag(DEBUG_TAG_ASSESS, 4, L"H_BundleImport: cannot write file \"%s\"", fileName);
      _wremove(fileName);
      return 500;
   }

   bool force = context->getQueryParameterAsBoolean("force");
   BundleImportOutcome outcome;
   ImportBundle(fileName, force, context->getUserId(), &outcome);
   _wremove(fileName);

   json_t *output = json_object();
   json_object_set_new(output, "verified", json_boolean(outcome.verified));
   json_object_set_new(output, "imported", json_boolean(outcome.imported));
   json_object_set_new(output, "message", !outcome.message.isEmpty() ? json_string_t(outcome.message) : json_null());

   int responseCode;
   if (outcome.verified)
   {
      json_object_set_new(output, "publisherChanged", json_boolean(outcome.publisherChanged));

      BundleImportRecord record;
      std::string report;
      if (GetBundleImportRecord(outcome.historyRecordId, &record, &report) && (record.id != 0))
      {
         json_object_set_new(output, "bundle", BundleRecordToJson(record, &report));
         responseCode = outcome.imported ? 201 : 409;
      }
      else
      {
         json_object_set_new(output, "bundle", json_null());
         responseCode = 500;   // Import history could not be written or read
      }

      if (outcome.imported)
      {
         context->writeAuditLog(AUDIT_SYSCFG, true, 0, L"Assessment bundle of type \"%s\" of publisher \"%s\" with sequence number " INT64_FMT L" imported%s",
            BundleTypeName(outcome.type), outcome.publisher, outcome.sequence, force ? L" with rollback protection turned off" : L"");
      }
      else
      {
         context->writeAuditLog(AUDIT_SYSCFG, false, 0, L"Assessment bundle of type \"%s\" of publisher \"%s\" with sequence number " INT64_FMT L" rejected (%s)",
            BundleTypeName(outcome.type), outcome.publisher, outcome.sequence, outcome.message.cstr());
      }
   }
   else
   {
      json_object_set_new(output, "publisherChanged", json_false());
      json_object_set_new(output, "bundle", json_null());
      responseCode = 400;
      context->writeAuditLog(AUDIT_SYSCFG, false, 0, L"File offered for import as assessment bundle is not accepted (%s)", outcome.message.cstr());
   }

   context->setResponseData(output);
   json_decref(output);
   return responseCode;
}

/**
 * Create JSON object for key from trust store
 */
static json_t *TrustedKeyToJson(const TrustedKey& key)
{
   char publicKey[64];
   base64_encode(reinterpret_cast<const char*>(key.publicKey), ED25519_KEY_SIZE, publicKey, sizeof(publicKey));
   json_t *json = json_object();
   json_object_set_new(json, "id", json_string_t(key.keyId));
   json_object_set_new(json, "publisher", json_string_t(key.publisher));
   json_object_set_new(json, "publicKey", json_string(publicKey));
   json_object_set_new(json, "enabled", json_boolean(key.enabled));
   json_object_set_new(json, "createdBy", json_integer(key.createdBy));
   json_object_set_new(json, "creationTime", json_time_string(key.creationTime));
   return json;
}

/**
 * Convert failed result of operation on trust store to HTTP response code
 */
static int TrustStoreErrorToResponseCode(Context *context, TrustStoreResult result)
{
   switch(result)
   {
      case TrustStoreResult::INVALID_PUBLISHER:
         context->setErrorResponse("Invalid publisher name");
         return 400;
      case TrustStoreResult::INVALID_KEY:
         context->setErrorResponse("Public key should be base64 encoded Ed25519 public key (32 bytes)");
         return 400;
      case TrustStoreResult::ALREADY_EXISTS:
         context->setErrorResponse("Key is already in trust store");
         return 409;
      case TrustStoreResult::NOT_FOUND:
         return 404;
      default:
         return 500;
   }
}

/**
 * Set key with given ID as response document and return given response code
 */
static int SendTrustedKey(Context *context, const wchar_t *keyId, int responseCode)
{
   TrustedKey key;
   TrustStoreResult result = FindTrustedKey(keyId, &key);
   if (result != TrustStoreResult::SUCCESS)
      return TrustStoreErrorToResponseCode(context, result);

   json_t *output = TrustedKeyToJson(key);
   context->setResponseData(output);
   json_decref(output);
   return responseCode;
}

/**
 * Get key ID from request path (key IDs are stored in lower case). Returns false if it is not valid.
 */
static bool GetRequestedKeyId(Context *context, wchar_t *keyId)
{
   const wchar_t *value = context->getPlaceholderValue(L"key-id");
   if ((value == nullptr) || (wcslen(value) != BUNDLE_KEY_ID_LENGTH))
      return false;
   wcscpy(keyId, value);
   wcslwr(keyId);
   return true;
}

/**
 * Handler for GET /v1/assessment-bundle-keys
 */
static int H_TrustedKeys(Context *context)
{
   if (!CheckManagementAccess(context))
      return 403;

   StructArray<TrustedKey> keys(0, 16);
   if (!GetTrustedKeys(&keys))
      return 500;

   json_t *output = json_array();
   for(int i = 0; i < keys.size(); i++)
      json_array_append_new(output, TrustedKeyToJson(*keys.get(i)));
   context->setResponseData(output);
   json_decref(output);
   return 200;
}

/**
 * Handler for POST /v1/assessment-bundle-keys
 */
static int H_TrustedKeyAdd(Context *context)
{
   if (!CheckManagementAccess(context))
      return 403;

   json_t *request = GetRequestObject(context);
   if (request == nullptr)
      return 400;

   json_t *publisher = json_object_get(request, "publisher");
   json_t *publicKey = json_object_get(request, "publicKey");
   if (!json_is_string(publisher) || !json_is_string(publicKey))
   {
      context->setErrorResponse("Properties \"publisher\" and \"publicKey\" should be strings");
      return 400;
   }

   String publisherName = json_object_get_string(request, "publisher", L"");
   wchar_t keyId[BUNDLE_KEY_ID_LENGTH + 1];
   TrustStoreResult result = AddTrustedKey(publisherName, json_object_get_string(request, "publicKey", L""), context->getUserId(), keyId);
   if (result != TrustStoreResult::SUCCESS)
      return TrustStoreErrorToResponseCode(context, result);

   context->writeAuditLog(AUDIT_SYSCFG, true, 0, L"Key %s of publisher \"%s\" added to trust store of assessment bundles", keyId, publisherName.cstr());
   return SendTrustedKey(context, keyId, 201);
}

/**
 * Handler for PUT /v1/assessment-bundle-keys/:key-id
 */
static int H_TrustedKeyUpdate(Context *context)
{
   if (!CheckManagementAccess(context))
      return 403;

   wchar_t keyId[BUNDLE_KEY_ID_LENGTH + 1];
   if (!GetRequestedKeyId(context, keyId))
      return 404;

   json_t *request = GetRequestObject(context);
   if (request == nullptr)
      return 400;

   json_t *value = json_object_get(request, "enabled");
   if (!json_is_boolean(value))
   {
      context->setErrorResponse("Property \"enabled\" should be a boolean");
      return 400;
   }
   bool enabled = json_boolean_value(value);

   TrustStoreResult result = SetTrustedKeyState(keyId, enabled, context->getUserId());
   if (result != TrustStoreResult::SUCCESS)
      return TrustStoreErrorToResponseCode(context, result);

   context->writeAuditLog(AUDIT_SYSCFG, true, 0, L"Key %s in trust store of assessment bundles %s", keyId, enabled ? L"enabled" : L"disabled");
   return SendTrustedKey(context, keyId, 200);
}

/**
 * Handler for DELETE /v1/assessment-bundle-keys/:key-id
 */
static int H_TrustedKeyDelete(Context *context)
{
   if (!CheckManagementAccess(context))
      return 403;

   wchar_t keyId[BUNDLE_KEY_ID_LENGTH + 1];
   if (!GetRequestedKeyId(context, keyId))
      return 404;

   TrustStoreResult result = DeleteTrustedKey(keyId, context->getUserId());
   if (result != TrustStoreResult::SUCCESS)
      return TrustStoreErrorToResponseCode(context, result);

   context->writeAuditLog(AUDIT_SYSCFG, true, 0, L"Key %s deleted from trust store of assessment bundles", keyId);
   return 204;
}

/**
 * Register WebAPI routes
 */
void RegisterWebAPIRoutes()
{
   RouteBuilder("v1/objects/:object-id/assessment-findings")
      .GET(H_ObjectFindings)
      .build();

   RouteBuilder("v1/objects/:object-id/assessment-findings/:finding-id/suppression")
      .PUT(H_SuppressFinding)
      .DELETE(H_UnsuppressFinding)
      .build();

   RouteBuilder("v1/compliance-policies")
      .GET(H_Policies)
      .POST(H_PolicyCreate)
      .build();

   RouteBuilder("v1/compliance-policies/:policy-id")
      .GET(H_PolicyDetails)
      .PUT(H_PolicyUpdate)
      .DELETE(H_PolicyDelete)
      .build();

   RouteBuilder("v1/compliance-policies/:policy-id/dry-run")
      .POST(H_PolicyDryRun)
      .build();

   RouteBuilder("v1/compliance-policies/:policy-id/assignments")
      .POST(H_AssignmentCreate)
      .build();

   RouteBuilder("v1/compliance-policies/:policy-id/assignments/:assignment-id")
      .PUT(H_AssignmentUpdate)
      .DELETE(H_AssignmentDelete)
      .build();

   RouteBuilder("v1/compliance-policies/:policy-id/findings")
      .GET(H_PolicyFindings)
      .build();

   RouteBuilder("v1/vulnerabilities")
      .GET(H_Vulnerabilities)
      .build();

   RouteBuilder("v1/vulnerabilities/:vulnerability-id")
      .GET(H_VulnerabilityDetails)
      .build();

   RouteBuilder("v1/vulnerabilities/:vulnerability-id/findings")
      .GET(H_VulnerabilityFindings)
      .build();

   RouteBuilder("v1/advisory-rules")
      .GET(H_AdvisoryRules)
      .POST(H_AdvisoryRuleCreate)
      .build();

   RouteBuilder("v1/advisory-rules/:rule-id")
      .GET(H_AdvisoryRuleDetails)
      .PUT(H_AdvisoryRuleUpdate)
      .DELETE(H_AdvisoryRuleDelete)
      .build();

   RouteBuilder("v1/advisory-data")
      .GET(H_AdvisoryDataStatus)
      .build();

   RouteBuilder("v1/assessment-bundles")
      .GET(H_Bundles)
      .POST(H_BundleImport)
      .acceptBinary()
      .acceptJson(false)
      .build();

   RouteBuilder("v1/assessment-bundles/:record-id")
      .GET(H_BundleDetails)
      .build();

   RouteBuilder("v1/assessment-bundle-keys")
      .GET(H_TrustedKeys)
      .POST(H_TrustedKeyAdd)
      .build();

   RouteBuilder("v1/assessment-bundle-keys/:key-id")
      .PUT(H_TrustedKeyUpdate)
      .DELETE(H_TrustedKeyDelete)
      .build();
}
