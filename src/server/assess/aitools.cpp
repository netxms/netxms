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
** File: aitools.cpp
**
**/

#include "assess.h"
#include <nxai.h>
#include <nms_users.h>

/*
 * Documents of policies and vulnerability records are shared between threads, and reference counts of JSON
 * values may be not atomic, so only copies of those documents are placed into tool output.
 */

/**
 * Default and maximum number of items in tool output
 */
#define DEFAULT_OBJECT_LIMIT           20
#define DEFAULT_FINDING_LIMIT          100
#define DEFAULT_VULNERABILITY_LIMIT    50
#define MAX_ITEM_LIMIT                 500

/**
 * Get limit on number of items from tool arguments
 */
static int GetLimit(json_t *arguments, int defaultLimit)
{
   int limit = json_object_get_int32(arguments, "limit", defaultLimit);
   return (limit <= 0) ? defaultLimit : std::min(limit, MAX_ITEM_LIMIT);
}

/**
 * Finding states selected by "state" argument (indexed by FindingState)
 */
struct StateFilter
{
   bool states[4];

   bool matches(FindingState state) const { return states[static_cast<int>(state)]; }
};

/**
 * Parse "state" argument: comma separated list of state names, "open" for violation and not assessable, or "all".
 * Returns empty string on success and error message otherwise.
 */
static std::string ParseStateFilter(json_t *arguments, const char *defaultValue, StateFilter *filter)
{
   memset(filter, 0, sizeof(StateFilter));
   const char *text = json_object_get_string_utf8(arguments, "state", defaultValue);
   if (*text == 0)
      text = defaultValue;

   char buffer[256];
   strlcpy(buffer, text, sizeof(buffer));
   char *context = nullptr;
   for(char *name = strtok_r(buffer, ", ", &context); name != nullptr; name = strtok_r(nullptr, ", ", &context))
   {
      if (!stricmp(name, "violation"))
      {
         filter->states[static_cast<int>(FindingState::VIOLATION)] = true;
      }
      else if (!stricmp(name, "not-assessable"))
      {
         filter->states[static_cast<int>(FindingState::NOT_ASSESSABLE)] = true;
      }
      else if (!stricmp(name, "suppressed"))
      {
         filter->states[static_cast<int>(FindingState::SUPPRESSED)] = true;
      }
      else if (!stricmp(name, "compliant"))
      {
         filter->states[static_cast<int>(FindingState::COMPLIANT)] = true;
      }
      else if (!stricmp(name, "open"))
      {
         filter->states[static_cast<int>(FindingState::VIOLATION)] = true;
         filter->states[static_cast<int>(FindingState::NOT_ASSESSABLE)] = true;
      }
      else if (!stricmp(name, "all"))
      {
         for(int i = 0; i < 4; i++)
            filter->states[i] = true;
      }
      else
      {
         return std::string("Invalid finding state \"") + name + "\" (valid states are violation, not-assessable, suppressed, compliant, open, all)";
      }
   }
   return std::string();
}

/**
 * Rank of finding state for sorting: open findings first
 */
static int GetStateSortRank(FindingState state)
{
   switch(state)
   {
      case FindingState::VIOLATION:
         return 0;
      case FindingState::NOT_ASSESSABLE:
         return 1;
      case FindingState::SUPPRESSED:
         return 2;
      default:
         return 3;
   }
}

/**
 * Sort findings: open findings first, then by priority (highest first)
 */
static void SortFindings(ObjectArray<FindingDetails> *details)
{
   details->sort(
      [] (const FindingDetails **d1, const FindingDetails **d2) -> int
      {
         int r1 = GetStateSortRank((*d1)->state), r2 = GetStateSortRank((*d2)->state);
         if (r1 != r2)
            return r1 - r2;
         return (*d2)->finding.priority - (*d1)->finding.priority;
      });
}

/**
 * Create JSON value for CVSS score multiplied by 10 (null if there is no score)
 */
static inline json_t *CvssScoreToJson(int32_t score)
{
   return (score >= 0) ? json_real(score / 10.0) : json_null();
}

/**
 * Create JSON value for EPSS score or percentile (null if not set)
 */
static inline json_t *EpssValueToJson(int32_t value)
{
   return (value >= 0) ? json_real(static_cast<double>(value) / EPSS_SCALE) : json_null();
}

/**
 * Create JSON value for date kept as start of the day in UTC (null if date is not set)
 */
static json_t *AdvisoryDateToJson(time_t date)
{
   return (date != 0) ? json_string_t(FormatAdvisoryDate(date)) : json_null();
}

