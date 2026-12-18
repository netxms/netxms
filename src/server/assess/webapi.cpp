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
   {
      const PolicyAssignment *a = policy.getAssignments().get(i);
      json_t *assignment = json_object();
      json_object_set_new(assignment, "id", json_integer(a->id));
      json_object_set_new(assignment, "selection", json_deep_copy(a->selectionJson));
      json_object_set_new(assignment, "severityOverride", (a->severityOverride != -1) ? json_string(PolicySeverityName(a->severityOverride)) : json_null());
      json_object_set_new(assignment, "enabled", json_boolean(a->enabled));
      json_object_set_new(assignment, "createdBy", json_integer(a->createdBy));
      json_array_append_new(assignments, assignment);
   }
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
   if (!GetPolicyFindingCounts(&counts))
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
   if (!GetPolicyFindingCounts(&counts))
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
      .build();

   RouteBuilder("v1/compliance-policies/:policy-id")
      .GET(H_PolicyDetails)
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
}