/**
 * Add name of the object finding belongs to
 */
static void AddObjectReference(json_t *json, uint32_t objectId)
{
   json_object_set_new(json, "objectId", json_integer(objectId));
   shared_ptr<NetObj> object = FindObjectById(objectId);
   json_object_set_new(json, "objectName", (object != nullptr) ? json_string_t(object->getName()) : json_null());
}

/**
 * Create JSON object for finding. Object reference is added when findings of several objects are listed, source
 * description when findings of several sources are listed.
 */
static json_t *FindingToJson(const FindingDetails& d, bool includeObject, bool includeSource)
{
   json_t *json = json_object();
   if (includeObject)
      AddObjectReference(json, d.finding.objectId);
   if (d.finding.componentIndex != -1)
      json_object_set_new(json, "componentIndex", json_integer(d.finding.componentIndex));
   if (includeSource)
   {
      json_object_set_new(json, "source", json_string_t(FindingSourceTypeName(d.finding.sourceType)));
      json_object_set_new(json, (d.finding.sourceType == FindingSourceType::POLICY) ? "policyId" : "vulnerabilityId", json_string_t(d.finding.sourceId));
      json_object_set_new(json, "title", json_string_t(d.title));
   }
   json_object_set_new(json, "state", json_string_t(FindingStateName(d.state)));
   json_object_set_new(json, "result", json_string_t(FindingResultName(d.finding.result)));
   if (!d.reason.isEmpty())
      json_object_set_new(json, "reason", json_string_t(d.reason));
   json_object_set_new(json, "severity", json_string(PolicySeverityName(d.finding.severity)));
   json_object_set_new(json, "priority", json_integer(d.finding.priority));
   if (d.finding.sourceType == FindingSourceType::ADVISORY)
   {
      json_object_set_new(json, "affectsEntryId", json_string_t(d.finding.sourceSubId));
      json_object_set_new(json, "confidence", json_string_t(FindingConfidenceName(d.finding.confidence)));
      json_object_set_new(json, "platform", !d.platform.isEmpty() ? json_string_t(d.platform) : json_null());
      json_object_set_new(json, "fixedVersions", d.fixedVersions.toJson());
      if (includeSource)
      {
         json_object_set_new(json, "cvssScore", CvssScoreToJson(d.cvssScore));
         json_object_set_new(json, "knownExploited", json_boolean(d.knownExploited));
         if (d.knownExploited && (d.knownExploitedDueDate != 0))
            json_object_set_new(json, "knownExploitedDueDate", AdvisoryDateToJson(d.knownExploitedDueDate));
         json_object_set_new(json, "epssScore", EpssValueToJson(d.epssScore));
      }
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
      wchar_t userName[MAX_USER_NAME];
      json_object_set_new(suppression, "user", json_string_t(ResolveUserId(d.suppressionUserId, userName, true)));
      json_object_set_new(suppression, "time", json_time_string(d.suppressionTime));
      json_object_set_new(suppression, "comments", json_string_t(d.suppressionComments));
      json_object_set_new(json, "suppression", suppression);
   }
   return json;
}

/**
 * Count findings by effective state
 */
static json_t *CountFindingsByState(const ObjectArray<FindingDetails>& details)
{
   int counts[4] = { 0, 0, 0, 0 };
   for(int i = 0; i < details.size(); i++)
      counts[static_cast<int>(details.get(i)->state)]++;

   json_t *json = json_object();
   json_object_set_new(json, "violation", json_integer(counts[static_cast<int>(FindingState::VIOLATION)]));
   json_object_set_new(json, "notAssessable", json_integer(counts[static_cast<int>(FindingState::NOT_ASSESSABLE)]));
   json_object_set_new(json, "suppressed", json_integer(counts[static_cast<int>(FindingState::SUPPRESSED)]));
   json_object_set_new(json, "compliant", json_integer(counts[static_cast<int>(FindingState::COMPLIANT)]));
   return json;
}

/**
 * Add findings that pass the filter to the output, up to given limit
 */
static void AddFindings(json_t *output, ObjectArray<FindingDetails> *details, const StateFilter& filter, int limit, bool includeObject, bool includeSource)
{
   SortFindings(details);
   json_t *findings = json_array();
   int matched = 0;
   for(int i = 0; i < details->size(); i++)
   {
      const FindingDetails *d = details->get(i);
      if (!filter.matches(d->state))
         continue;
      matched++;
      if (matched <= limit)
         json_array_append_new(findings, FindingToJson(*d, includeObject, includeSource));
   }
   json_object_set_new(output, "findings", findings);
   json_object_set_new(output, "matchingFindings", json_integer(matched));
   json_object_set_new(output, "truncated", json_boolean(matched > limit));
}

/**
 * Remove findings of objects not accessible by the user
 */
static void RemoveInaccessibleFindings(ObjectArray<FindingDetails> *details, uint32_t userId)
{
   for(int i = 0; i < details->size(); i++)
   {
      shared_ptr<NetObj> object = FindObjectById(details->get(i)->finding.objectId);
      if ((object == nullptr) || !object->checkAccessRights(userId, OBJECT_ACCESS_READ))
      {
         details->remove(i);
         i--;
      }
   }
}

/**
 * Status of advisory data in use
 */
static json_t *AdvisoryDataStatusToJson(const AdvisoryData& advisoryData)
{
   BundleImportRecord datasetBundle, enrichmentBundle;
   bool hasDatasetBundle = GetLastImportedBundle(BundleType::FULL, L"", &datasetBundle) && (datasetBundle.id != 0);
   bool hasEnrichmentBundle = GetEnrichmentSourceBundle(&enrichmentBundle) && (enrichmentBundle.id != 0);

   json_t *json = json_object();
   json_object_set_new(json, "vulnerabilities", json_integer(advisoryData.dataset->getRecords().size()));
   json_object_set_new(json, "knownExploited", json_integer(advisoryData.enrichment->getKevCount()));
   if (hasDatasetBundle)
   {
      json_object_set_new(json, "publisher", json_string_t(datasetBundle.publisher));
      json_object_set_new(json, "bundleCreated", json_time_string(datasetBundle.creationTime));
      json_object_set_new(json, "bundleImported", json_time_string(datasetBundle.importTime));
   }
   else
   {
      json_object_set_new(json, "publisher", json_null());
      json_object_set_new(json, "bundleCreated", json_null());
      json_object_set_new(json, "bundleImported", json_null());
   }
   json_object_set_new(json, "enrichmentCreated", hasEnrichmentBundle ? json_time_string(enrichmentBundle.creationTime) : json_null());
   return json;
}

/**
 * Tool: get-assessment-overview
 */
static AIToolResult F_GetAssessmentOverview(json_t *arguments, uint32_t userId)
{
   int limit = GetLimit(arguments, DEFAULT_OBJECT_LIMIT);

   StructArray<ObjectFindingSummary> summaries(0, 256);
   if (!GetObjectFindingSummaries(userId, &summaries))
      return AIToolResult::error("Database error while reading assessment findings");

   json_t *output = json_object();
   json_object_set_new(output, "advisoryData", AdvisoryDataStatusToJson(GetAdvisoryData()));

   unique_ptr<SharedObjectArray<Policy>> policies = GetPolicies();
   int enabledPolicies = 0;
   for(int i = 0; i < policies->size(); i++)
   {
      if (policies->get(i)->isEnabled())
         enabledPolicies++;
   }
   json_t *policyCounts = json_object();
   json_object_set_new(policyCounts, "total", json_integer(policies->size()));
   json_object_set_new(policyCounts, "enabled", json_integer(enabledPolicies));
   json_object_set_new(output, "policies", policyCounts);

   int withViolations = 0, exposed = 0, possiblyExposed = 0, knownExploited = 0;
   for(int i = 0; i < summaries.size(); i++)
   {
      const ObjectFindingSummary *s = summaries.get(i);
      if (s->violations > 0)
         withViolations++;
      if (s->exposures > 0)
         exposed++;
      else if (s->possibleExposures > 0)
         possiblyExposed++;
      if (s->knownExploited > 0)
         knownExploited++;
   }
   json_t *objectCounts = json_object();
   json_object_set_new(objectCounts, "withFindings", json_integer(summaries.size()));
   json_object_set_new(objectCounts, "withPolicyViolations", json_integer(withViolations));
   json_object_set_new(objectCounts, "exposed", json_integer(exposed));
   json_object_set_new(objectCounts, "possiblyExposed", json_integer(possiblyExposed));
   json_object_set_new(objectCounts, "exposedToKnownExploited", json_integer(knownExploited));
   json_object_set_new(output, "objects", objectCounts);

   // Objects with open findings, most urgent first
   summaries.sort(
      [] (const ObjectFindingSummary *s1, const ObjectFindingSummary *s2) -> int
      {
         if (s1->maxPriority != s2->maxPriority)
            return s2->maxPriority - s1->maxPriority;
         if (s1->knownExploited != s2->knownExploited)
            return s2->knownExploited - s1->knownExploited;
         return (s2->exposures + s2->violations) - (s1->exposures + s1->violations);
      });
   json_t *topObjects = json_array();
   int openCount = 0;
   for(int i = 0; i < summaries.size(); i++)
   {
      const ObjectFindingSummary *s = summaries.get(i);
      if ((s->violations == 0) && (s->notAssessable == 0) && (s->exposures == 0) && (s->possibleExposures == 0))
         continue;
      openCount++;
      if (openCount > limit)
         continue;

      json_t *json = json_object();
      json_object_set_new(json, "id", json_integer(s->objectId));
      shared_ptr<NetObj> object = FindObjectById(s->objectId);
      json_object_set_new(json, "name", (object != nullptr) ? json_string_t(object->getName()) : json_null());
      json_object_set_new(json, "policyViolations", json_integer(s->violations));
      json_object_set_new(json, "policyNotAssessable", json_integer(s->notAssessable));
      json_object_set_new(json, "exposures", json_integer(s->exposures));
      json_object_set_new(json, "possibleExposures", json_integer(s->possibleExposures));
      json_object_set_new(json, "knownExploitedExposures", json_integer(s->knownExploited));
      json_object_set_new(json, "suppressed", json_integer(s->suppressed));
      json_object_set_new(json, "maxPriority", json_integer(s->maxPriority));
      json_array_append_new(topObjects, json);
   }
   json_object_set_new(output, "objectsWithOpenFindings", topObjects);
   json_object_set_new(output, "objectsWithOpenFindingsTotal", json_integer(openCount));
   json_object_set_new(output, "truncated", json_boolean(openCount > limit));
   return JsonToString(output);
}

/**
 * Tool: get-assessment-findings
 */
static AIToolResult F_GetAssessmentFindings(json_t *arguments, uint32_t userId)
{
   const char *objectRef = json_object_get_string_utf8(arguments, "object", nullptr);
   if ((objectRef == nullptr) || (*objectRef == 0))
      return AIToolResult::error("Object name or ID must be provided");

   shared_ptr<NetObj> object = FindObjectByNameOrId(arguments, "object");
   if (object == nullptr)
      return AIToolResult::error(std::string("Object \"") + objectRef + "\" not found");
   if (!object->checkAccessRights(userId, OBJECT_ACCESS_READ))
      return AIToolResult::error("Access denied");

   StateFilter filter;
   std::string error = ParseStateFilter(arguments, "violation,not-assessable,suppressed", &filter);
   if (!error.empty())
      return AIToolResult::error(error);

   const char *source = json_object_get_string_utf8(arguments, "source", "");
   int sourceType;
   if ((*source == 0) || !stricmp(source, "all"))
      sourceType = -1;
   else if (!stricmp(source, "policy"))
      sourceType = static_cast<int>(FindingSourceType::POLICY);
   else if (!stricmp(source, "advisory"))
      sourceType = static_cast<int>(FindingSourceType::ADVISORY);
   else
      return AIToolResult::error(std::string("Invalid source \"") + source + "\" (valid sources are policy, advisory, all)");

   ObjectArray<FindingDetails> details(0, 32, Ownership::True);
   if (!LoadObjectFindingDetails(object->getId(), &details))
      return AIToolResult::error("Database error while reading assessment findings");
   if (sourceType != -1)
   {
      for(int i = 0; i < details.size(); i++)
      {
         if (static_cast<int>(details.get(i)->finding.sourceType) != sourceType)
         {
            details.remove(i);
            i--;
         }
      }
   }

   json_t *output = json_object();
   json_object_set_new(output, "objectId", json_integer(object->getId()));
   json_object_set_new(output, "objectName", json_string_t(object->getName()));
   json_object_set_new(output, "assessed", json_boolean(object->getObjectClass() == OBJECT_NODE));
   json_object_set_new(output, "counts", CountFindingsByState(details));
   AddFindings(output, &details, filter, GetLimit(arguments, DEFAULT_FINDING_LIMIT), false, true);
   return JsonToString(output);
}

/**
 * Get CVSS score threshold from tool arguments (multiplied by 10). Returns -1 if not given.
 */
static int32_t GetCvssThreshold(json_t *arguments)
{
   json_t *value = json_object_get(arguments, "min_cvss");
   if (json_is_number(value))
      return static_cast<int32_t>(json_number_value(value) * 10 + 0.5);
   if (json_is_string(value) && (*json_string_value(value) != 0))
      return static_cast<int32_t>(strtod(json_string_value(value), nullptr) * 10 + 0.5);
   return -1;
}

/**
 * Check if vulnerability record has affects entry for given platform
 */
static bool RecordAffectsPlatform(const VulnRecord& record, const wchar_t *platform)
{
   for(int i = 0; i < record.getAffects().size(); i++)
   {
      const AffectsEntry *entry = record.getAffects().get(i);
      if (!entry->notAffected && !wcsicmp(entry->platform, platform))
         return true;
   }
   return false;
}

/**
 * Vulnerability with exposure counts, for sorting
 */
struct VulnerabilityListEntry
{
   const wchar_t *id;
   const VulnerabilityExposure *exposure;
   const VulnRecord *record;
   const VulnEnrichment *enrichment;
};

/**
 * Tool: get-vulnerabilities
 */
static AIToolResult F_GetVulnerabilities(json_t *arguments, uint32_t userId)
{
   bool exposedOnly = json_object_get_boolean(arguments, "exposed_only", true);
   bool knownExploitedOnly = json_object_get_boolean(arguments, "known_exploited_only", false);
   int32_t minCvss = GetCvssThreshold(arguments);
   String platform(json_object_get_string_utf8(arguments, "platform", ""), "UTF-8");
   StringBuffer searchPattern;
   const char *search = json_object_get_string_utf8(arguments, "search", "");
   if (*search != 0)
   {
      searchPattern.append(L'*');
      searchPattern.appendUtf8String(search);
      searchPattern.append(L'*');
   }
   int limit = GetLimit(arguments, DEFAULT_VULNERABILITY_LIMIT);

   StringObjectMap<VulnerabilityExposure> exposure(Ownership::True);
   if (!GetVulnerabilityExposure(userId, &exposure))
      return AIToolResult::error("Database error while reading assessment findings");

   AdvisoryData advisoryData = GetAdvisoryData();
   StructArray<VulnerabilityListEntry> entries(0, 256);
   exposure.forEach(
      [&] (const wchar_t *id, VulnerabilityExposure *e) -> EnumerationCallbackResult
      {
         if (exposedOnly && (e->exposed == 0) && (e->possiblyExposed == 0))
            return _CONTINUE;

         VulnerabilityListEntry entry;
         entry.id = id;
         entry.exposure = e;
         entry.record = advisoryData.dataset->findRecord(id);
         entry.enrichment = advisoryData.enrichment->find(id);
         if (knownExploitedOnly && ((entry.enrichment == nullptr) || !entry.enrichment->kev))
            return _CONTINUE;
         if ((minCvss >= 0) && ((entry.record == nullptr) || (entry.record->getCvssScore() < minCvss)))
            return _CONTINUE;
         if (!platform.isEmpty() && ((entry.record == nullptr) || !RecordAffectsPlatform(*entry.record, platform)))
            return _CONTINUE;
         if (!searchPattern.isEmpty() && !MatchStringW(searchPattern, id, false) &&
             ((entry.record == nullptr) || !MatchStringW(searchPattern, entry.record->getTitle(), false)))
            return _CONTINUE;
         entries.add(entry);
         return _CONTINUE;
      });

   // Known exploited first, then by number of exposed objects, then by CVSS score
   entries.sort(
      [] (const VulnerabilityListEntry *e1, const VulnerabilityListEntry *e2) -> int
      {
         bool kev1 = (e1->enrichment != nullptr) && e1->enrichment->kev;
         bool kev2 = (e2->enrichment != nullptr) && e2->enrichment->kev;
         if (kev1 != kev2)
            return kev1 ? -1 : 1;
         if (e1->exposure->exposed != e2->exposure->exposed)
            return e2->exposure->exposed - e1->exposure->exposed;
         int32_t cvss1 = (e1->record != nullptr) ? e1->record->getCvssScore() : -1;
         int32_t cvss2 = (e2->record != nullptr) ? e2->record->getCvssScore() : -1;
         if (cvss1 != cvss2)
            return cvss2 - cvss1;
         return e2->exposure->possiblyExposed - e1->exposure->possiblyExposed;
      });

   json_t *vulnerabilities = json_array();
   for(int i = 0; (i < entries.size()) && (i < limit); i++)
   {
      const VulnerabilityListEntry *entry = entries.get(i);
      json_t *json = json_object();
      json_object_set_new(json, "id", json_string_t(entry->id));
      if (entry->record != nullptr)
      {
         json_object_set_new(json, "title", json_string_t(entry->record->getTitle()));
         json_object_set_new(json, "cvssScore", CvssScoreToJson(entry->record->getCvssScore()));
         json_object_set_new(json, "published", json_time_string(entry->record->getPublicationTime()));
         if (entry->record->isWithdrawn())
            json_object_set_new(json, "withdrawn", json_true());
      }
      else
      {
         json_object_set_new(json, "title", json_null());
         json_object_set_new(json, "inDataset", json_false());
      }
      bool kev = (entry->enrichment != nullptr) && entry->enrichment->kev;
      json_object_set_new(json, "knownExploited", json_boolean(kev));
      if (kev && (entry->enrichment->kevDue != 0))
         json_object_set_new(json, "knownExploitedDueDate", AdvisoryDateToJson(entry->enrichment->kevDue));
      json_object_set_new(json, "epssScore", (entry->enrichment != nullptr) ? EpssValueToJson(entry->enrichment->epssScore) : json_null());

      json_t *objects = json_object();
      json_object_set_new(objects, "exposed", json_integer(entry->exposure->exposed));
      json_object_set_new(objects, "possiblyExposed", json_integer(entry->exposure->possiblyExposed));
      json_object_set_new(objects, "suppressed", json_integer(entry->exposure->suppressed));
      json_object_set_new(objects, "notExposed", json_integer(entry->exposure->notExposed));
      json_object_set_new(json, "objects", objects);
      json_array_append_new(vulnerabilities, json);
   }

   json_t *output = json_object();
   json_object_set_new(output, "vulnerabilities", vulnerabilities);
   json_object_set_new(output, "matchingVulnerabilities", json_integer(entries.size()));
   json_object_set_new(output, "truncated", json_boolean(entries.size() > limit));
   return JsonToString(output);
}

/**
 * Copy member of a document if it is present
 */
static inline void CopyMember(json_t *destination, json_t *source, const char *name)
{
   json_t *value = json_object_get(source, name);
   if (value != nullptr)
      json_object_set_new(destination, name, json_deep_copy(value));
}

/**
 * Tool: get-vulnerability-details
 */
static AIToolResult F_GetVulnerabilityDetails(json_t *arguments, uint32_t userId)
{
   const char *idText = json_object_get_string_utf8(arguments, "vulnerability", nullptr);
   if ((idText == nullptr) || (*idText == 0))
      return AIToolResult::error("Vulnerability ID must be provided");
   String id(idText, "UTF-8");

   StateFilter filter;
   std::string error = ParseStateFilter(arguments, "violation,not-assessable,suppressed", &filter);
   if (!error.empty())
      return AIToolResult::error(error);

   AdvisoryData advisoryData = GetAdvisoryData();
   const VulnRecord *record = advisoryData.dataset->findRecord(id);
   if (record == nullptr)
      return AIToolResult::error(std::string("Vulnerability \"") + idText + "\" is not in the advisory data in use");

   json_t *output = json_object();
   json_object_set_new(output, "id", json_string_t(record->getId()));
   json_object_set_new(output, "title", json_string_t(record->getTitle()));
   json_object_set_new(output, "description", (*record->getDescription() != 0) ? json_string(record->getDescription()) : json_null());
   json_object_set_new(output, "cvssScore", CvssScoreToJson(record->getCvssScore()));
   json_object_set_new(output, "cvssVector", (*record->getCvssVector() != 0) ? json_string_t(record->getCvssVector()) : json_null());
   json_object_set_new(output, "published", json_time_string(record->getPublicationTime()));
   json_object_set_new(output, "modified", json_time_string(record->getModificationTime()));
   json_object_set_new(output, "withdrawn", json_boolean(record->isWithdrawn()));
   CopyMember(output, record->getJson(), "aliases");
   CopyMember(output, record->getJson(), "cwe");
   CopyMember(output, record->getJson(), "references");
   CopyMember(output, record->getJson(), "remediation");

   const VulnEnrichment *enrichment = advisoryData.enrichment->find(record->getId());
   if ((enrichment != nullptr) && enrichment->kev)
   {
      json_t *kev = json_object();
      json_object_set_new(kev, "added", AdvisoryDateToJson(enrichment->kevAdded));
      json_object_set_new(kev, "due", AdvisoryDateToJson(enrichment->kevDue));
      json_object_set_new(kev, "ransomware", json_boolean(enrichment->kevRansomware));
      json_object_set_new(output, "knownExploited", kev);
   }
   else
   {
      json_object_set_new(output, "knownExploited", json_null());
   }
   if ((enrichment != nullptr) && (enrichment->epssScore >= 0))
   {
      json_t *epss = json_object();
      json_object_set_new(epss, "score", EpssValueToJson(enrichment->epssScore));
      json_object_set_new(epss, "percentile", EpssValueToJson(enrichment->epssPercentile));
      json_object_set_new(epss, "date", AdvisoryDateToJson(enrichment->epssDate));
      json_object_set_new(output, "epss", epss);
   }
   else
   {
      json_object_set_new(output, "epss", json_null());
   }

   json_t *affects = json_array();
   for(int i = 0; i < record->getAffects().size(); i++)
   {
      const AffectsEntry *entry = record->getAffects().get(i);
      json_t *json = json_object();
      json_object_set_new(json, "id", json_string_t(entry->aid));
      json_object_set_new(json, "platform", json_string_t(entry->platform));
      json_object_set_new(json, "status", json_string(entry->notAffected ? "not_affected" : "affected"));
      json_object_set_new(json, "quality", json_string_t(AdvisoryQualityName(entry->quality)));
      json_object_set_new(json, "conditional", json_boolean(entry->conditional));
      json_object_set_new(json, "fixedIn", entry->fixedIn.toJson());
      json_array_append_new(affects, json);
   }
   json_object_set_new(output, "affects", affects);

   ObjectArray<FindingDetails> details(0, 256, Ownership::True);
   if (!LoadSourceFindingDetails(FindingSourceType::ADVISORY, record->getId(), &details))
   {
      json_decref(output);
      return AIToolResult::error("Database error while reading assessment findings");
   }
   RemoveInaccessibleFindings(&details, userId);
   json_object_set_new(output, "counts", CountFindingsByState(details));
   AddFindings(output, &details, filter, GetLimit(arguments, DEFAULT_FINDING_LIMIT), true, false);
   return JsonToString(output);
}

/**
 * Create JSON object with description of compliance policy
 */
static json_t *PolicyToJson(const Policy& policy)
{
   const PolicyDefinition& definition = policy.getDefinition();
   json_t *json = json_object();
   json_object_set_new(json, "id", json_string_t(policy.getId()));
   json_object_set_new(json, "title", json_string_t(definition.getTitle()));
   json_object_set_new(json, "description", json_deep_copy(json_object_get(definition.getJson(), "description")));
   json_object_set_new(json, "severity", json_string(PolicySeverityName(definition.getSeverity())));
   json_object_set_new(json, "enabled", json_boolean(policy.isEnabled()));
   json_object_set_new(json, "assignments", json_integer(policy.getAssignments().size()));
   CopyMember(json, definition.getJson(), "tags");
   return json;
}

/**
 * Tool: get-compliance-policies
 */
static AIToolResult F_GetCompliancePolicies(json_t *arguments, uint32_t userId)
{
   StringObjectMap<PolicyFindingCounts> counts(Ownership::True);
   if (!GetPolicyFindingCounts(userId, &counts))
      return AIToolResult::error("Database error while reading assessment findings");

   unique_ptr<SharedObjectArray<Policy>> policies = GetPolicies();
   json_t *output = json_array();
   for(int i = 0; i < policies->size(); i++)
   {
      const Policy *policy = policies->get(i);
      json_t *json = PolicyToJson(*policy);
      const PolicyFindingCounts *c = counts.get(policy->getId());
      json_t *findings = json_object();
      json_object_set_new(findings, "objects", json_integer((c != nullptr) ? c->total : 0));
      json_object_set_new(findings, "compliant", json_integer((c != nullptr) ? c->compliant : 0));
      json_object_set_new(findings, "violation", json_integer((c != nullptr) ? c->violations : 0));
      json_object_set_new(findings, "notAssessable", json_integer((c != nullptr) ? c->notAssessable : 0));
      json_object_set_new(findings, "suppressed", json_integer((c != nullptr) ? c->suppressed : 0));
      json_object_set_new(json, "findings", findings);
      json_array_append_new(output, json);
   }
   return JsonToString(output);
}

/**
 * Tool: get-compliance-policy-findings
 */
static AIToolResult F_GetCompliancePolicyFindings(json_t *arguments, uint32_t userId)
{
   const char *idText = json_object_get_string_utf8(arguments, "policy", nullptr);
   if ((idText == nullptr) || (*idText == 0))
      return AIToolResult::error("Policy ID must be provided");

   StateFilter filter;
   std::string error = ParseStateFilter(arguments, "open", &filter);
   if (!error.empty())
      return AIToolResult::error(error);

   shared_ptr<Policy> policy = FindPolicy(String(idText, "UTF-8"));
   if (policy == nullptr)
      return AIToolResult::error(std::string("Compliance policy \"") + idText + "\" not found");

   ObjectArray<FindingDetails> details(0, 256, Ownership::True);
   if (!LoadSourceFindingDetails(FindingSourceType::POLICY, policy->getId(), &details))
      return AIToolResult::error("Database error while reading assessment findings");
   RemoveInaccessibleFindings(&details, userId);

   json_t *output = PolicyToJson(*policy);
   CopyMember(output, policy->getDefinition().getJson(), "check");
   CopyMember(output, policy->getDefinition().getJson(), "remediation");
   json_object_set_new(output, "counts", CountFindingsByState(details));
   AddFindings(output, &details, filter, GetLimit(arguments, DEFAULT_FINDING_LIMIT), true, false);
   return JsonToString(output);
}

/**
 * Register AI skill with assessment tools
 */
void RegisterAITools()
{
   RegisterAISkill(
      "device-assessment",
      "Compliance and vulnerability assessment of network devices: results of compliance policies (required device state "
      "checked against firmware, stored configuration and object attributes) and exposure to vulnerabilities from vendor "
      "security advisories (CVE) matched against device firmware. Use this skill to find vulnerable or non-compliant devices, "
      "check if a CVE affects the network, explain why a device is or is not exposed, and prioritize firmware upgrades.",
      "@device-assessment.md",
      {
         AITool(
            "get-assessment-overview",
            "Get server-wide assessment summary: status of vulnerability data, number of compliance policies, number of objects "
            "with policy violations and exposures, and objects with open findings, most urgent first.",
            {
               { "limit", "maximum number of objects to list (default 20)", "integer" }
            },
            F_GetAssessmentOverview, AI_TOOL_READ_ONLY),
         AITool(
            "get-assessment-findings",
            "Get assessment findings of one object: compliance policy results and vulnerability exposures with state, "
            "reason for unknown result, priority, fixed versions and evidence (firmware version, configuration lines checked).",
            {
               { "object", "name or ID of the object (mandatory)" },
               { "source", "finding source: policy, advisory, or all (default all)" },
               { "state", "comma separated finding states: violation, not-assessable, suppressed, compliant, open (violation and not-assessable), all (default violation,not-assessable,suppressed)" },
               { "limit", "maximum number of findings to return (default 100)", "integer" }
            },
            F_GetAssessmentFindings, AI_TOOL_READ_ONLY),
         AITool(
            "get-vulnerabilities",
            "List vulnerabilities found on monitored objects with number of exposed objects, CVSS score and exploitation data "
            "(known exploited, EPSS). Known exploited vulnerabilities are listed first, then by number of exposed objects.",
            {
               { "exposed_only", "list only vulnerabilities with exposed or possibly exposed objects (default true)", "boolean" },
               { "known_exploited_only", "list only vulnerabilities known to be exploited (default false)", "boolean" },
               { "min_cvss", "minimum CVSS score", "number" },
               { "platform", "firmware platform ID, such as junos, routeros, ios-xe" },
               { "search", "text to search in vulnerability ID and title" },
               { "limit", "maximum number of vulnerabilities to return (default 50)", "integer" }
            },
            F_GetVulnerabilities, AI_TOOL_READ_ONLY),
         AITool(
            "get-vulnerability-details",
            "Get vulnerability record (description, CVSS, exploitation data, affected platforms with fixed versions, remediation, "
            "references) and its findings on monitored objects.",
            {
               { "vulnerability", "vulnerability ID, such as CVE-2026-1234 (mandatory)" },
               { "state", "comma separated finding states to list: violation (exposed), not-assessable (possibly exposed), suppressed, compliant (not exposed), open, all (default violation,not-assessable,suppressed)" },
               { "limit", "maximum number of findings to return (default 100)", "integer" }
            },
            F_GetVulnerabilityDetails, AI_TOOL_READ_ONLY),
         AITool(
            "get-compliance-policies",
            "List compliance policies with severity, description and number of objects by result.",
            { },
            F_GetCompliancePolicies, AI_TOOL_READ_ONLY),
         AITool(
            "get-compliance-policy-findings",
            "Get compliance policy with its check and remediation, and its findings on monitored objects.",
            {
               { "policy", "policy ID (mandatory)" },
               { "state", "comma separated finding states: violation, not-assessable, suppressed, compliant, open (violation and not-assessable), all (default open)" },
               { "limit", "maximum number of findings to return (default 100)", "integer" }
            },
            F_GetCompliancePolicyFindings, AI_TOOL_READ_ONLY)
      });
}
