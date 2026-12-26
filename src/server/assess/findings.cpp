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
** File: findings.cpp
**
**/

#include "assess.h"

/**
 * ID generators (initialized from database on startup)
 */
static std::atomic<int64_t> s_lastFindingId(0);
static VolatileCounter s_lastSuppressionId = 0;

/**
 * Initialize finding and suppression ID generators
 */
void InitFindings()
{
   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
   DB_RESULT hResult = DBSelect(hdb, L"SELECT max(id) FROM assess_findings");
   if (hResult != nullptr)
   {
      if (DBGetNumRows(hResult) > 0)
         s_lastFindingId = DBGetFieldInt64(hResult, 0, 0);
      DBFreeResult(hResult);
   }
   hResult = DBSelect(hdb, L"SELECT max(id) FROM assess_suppressions");
   if (hResult != nullptr)
   {
      if (DBGetNumRows(hResult) > 0)
         s_lastSuppressionId = DBGetFieldLong(hResult, 0, 0);
      DBFreeResult(hResult);
   }
   DBConnectionPoolReleaseConnection(hdb);
}

/**
 * Columns of finding without evidence and timestamps, and all columns
 */
#define FINDING_KEY_COLUMNS   L"id,object_id,component_index,source_type,source_id,source_sub_id,result,reason,severity,confidence,priority,reported"
#define FINDING_COLUMNS       FINDING_KEY_COLUMNS L",evidence,first_seen,last_changed,last_evaluated"

/**
 * Read findings from query result. Evidence and timestamps are read only if result has all columns.
 */
static void ReadFindings(DB_RESULT hResult, bool allColumns, ObjectArray<AssessmentFinding> *findings)
{
   int count = DBGetNumRows(hResult);
   for(int i = 0; i < count; i++)
   {
      auto f = new AssessmentFinding();
      f->id = DBGetFieldInt64(hResult, i, 0);
      f->objectId = DBGetFieldUInt32(hResult, i, 1);
      f->componentIndex = DBGetFieldLong(hResult, i, 2);
      f->sourceType = static_cast<FindingSourceType>(DBGetFieldLong(hResult, i, 3));
      DBGetField(hResult, i, 4, f->sourceId, MAX_FINDING_SOURCE_ID_LENGTH);
      DBGetField(hResult, i, 5, f->sourceSubId, MAX_FINDING_SOURCE_ID_LENGTH);
      f->result = static_cast<FindingResult>(DBGetFieldLong(hResult, i, 6));
      f->reason = DBGetFieldLong(hResult, i, 7);
      f->severity = DBGetFieldLong(hResult, i, 8);
      f->confidence = DBGetFieldLong(hResult, i, 9);
      f->priority = DBGetFieldLong(hResult, i, 10);
      f->reported = (DBGetFieldLong(hResult, i, 11) != 0);
      if (allColumns)
      {
         char *evidence = DBGetFieldUTF8(hResult, i, 12, nullptr, 0);
         if (evidence != nullptr)
         {
            f->evidence = evidence;
            MemFree(evidence);
         }
         f->firstSeen = static_cast<time_t>(DBGetFieldInt64(hResult, i, 13));
         f->lastChanged = static_cast<time_t>(DBGetFieldInt64(hResult, i, 14));
         f->lastEvaluated = static_cast<time_t>(DBGetFieldInt64(hResult, i, 15));
      }
      else
      {
         f->firstSeen = f->lastChanged = f->lastEvaluated = 0;
      }
      findings->add(f);
   }
}

/**
 * Columns of suppression
 */
#define SUPPRESSION_COLUMNS   L"id,object_id,component_index,source_type,source_id,source_sub_id,user_id,suppression_time,comments"

/**
 * Read suppressions from query result
 */
static void ReadSuppressions(DB_RESULT hResult, ObjectArray<FindingSuppression> *suppressions)
{
   int count = DBGetNumRows(hResult);
   for(int i = 0; i < count; i++)
   {
      auto s = new FindingSuppression();
      s->id = DBGetFieldUInt32(hResult, i, 0);
      s->objectId = DBGetFieldUInt32(hResult, i, 1);
      s->componentIndex = DBGetFieldLong(hResult, i, 2);
      s->sourceType = static_cast<FindingSourceType>(DBGetFieldLong(hResult, i, 3));
      DBGetField(hResult, i, 4, s->sourceId, MAX_FINDING_SOURCE_ID_LENGTH);
      DBGetField(hResult, i, 5, s->sourceSubId, MAX_FINDING_SOURCE_ID_LENGTH);
      s->userId = DBGetFieldUInt32(hResult, i, 6);
      s->timestamp = static_cast<time_t>(DBGetFieldInt64(hResult, i, 7));
      s->comments = DBGetFieldAsString(hResult, i, 8);
      suppressions->add(s);
   }
}

/**
 * Load findings of an object
 */
bool LoadObjectFindings(DB_HANDLE hdb, uint32_t objectId, ObjectArray<AssessmentFinding> *findings)
{
   DB_STATEMENT hStmt = DBPrepare(hdb, L"SELECT " FINDING_COLUMNS L" FROM assess_findings WHERE object_id=?");
   if (hStmt == nullptr)
      return false;

   DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, objectId);
   DB_RESULT hResult = DBSelectPrepared(hStmt);
   if (hResult != nullptr)
   {
      ReadFindings(hResult, true, findings);
      DBFreeResult(hResult);
   }
   DBFreeStatement(hStmt);
   return hResult != nullptr;
}

/**
 * Load suppressions defined for an object
 */
bool LoadObjectSuppressions(DB_HANDLE hdb, uint32_t objectId, ObjectArray<FindingSuppression> *suppressions)
{
   DB_STATEMENT hStmt = DBPrepare(hdb, L"SELECT " SUPPRESSION_COLUMNS L" FROM assess_suppressions WHERE object_id=?");
   if (hStmt == nullptr)
      return false;

   DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, objectId);
   DB_RESULT hResult = DBSelectPrepared(hStmt);
   if (hResult != nullptr)
   {
      ReadSuppressions(hResult, suppressions);
      DBFreeResult(hResult);
   }
   DBFreeStatement(hStmt);
   return hResult != nullptr;
}

/**
 * Load findings of a source (compliance policy or vulnerability record) for all objects
 */
bool LoadSourceFindings(DB_HANDLE hdb, FindingSourceType sourceType, const wchar_t *sourceId, ObjectArray<AssessmentFinding> *findings)
{
   DB_STATEMENT hStmt = DBPrepare(hdb, L"SELECT " FINDING_COLUMNS L" FROM assess_findings WHERE source_type=? AND source_id=?");
   if (hStmt == nullptr)
      return false;

   wchar_t typeText[2] = { static_cast<wchar_t>(L'0' + static_cast<int>(sourceType)), 0 };
   DBBind(hStmt, 1, DB_SQLTYPE_VARCHAR, typeText, DB_BIND_STATIC);
   DBBind(hStmt, 2, DB_SQLTYPE_VARCHAR, sourceId, DB_BIND_STATIC);
   DB_RESULT hResult = DBSelectPrepared(hStmt);
   if (hResult != nullptr)
   {
      ReadFindings(hResult, true, findings);
      DBFreeResult(hResult);
   }
   DBFreeStatement(hStmt);
   return hResult != nullptr;
}

/**
 * Load suppressions of a source (compliance policy or vulnerability record) defined for all objects
 */
bool LoadSourceSuppressions(DB_HANDLE hdb, FindingSourceType sourceType, const wchar_t *sourceId, ObjectArray<FindingSuppression> *suppressions)
{
   DB_STATEMENT hStmt = DBPrepare(hdb, L"SELECT " SUPPRESSION_COLUMNS L" FROM assess_suppressions WHERE source_type=? AND source_id=?");
   if (hStmt == nullptr)
      return false;

   wchar_t typeText[2] = { static_cast<wchar_t>(L'0' + static_cast<int>(sourceType)), 0 };
   DBBind(hStmt, 1, DB_SQLTYPE_VARCHAR, typeText, DB_BIND_STATIC);
   DBBind(hStmt, 2, DB_SQLTYPE_VARCHAR, sourceId, DB_BIND_STATIC);
   DB_RESULT hResult = DBSelectPrepared(hStmt);
   if (hResult != nullptr)
   {
      ReadSuppressions(hResult, suppressions);
      DBFreeResult(hResult);
   }
   DBFreeStatement(hStmt);
   return hResult != nullptr;
}

/**
 * Load findings without evidence and timestamps, and suppressions, with given queries. Both queries must order
 * rows by object.
 */
static bool LoadFindingsByObject(const wchar_t *findingQuery, const wchar_t *suppressionQuery, ObjectArray<AssessmentFinding> *findings,
         ObjectArray<FindingSuppression> *suppressions)
{
   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
   DB_RESULT hResult = DBSelect(hdb, findingQuery);
   bool success = (hResult != nullptr);
   if (success)
   {
      ReadFindings(hResult, false, findings);
      DBFreeResult(hResult);

      hResult = DBSelect(hdb, suppressionQuery);
      success = (hResult != nullptr);
      if (success)
      {
         ReadSuppressions(hResult, suppressions);
         DBFreeResult(hResult);
      }
   }
   DBConnectionPoolReleaseConnection(hdb);
   return success;
}

/**
 * Select suppressions of given object from the list of suppressions ordered by object. Objects must be processed
 * in ascending order of their IDs; position in the list is kept between calls.
 */
static void SelectObjectSuppressions(const ObjectArray<FindingSuppression>& suppressions, uint32_t objectId, int *pos, ObjectArray<FindingSuppression> *selected)
{
   selected->clear();
   while((*pos < suppressions.size()) && (suppressions.get(*pos)->objectId < objectId))
      (*pos)++;
   while((*pos < suppressions.size()) && (suppressions.get(*pos)->objectId == objectId))
      selected->add(suppressions.get((*pos)++));
}

/**
 * Count findings of every policy by effective state. Only findings on objects accessible by given user are
 * counted. Policy without findings on such objects has no entry.
 */
bool GetPolicyFindingCounts(uint32_t userId, StringObjectMap<PolicyFindingCounts> *counts)
{
   ObjectArray<AssessmentFinding> findings(0, 1024, Ownership::True);
   ObjectArray<FindingSuppression> suppressions(0, 64, Ownership::True);
   if (!LoadFindingsByObject(L"SELECT " FINDING_KEY_COLUMNS L" FROM assess_findings WHERE source_type='0' ORDER BY object_id",
            L"SELECT " SUPPRESSION_COLUMNS L" FROM assess_suppressions WHERE source_type='0' ORDER BY object_id", &findings, &suppressions))
      return false;

   ObjectArray<FindingSuppression> objectSuppressions(0, 8, Ownership::False);
   uint32_t objectId = 0;
   bool accessible = false;
   int pos = 0;
   for(int i = 0; i < findings.size(); i++)
   {
      const AssessmentFinding *f = findings.get(i);
      if (f->objectId != objectId)
      {
         objectId = f->objectId;
         shared_ptr<NetObj> object = FindObjectById(objectId);
         accessible = (object != nullptr) && object->checkAccessRights(userId, OBJECT_ACCESS_READ);
         SelectObjectSuppressions(suppressions, objectId, &pos, &objectSuppressions);
      }
      if (!accessible)
         continue;

      PolicyFindingCounts *c = counts->get(f->sourceId);
      if (c == nullptr)
      {
         c = new PolicyFindingCounts();
         counts->set(f->sourceId, c);
      }
      c->total++;
      switch(GetEffectiveFindingState(*f, objectSuppressions))
      {
         case FindingState::COMPLIANT:
            c->compliant++;
            break;
         case FindingState::VIOLATION:
            c->violations++;
            break;
         case FindingState::NOT_ASSESSABLE:
            c->notAssessable++;
            break;
         case FindingState::SUPPRESSED:
            c->suppressed++;
            break;
      }
   }
   return true;
}

/**
 * Count objects with findings of every vulnerability record by the most significant effective state of
 * those findings on the object (exposed, then possibly exposed, then suppressed, then not exposed). Only
 * objects accessible by given user are counted. Record without findings on such objects has no entry.
 */
bool GetVulnerabilityExposure(uint32_t userId, StringObjectMap<VulnerabilityExposure> *exposure)
{
   ObjectArray<AssessmentFinding> findings(0, 1024, Ownership::True);
   ObjectArray<FindingSuppression> suppressions(0, 64, Ownership::True);
   if (!LoadFindingsByObject(L"SELECT " FINDING_KEY_COLUMNS L" FROM assess_findings WHERE source_type='1' ORDER BY object_id",
            L"SELECT " SUPPRESSION_COLUMNS L" FROM assess_suppressions WHERE source_type='1' ORDER BY object_id", &findings, &suppressions))
      return false;

   // IDs of vulnerability records are case sensitive
   exposure->setIgnoreCase(false);

   // Findings of one record on one object are not adjacent: state of the record on the object being processed is
   // kept in the entry of the record and is counted when another object comes.
   ObjectArray<FindingSuppression> objectSuppressions(0, 8, Ownership::False);
   uint32_t objectId = 0;
   bool accessible = false;
   int pos = 0;
   for(int i = 0; i < findings.size(); i++)
   {
      const AssessmentFinding *f = findings.get(i);
      if (f->objectId != objectId)
      {
         objectId = f->objectId;
         shared_ptr<NetObj> object = FindObjectById(objectId);
         accessible = (object != nullptr) && object->checkAccessRights(userId, OBJECT_ACCESS_READ);
         SelectObjectSuppressions(suppressions, objectId, &pos, &objectSuppressions);
      }
      if (!accessible)
         continue;

      VulnerabilityExposure *e = exposure->get(f->sourceId);
      if (e == nullptr)
      {
         e = new VulnerabilityExposure();
         exposure->set(f->sourceId, e);
      }
      if (e->currentObjectId != objectId)
      {
         e->countCurrentObject();
         e->currentObjectId = objectId;
         e->currentState = FindingState::COMPLIANT;
      }
      FindingState state = GetEffectiveFindingState(*f, objectSuppressions);
      if (VulnerabilityExposure::getStateRank(state) > VulnerabilityExposure::getStateRank(e->currentState))
         e->currentState = state;
   }
   exposure->forEach(
      [] (const wchar_t *id, VulnerabilityExposure *e) -> EnumerationCallbackResult
      {
         e->countCurrentObject();
         return _CONTINUE;
      });
   return true;
}

/**
 * Add summary of open findings of one object to the list
 */
static void AddObjectFindingSummary(ObjectFindingSummary *summary, const StringSet& exposed, const StringSet& possiblyExposed,
         const EnrichmentData& enrichment, StructArray<ObjectFindingSummary> *summaries)
{
   summary->exposures = static_cast<int32_t>(exposed.size());
   exposed.forEach(
      [summary, &enrichment] (const wchar_t *id) -> bool
      {
         const VulnEnrichment *e = enrichment.find(id);
         if ((e != nullptr) && e->kev)
            summary->knownExploited++;
         return true;
      });
   possiblyExposed.forEach(
      [summary, &exposed] (const wchar_t *id) -> bool
      {
         if (!exposed.contains(id))
            summary->possibleExposures++;
         return true;
      });
   summaries->add(summary);
}

/**
 * Get summary of findings of every object accessible by given user that has findings
 */
bool GetObjectFindingSummaries(uint32_t userId, StructArray<ObjectFindingSummary> *summaries)
{
   ObjectArray<AssessmentFinding> findings(0, 1024, Ownership::True);
   ObjectArray<FindingSuppression> suppressions(0, 64, Ownership::True);
   if (!LoadFindingsByObject(L"SELECT " FINDING_KEY_COLUMNS L" FROM assess_findings ORDER BY object_id",
            L"SELECT " SUPPRESSION_COLUMNS L" FROM assess_suppressions ORDER BY object_id", &findings, &suppressions))
      return false;

   shared_ptr<EnrichmentData> enrichment = GetAdvisoryData().enrichment;
   ObjectArray<FindingSuppression> objectSuppressions(0, 8, Ownership::False);
   StringSet exposed, possiblyExposed;
   ObjectFindingSummary summary;
   summary.objectId = 0;
   bool accessible = false;
   int pos = 0;
   for(int i = 0; i < findings.size(); i++)
   {
      const AssessmentFinding *f = findings.get(i);
      if (f->objectId != summary.objectId)
      {
         if (accessible)
            AddObjectFindingSummary(&summary, exposed, possiblyExposed, *enrichment, summaries);

         memset(&summary, 0, sizeof(ObjectFindingSummary));
         summary.objectId = f->objectId;
         exposed.clear();
         possiblyExposed.clear();
         shared_ptr<NetObj> object = FindObjectById(f->objectId);
         accessible = (object != nullptr) && object->checkAccessRights(userId, OBJECT_ACCESS_READ);
         SelectObjectSuppressions(suppressions, f->objectId, &pos, &objectSuppressions);
      }
      if (!accessible)
         continue;

      FindingState state = GetEffectiveFindingState(*f, objectSuppressions);
      switch(state)
      {
         case FindingState::VIOLATION:
            if (f->sourceType == FindingSourceType::POLICY)
               summary.violations++;
            else
               exposed.add(f->sourceId);
            break;
         case FindingState::NOT_ASSESSABLE:
            if (f->sourceType == FindingSourceType::POLICY)
               summary.notAssessable++;
            else
               possiblyExposed.add(f->sourceId);
            break;
         case FindingState::SUPPRESSED:
            summary.suppressed++;
            break;
         default:
            break;
      }
      if (((state == FindingState::VIOLATION) || (state == FindingState::NOT_ASSESSABLE)) && (f->priority > summary.maxPriority))
         summary.maxPriority = f->priority;
   }
   if (accessible)
      AddObjectFindingSummary(&summary, exposed, possiblyExposed, *enrichment, summaries);
   return true;
}

/**
 * Add details (effective state, source title, suppression) for loaded findings. Suppressions should include all
 * suppressions defined for objects the findings belong to. Findings are copied, so both source arrays can be
 * destroyed after the call.
 */
static void BuildFindingDetails(const ObjectArray<AssessmentFinding>& findings, const ObjectArray<FindingSuppression>& suppressions, ObjectArray<FindingDetails> *details)
{
   AdvisoryData advisoryData = GetAdvisoryData();
   for(int i = 0; i < findings.size(); i++)
   {
      const AssessmentFinding *f = findings.get(i);
      auto d = new FindingDetails();
      d->finding = *f;
      d->state = GetEffectiveFindingState(*f, suppressions);
      if (f->sourceType == FindingSourceType::POLICY)
      {
         shared_ptr<Policy> policy = FindPolicy(f->sourceId);
         d->title = (policy != nullptr) ? policy->getDefinition().getTitle() : f->sourceId;
      }
      else
      {
         const VulnRecord *record = advisoryData.dataset->findRecord(f->sourceId);
         d->title = ((record != nullptr) && (*record->getTitle() != 0)) ? record->getTitle() : f->sourceId;
         if (record != nullptr)
         {
            d->cvssScore = record->getCvssScore();
            d->cvssVector = record->getCvssVector();
         }
         const AffectsEntry *entry = advisoryData.dataset->findEntry(f->sourceId, f->sourceSubId);
         if (entry != nullptr)
         {
            d->platform = entry->platform;
            d->fixedVersions.addAll(entry->fixedIn);
         }
         const VulnEnrichment *enrichment = advisoryData.enrichment->find(f->sourceId);
         if (enrichment != nullptr)
         {
            d->knownExploited = enrichment->kev;
            d->knownExploitedDueDate = enrichment->kev ? enrichment->kevDue : 0;
            d->epssScore = enrichment->epssScore;
            d->epssPercentile = enrichment->epssPercentile;
         }
      }
      if (f->reason != 0)
         d->reason = String(AssessmentReasonName(static_cast<AssessmentReason>(f->reason)), "ASCII");
      for(int j = 0; j < suppressions.size(); j++)
      {
         const FindingSuppression *s = suppressions.get(j);
         if (s->matches(*f))
         {
            d->suppressionDefined = true;
            d->suppressionUserId = s->userId;
            d->suppressionTime = s->timestamp;
            d->suppressionComments = s->comments;
            break;
         }
      }
      details->add(d);
   }
}

/**
 * Load findings of an object with details
 */
bool LoadObjectFindingDetails(uint32_t objectId, ObjectArray<FindingDetails> *details)
{
   ObjectArray<AssessmentFinding> findings(0, 32, Ownership::True);
   ObjectArray<FindingSuppression> suppressions(0, 8, Ownership::True);
   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
   bool success = LoadObjectFindings(hdb, objectId, &findings) && LoadObjectSuppressions(hdb, objectId, &suppressions);
   DBConnectionPoolReleaseConnection(hdb);
   if (success)
      BuildFindingDetails(findings, suppressions, details);
   return success;
}

/**
 * Load findings of a source (compliance policy or vulnerability record) for all objects with details
 */
bool LoadSourceFindingDetails(FindingSourceType sourceType, const wchar_t *sourceId, ObjectArray<FindingDetails> *details)
{
   ObjectArray<AssessmentFinding> findings(0, 256, Ownership::True);
   ObjectArray<FindingSuppression> suppressions(0, 16, Ownership::True);
   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
   bool success = LoadSourceFindings(hdb, sourceType, sourceId, &findings) && LoadSourceSuppressions(hdb, sourceType, sourceId, &suppressions);
   DBConnectionPoolReleaseConnection(hdb);
   if (success)
      BuildFindingDetails(findings, suppressions, details);
   return success;
}

/**
 * Get findings of an object as table for data collection
 */
DataCollectionError GetAssessmentTable(DataCollectionTarget *object, const wchar_t *name, shared_ptr<Table> *value)
{
   if (wcsicmp(name, L"Assessment.Findings") != 0)
      return DCE_NOT_SUPPORTED;

   ObjectArray<FindingDetails> details(0, 32, Ownership::True);
   if (!LoadObjectFindingDetails(object->getId(), &details))
      return DCE_COLLECTION_ERROR;

   auto table = make_shared<Table>();
   table->addColumn(L"SOURCE_TYPE", DCI_DT_STRING, L"Source type", true);
   table->addColumn(L"SOURCE_ID", DCI_DT_STRING, L"Source ID", true);
   table->addColumn(L"SOURCE_SUB_ID", DCI_DT_STRING, L"Source sub-ID", true);
   table->addColumn(L"TITLE", DCI_DT_STRING, L"Title");
   table->addColumn(L"STATE", DCI_DT_STRING, L"State");
   table->addColumn(L"RESULT", DCI_DT_STRING, L"Result");
   table->addColumn(L"SEVERITY", DCI_DT_INT, L"Severity");
   table->addColumn(L"REASON", DCI_DT_STRING, L"Reason");
   table->addColumn(L"SUPPRESSED", DCI_DT_INT, L"Suppressed");
   table->addColumn(L"FIRST_SEEN", DCI_DT_INT64, L"First seen");
   table->addColumn(L"LAST_CHANGED", DCI_DT_INT64, L"Last changed");
   table->addColumn(L"LAST_EVALUATED", DCI_DT_INT64, L"Last evaluated");
   table->addColumn(L"CONFIDENCE", DCI_DT_STRING, L"Confidence");
   table->addColumn(L"PRIORITY", DCI_DT_INT, L"Priority");
   table->addColumn(L"PLATFORM", DCI_DT_STRING, L"Platform");
   table->addColumn(L"CVSS_SCORE", DCI_DT_FLOAT, L"CVSS score");
   table->addColumn(L"KNOWN_EXPLOITED", DCI_DT_INT, L"Known exploited");
   table->addColumn(L"EPSS_SCORE", DCI_DT_FLOAT, L"EPSS score");
   for(int i = 0; i < details.size(); i++)
   {
      const FindingDetails *d = details.get(i);
      table->addRow();
      table->set(0, FindingSourceTypeName(d->finding.sourceType));
      table->set(1, d->finding.sourceId);
      table->set(2, d->finding.sourceSubId);
      table->set(3, d->title);
      table->set(4, FindingStateName(d->state));
      table->set(5, FindingResultName(d->finding.result));
      table->set(6, d->finding.severity);
      table->set(7, d->reason);
      table->set(8, (d->state == FindingState::SUPPRESSED) ? 1 : 0);
      table->set(9, static_cast<int64_t>(d->finding.firstSeen));
      table->set(10, static_cast<int64_t>(d->finding.lastChanged));
      table->set(11, static_cast<int64_t>(d->finding.lastEvaluated));
      table->set(12, FindingConfidenceName(d->finding.confidence));
      table->set(13, d->finding.priority);
      table->set(14, d->platform);
      if (d->cvssScore >= 0)
         table->set(15, d->cvssScore / 10.0, 1);
      table->set(16, d->knownExploited ? 1 : 0);
      if (d->epssScore >= 0)
         table->set(17, static_cast<double>(d->epssScore) / EPSS_SCALE, 5);
   }
   *value = table;
   return DCE_SUCCESS;
}

/**
 * Notify clients with read access to the object that its findings or their effective state were changed
 */
static void NotifyOnFindingsChange(const shared_ptr<NetObj>& object)
{
   NXCPMessage msg(CMD_NOTIFY, 0);
   msg.setField(VID_NOTIFICATION_CODE, static_cast<uint32_t>(NX_NOTIFY_ASSESSMENT_FINDINGS_CHANGED));
   msg.setField(VID_NOTIFICATION_DATA, object->getId());
   NotifyClientSessions(msg,
      [&object] (ClientSession *session) -> bool
      {
         return object->checkAccessRights(session->getUserId(), OBJECT_ACCESS_READ);
      });
}

/**
 * Get effective state of finding. This is the only place where effective state is computed: result gives
 * the base state, suppression hides violation or result that cannot be assessed, and then server modules
 * can adjust the state.
 */
FindingState GetEffectiveFindingState(const AssessmentFinding& finding, const ObjectArray<FindingSuppression>& suppressions)
{
   FindingState state;
   switch(finding.result)
   {
      case FindingResult::PASS:
         state = FindingState::COMPLIANT;
         break;
      case FindingResult::FAIL:
         state = FindingState::VIOLATION;
         break;
      default:
         state = FindingState::NOT_ASSESSABLE;
         break;
   }

   if (state != FindingState::COMPLIANT)
   {
      for(int i = 0; i < suppressions.size(); i++)
      {
         if (suppressions.get(i)->matches(finding))
         {
            state = FindingState::SUPPRESSED;
            break;
         }
      }
   }

   return AdjustFindingState(finding, state);
}

/**
 * Insert finding into database
 */
static bool InsertFinding(DB_HANDLE hdb, const AssessmentFinding& f)
{
   DB_STATEMENT hStmt = DBPrepare(hdb,
      L"INSERT INTO assess_findings (id,object_id,component_index,source_type,source_id,source_sub_id,result,reason,severity,evidence,first_seen,last_changed,last_evaluated,confidence,priority,reported)"
      L" VALUES (?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?)");
   if (hStmt == nullptr)
      return false;

   wchar_t sourceType[2] = { static_cast<wchar_t>(static_cast<int>(f.sourceType) + '0'), 0 };
   wchar_t result[2] = { static_cast<wchar_t>(static_cast<int>(f.result) + '0'), 0 };
   DBBind(hStmt, 1, DB_SQLTYPE_BIGINT, f.id);
   DBBind(hStmt, 2, DB_SQLTYPE_INTEGER, f.objectId);
   DBBind(hStmt, 3, DB_SQLTYPE_INTEGER, f.componentIndex);
   DBBind(hStmt, 4, DB_SQLTYPE_VARCHAR, sourceType, DB_BIND_STATIC);
   DBBind(hStmt, 5, DB_SQLTYPE_VARCHAR, f.sourceId, DB_BIND_STATIC);
   DBBind(hStmt, 6, DB_SQLTYPE_VARCHAR, f.sourceSubId, DB_BIND_STATIC);
   DBBind(hStmt, 7, DB_SQLTYPE_VARCHAR, result, DB_BIND_STATIC);
   DBBind(hStmt, 8, DB_SQLTYPE_INTEGER, f.reason);
   DBBind(hStmt, 9, DB_SQLTYPE_INTEGER, f.severity);
   DBBind(hStmt, 10, DB_SQLTYPE_TEXT, DB_CTYPE_UTF8_STRING, f.evidence.c_str(), DB_BIND_STATIC);
   DBBind(hStmt, 11, DB_SQLTYPE_INTEGER, static_cast<uint32_t>(f.firstSeen));
   DBBind(hStmt, 12, DB_SQLTYPE_INTEGER, static_cast<uint32_t>(f.lastChanged));
   DBBind(hStmt, 13, DB_SQLTYPE_INTEGER, static_cast<uint32_t>(f.lastEvaluated));
   wchar_t confidence[2] = { static_cast<wchar_t>(f.confidence + '0'), 0 };
   DBBind(hStmt, 14, DB_SQLTYPE_VARCHAR, confidence, DB_BIND_STATIC);
   DBBind(hStmt, 15, DB_SQLTYPE_INTEGER, f.priority);
   DBBind(hStmt, 16, DB_SQLTYPE_VARCHAR, f.reported ? L"1" : L"0", DB_BIND_STATIC);
   bool success = DBExecute(hStmt);
   DBFreeStatement(hStmt);
   return success;
}

/**
 * Update finding in database
 */
static bool UpdateFinding(DB_HANDLE hdb, const AssessmentFinding& f)
{
   DB_STATEMENT hStmt = DBPrepare(hdb, L"UPDATE assess_findings SET result=?,reason=?,severity=?,evidence=?,last_changed=?,last_evaluated=?,confidence=?,priority=?,reported=? WHERE id=?");
   if (hStmt == nullptr)
      return false;

   wchar_t result[2] = { static_cast<wchar_t>(static_cast<int>(f.result) + '0'), 0 };
   DBBind(hStmt, 1, DB_SQLTYPE_VARCHAR, result, DB_BIND_STATIC);
   DBBind(hStmt, 2, DB_SQLTYPE_INTEGER, f.reason);
   DBBind(hStmt, 3, DB_SQLTYPE_INTEGER, f.severity);
   DBBind(hStmt, 4, DB_SQLTYPE_TEXT, DB_CTYPE_UTF8_STRING, f.evidence.c_str(), DB_BIND_STATIC);
   DBBind(hStmt, 5, DB_SQLTYPE_INTEGER, static_cast<uint32_t>(f.lastChanged));
   DBBind(hStmt, 6, DB_SQLTYPE_INTEGER, static_cast<uint32_t>(f.lastEvaluated));
   wchar_t confidence[2] = { static_cast<wchar_t>(f.confidence + '0'), 0 };
   DBBind(hStmt, 7, DB_SQLTYPE_VARCHAR, confidence, DB_BIND_STATIC);
   DBBind(hStmt, 8, DB_SQLTYPE_INTEGER, f.priority);
   DBBind(hStmt, 9, DB_SQLTYPE_VARCHAR, f.reported ? L"1" : L"0", DB_BIND_STATIC);
   DBBind(hStmt, 10, DB_SQLTYPE_BIGINT, f.id);
   bool success = DBExecute(hStmt);
   DBFreeStatement(hStmt);
   return success;
}

/**
 * Convert condition result to finding result
 */
FindingResult ToFindingResult(ConditionResult result)
{
   switch(result)
   {
      case ConditionResult::MET:
         return FindingResult::PASS;
      case ConditionResult::NOT_MET:
         return FindingResult::FAIL;
      default:
         return FindingResult::UNKNOWN;
   }
}

/**
 * Add other summary to this one
 */
void EvaluationSummary::add(const EvaluationSummary& other)
{
   policies += other.policies;
   compliant += other.compliant;
   violations += other.violations;
   notAssessable += other.notAssessable;
   suppressed += other.suppressed;
   for(int i = 0; i <= POLICY_SEVERITY_CRITICAL; i++)
      violationsBySeverity[i] += other.violationsBySeverity[i];
   exposures += other.exposures;
   for(int i = 0; i <= POLICY_SEVERITY_CRITICAL; i++)
      exposuresBySeverity[i] += other.exposuresBySeverity[i];
   possibleExposures += other.possibleExposures;
   notExposed += other.notExposed;
   suppressedExposures += other.suppressedExposures;
   created += other.created;
   changed += other.changed;
   deleted += other.deleted;
   unreported += other.unreported;
}

/**
 * Event for violation opened or resolved, to be posted when database is updated
 */
struct ViolationEvent
{
   uint32_t code;
   AssessmentFinding finding;

   ViolationEvent(uint32_t _code, const AssessmentFinding& _finding) : finding(_finding)
   {
      code = _code;
   }
};

/**
 * Post event for violation opened or resolved
 */
static void PostViolationEvent(uint32_t code, const AssessmentFinding& finding)
{
   shared_ptr<Policy> policy = FindPolicy(finding.sourceId);
   EventBuilder(code, finding.objectId)
      .param(L"policyId", finding.sourceId)
      .param(L"policyTitle", (policy != nullptr) ? policy->getDefinition().getTitle() : finding.sourceId)
      .param(L"severity", String(PolicySeverityName(finding.severity), "ASCII"))
      .param(L"findingId", finding.id)
      .param(L"componentIndex", finding.componentIndex)
      .post();
}

/**
 * Post summary event. Scope tells what the counts cover: findings of source object ("object"), findings of
 * single policy on all objects ("policy"), or findings of all objects evaluated after change of advisories
 * or advisory rules ("advisories").
 */
void PostSummaryEvent(uint32_t objectId, const wchar_t *scope, const wchar_t *policyId, const EvaluationSummary& summary)
{
   EventBuilder(EVENT_ASSESSMENT_SUMMARY, objectId)
      .param(L"policyId", policyId)
      .param(L"findings", static_cast<int32_t>(summary.policies))
      .param(L"compliant", static_cast<int32_t>(summary.compliant))
      .param(L"violations", static_cast<int32_t>(summary.violations))
      .param(L"notAssessable", static_cast<int32_t>(summary.notAssessable))
      .param(L"suppressed", static_cast<int32_t>(summary.suppressed))
      .param(L"violationsNormal", static_cast<int32_t>(summary.violationsBySeverity[0]))
      .param(L"violationsWarning", static_cast<int32_t>(summary.violationsBySeverity[1]))
      .param(L"violationsMinor", static_cast<int32_t>(summary.violationsBySeverity[2]))
      .param(L"violationsMajor", static_cast<int32_t>(summary.violationsBySeverity[3]))
      .param(L"violationsCritical", static_cast<int32_t>(summary.violationsBySeverity[4]))
      .param(L"exposures", static_cast<int32_t>(summary.exposures))
      .param(L"possibleExposures", static_cast<int32_t>(summary.possibleExposures))
      .param(L"notExposed", static_cast<int32_t>(summary.notExposed))
      .param(L"suppressedExposures", static_cast<int32_t>(summary.suppressedExposures))
      .param(L"exposuresNormal", static_cast<int32_t>(summary.exposuresBySeverity[0]))
      .param(L"exposuresWarning", static_cast<int32_t>(summary.exposuresBySeverity[1]))
      .param(L"exposuresMinor", static_cast<int32_t>(summary.exposuresBySeverity[2]))
      .param(L"exposuresMajor", static_cast<int32_t>(summary.exposuresBySeverity[3]))
      .param(L"exposuresCritical", static_cast<int32_t>(summary.exposuresBySeverity[4]))
      .param(L"scope", scope)
      .post();
}

/**
 * Register change of effective state of a finding: violation that is opened or resolved is reported by individual
 * event if severity is at or above threshold and evaluation mode allows it; any other change is counted as unreported.
 * State is given as -1 when finding does not exist (before creation or after deletion).
 */
static void RegisterStateChange(const AssessmentFinding& finding, int oldState, int newState, EvaluationMode mode, int32_t eventThreshold,
   ObjectArray<ViolationEvent> *events, EvaluationSummary *summary)
{
   if (oldState == newState)
      return;

   int violation = static_cast<int>(FindingState::VIOLATION);
   bool individual = ((oldState == violation) || (newState == violation)) && (finding.severity >= eventThreshold) &&
      (mode != EvaluationMode::FIRST_EVALUATION) && !((mode == EvaluationMode::POLICY_CHANGE) && (oldState == -1));
   if (individual)
      events->add(new ViolationEvent((newState == violation) ? EVENT_POLICY_VIOLATION_OPENED : EVENT_POLICY_VIOLATION_RESOLVED, finding));
   else
      summary->unreported++;
}

/**
 * Exposure of an object to a vulnerability as seen by one evaluation. Exposure is open while the object has
 * at least one finding of the vulnerability record that is in effective state "violation" and qualifies for
 * individual events (IsReportableExposure). Findings that make it open are marked as reported in database,
 * which is how next evaluation knows what was reported before: events do not depend on what the threshold,
 * the enrichment data or the record were at that time.
 */
struct Exposure
{
   wchar_t recordId[MAX_FINDING_SOURCE_ID_LENGTH];
   bool wasOpen;        // Open according to findings as they were stored
   bool open;           // Open according to findings as they are now
   int changes;         // Findings of the record with changed effective state
   int64_t findingId;   // Most urgent finding that makes exposure open; any finding of the record if there is none
   int32_t severity;
   int32_t confidence;
   int32_t priority;
};

/**
 * Get exposure for vulnerability record of given advisory finding, creating it if needed
 */
static Exposure *GetExposure(StringObjectMap<Exposure> *exposures, const AssessmentFinding& finding)
{
   Exposure *e = exposures->get(finding.sourceId);
   if (e == nullptr)
   {
      e = new Exposure();
      wcslcpy(e->recordId, finding.sourceId, MAX_FINDING_SOURCE_ID_LENGTH);
      e->wasOpen = false;
      e->open = false;
      e->changes = 0;
      e->findingId = finding.id;
      e->severity = finding.severity;
      e->confidence = finding.confidence;
      e->priority = finding.priority;
      exposures->set(finding.sourceId, e);
   }
   return e;
}

/**
 * Post event for exposure opened or resolved. Vulnerability record can be missing from the dataset when
 * exposure is resolved because the record was removed.
 */
static void PostExposureEvent(uint32_t objectId, const Exposure& exposure, const AdvisoryData& advisoryData)
{
   const VulnRecord *record = advisoryData.dataset->findRecord(exposure.recordId);
   wchar_t cvssScore[16] = L"";
   if ((record != nullptr) && (record->getCvssScore() >= 0))
      nx_swprintf(cvssScore, 16, L"%d.%d", record->getCvssScore() / 10, record->getCvssScore() % 10);
   const VulnEnrichment *enrichment = advisoryData.enrichment->find(exposure.recordId);

   EventBuilder builder(exposure.open ? EVENT_VULN_EXPOSURE_OPENED : EVENT_VULN_EXPOSURE_RESOLVED, objectId);
   builder
      .param(L"vulnId", exposure.recordId)
      .param(L"vulnTitle", (record != nullptr) ? record->getTitle() : L"")
      .param(L"severity", String(PolicySeverityName(exposure.severity), "ASCII"))
      .param(L"cvssScore", cvssScore)
      .param(L"knownExploited", ((enrichment != nullptr) && enrichment->kev) ? L"true" : L"false");
   if (exposure.open)
   {
      builder
         .param(L"confidence", String(AdvisoryConfidenceName(static_cast<AdvisoryConfidence>(exposure.confidence)), "ASCII"))
         .param(L"priority", exposure.priority)
         .param(L"findingId", exposure.findingId);
   }
   builder.post();
}

/**
 * Finding that should exist for an object according to its source
 */
struct ExpectedFinding
{
   FindingSourceType sourceType;
   wchar_t sourceId[MAX_FINDING_SOURCE_ID_LENGTH];
   wchar_t sourceSubId[MAX_FINDING_SOURCE_ID_LENGTH];
   FindingResult result;
   int32_t reason;
   int32_t severity;
   int32_t confidence;
   int32_t priority;
   std::string evidence;
};

/**
 * Priority of policy finding: violation is ranked by severity of the policy on the scale from 0 to 500,
 * result that cannot be assessed has half of that, compliant result has none
 */
static inline int32_t GetPolicyFindingPriority(FindingResult result, int32_t severity)
{
   return (result == FindingResult::FAIL) ? severity * 125 : ((result == FindingResult::UNKNOWN) ? severity * 62 : 0);
}

/**
 * Evaluate given policies for an object: one finding for every policy the object is in scope of
 */
static void EvaluatePolicies(const AssessmentSubject& subject, const SharedObjectArray<Policy>& policies, ObjectArray<ExpectedFinding> *expected)
{
   for(int i = 0; i < policies.size(); i++)
   {
      const Policy *policy = policies.get(i);
      int severity;
      if (!policy->isInScope(subject, &severity))
         continue;

      json_t *evidenceJson = json_array();
      ConditionOutcome outcome = policy->getDefinition().check(subject, evidenceJson);
      char *evidence = json_dumps(evidenceJson, JSON_COMPACT);
      json_decref(evidenceJson);

      auto f = new ExpectedFinding();
      f->sourceType = FindingSourceType::POLICY;
      wcslcpy(f->sourceId, policy->getId(), MAX_FINDING_SOURCE_ID_LENGTH);
      f->sourceSubId[0] = 0;
      f->result = ToFindingResult(outcome.result);
      f->reason = static_cast<int32_t>(outcome.reason);
      f->severity = severity;
      f->confidence = static_cast<int32_t>(AdvisoryConfidence::EXACT);
      f->priority = GetPolicyFindingPriority(f->result, severity);
      f->evidence = evidence;
      MemFree(evidence);
      expected->add(f);
   }
}

/**
 * Evaluate vulnerability advisories for an object: one finding for every affects entry that applies to it.
 * Result comes from rules of the entry: failure if the object is exposed, pass if it runs affected firmware
 * but a rule tells that vulnerability does not apply, unknown if that cannot be told. Priority comes from
 * severity of the vulnerability, its enrichment and confidence; finding with result "pass" has no priority.
 */
static void EvaluateAdvisories(const AssessmentSubject& subject, const AdvisoryData& advisoryData, ObjectArray<ExpectedFinding> *expected)
{
   static const char *modelMatchNames[] = { "none", "strong", "weak" };

   StructArray<AdvisoryMatch> matches(0, 64);
   MatchAdvisories(*advisoryData.dataset, subject, &matches);
   for(int i = 0; i < matches.size(); i++)
   {
      const AdvisoryMatch *match = matches.get(i);

      // Same form as evidence of firmware condition, so that it is presented the same way
      json_t *item = json_object();
      json_object_set_new(item, "type", json_string("firmware"));
      json_object_set_new(item, "platform", json_string_w(match->entry->platform));
      json_object_set_new(item, "componentIndex", json_integer(-1));
      json_object_set_new(item, "version", json_string_w(match->version));
      json_object_set_new(item, "modelMatch", json_string(modelMatchNames[static_cast<int>(match->modelMatch)]));
      json_object_set_new(item, "result", json_string("true"));
      json_t *evidenceJson = json_array();
      json_array_append_new(evidenceJson, item);

      AdvisoryConfidence confidence;
      ConditionOutcome outcome = EvaluateExposure(*match, *advisoryData.rules, subject, evidenceJson, &confidence);

      auto f = new ExpectedFinding();
      f->sourceType = FindingSourceType::ADVISORY;
      wcslcpy(f->sourceId, match->record->getId(), MAX_FINDING_SOURCE_ID_LENGTH);
      wcslcpy(f->sourceSubId, match->entry->aid, MAX_FINDING_SOURCE_ID_LENGTH);
      f->result = (outcome.result == ConditionResult::MET) ? FindingResult::FAIL : ((outcome.result == ConditionResult::NOT_MET) ? FindingResult::PASS : FindingResult::UNKNOWN);
      f->reason = static_cast<int32_t>(outcome.reason);
      f->severity = GetAdvisorySeverity(match->record->getCvssScore());
      f->confidence = static_cast<int32_t>(confidence);
      f->priority = (f->result != FindingResult::PASS) ?
         GetAdvisoryPriority(match->record->getCvssScore(), confidence, advisoryData.enrichment->find(match->record->getId())) : 0;

      char *evidence = json_dumps(evidenceJson, JSON_COMPACT);
      json_decref(evidenceJson);
      f->evidence = evidence;
      MemFree(evidence);
      expected->add(f);
   }
}

/**
 * Build key of finding within an object
 */
static inline void GetFindingKey(FindingSourceType sourceType, const wchar_t *sourceId, const wchar_t *sourceSubId, StringBuffer *key)
{
   key->append(static_cast<int32_t>(sourceType));
   key->append(L'\x1F');
   key->append(sourceId);
   key->append(L'\x1F');
   key->append(sourceSubId);
}

/**
 * Bring findings of an object in line with what its sources expect: finding is created for every expected
 * finding that does not exist, updated if it differs, and deleted if it exists and is not expected anymore.
 * If single policy ID is given, expected findings are those of that policy and only findings of that policy
 * are touched; otherwise all findings of the object are. Violations and exposures that are opened or resolved
 * are reported by individual events after database is updated; other changes of effective state are counted
 * as unreported, and summary event for them is left to the caller. Advisory data is the one advisory findings
 * were evaluated against.
 */
static bool ReconcileFindings(const shared_ptr<NetObj>& object, const ObjectArray<ExpectedFinding>& expected, const wchar_t *singlePolicyId,
   const AdvisoryData& advisoryData, EvaluationMode mode, EvaluationSummary *summary)
{
   int32_t eventThreshold = ConfigReadInt(L"Assessment.Events.SeverityThreshold", 3);
   int32_t exposureThreshold = ConfigReadInt(L"Assessment.Events.ExposureSeverityThreshold", 3);
   ObjectArray<ViolationEvent> events(0, 8, Ownership::True);
   StringObjectMap<Exposure> exposures(Ownership::True);
   exposures.setIgnoreCase(false);

   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();

   ObjectArray<AssessmentFinding> existing(0, 64, Ownership::True);
   ObjectArray<FindingSuppression> suppressions(0, 8, Ownership::True);
   if (!LoadObjectFindings(hdb, object->getId(), &existing) || !LoadObjectSuppressions(hdb, object->getId(), &suppressions))
   {
      DBConnectionPoolReleaseConnection(hdb);
      return false;
   }

   StringObjectMap<AssessmentFinding> existingByKey(Ownership::False);
   existingByKey.setIgnoreCase(false);
   for(int i = 0; i < existing.size(); i++)
   {
      AssessmentFinding *f = existing.get(i);
      if (f->componentIndex != -1)
         continue;
      StringBuffer key;
      GetFindingKey(f->sourceType, f->sourceId, f->sourceSubId, &key);
      existingByKey.set(key, f);

      // Exposures that were open before this evaluation, including those of findings that will be deleted
      if ((f->sourceType == FindingSourceType::ADVISORY) && (singlePolicyId == nullptr))
      {
         Exposure *e = GetExposure(&exposures, *f);
         if (f->reported)
            e->wasOpen = true;
      }
   }

   time_t now = time(nullptr);
   ObjectArray<AssessmentFinding> inserts(0, 64, Ownership::True);
   ObjectArray<AssessmentFinding> updates(0, 64, Ownership::False);
   HashSet<int64_t> retained;   // IDs of existing findings that stay
   for(int i = 0; i < expected.size(); i++)
   {
      const ExpectedFinding *e = expected.get(i);
      StringBuffer key;
      GetFindingKey(e->sourceType, e->sourceId, e->sourceSubId, &key);
      AssessmentFinding *finding = existingByKey.get(key);

      int oldState = (finding != nullptr) ? static_cast<int>(GetEffectiveFindingState(*finding, suppressions)) : -1;
      bool update = false;   // Existing finding has to be updated in database
      if (finding == nullptr)
      {
         finding = new AssessmentFinding();
         finding->id = ++s_lastFindingId;
         finding->objectId = object->getId();
         finding->componentIndex = -1;
         finding->sourceType = e->sourceType;
         wcslcpy(finding->sourceId, e->sourceId, MAX_FINDING_SOURCE_ID_LENGTH);
         wcslcpy(finding->sourceSubId, e->sourceSubId, MAX_FINDING_SOURCE_ID_LENGTH);
         finding->result = e->result;
         finding->reason = e->reason;
         finding->severity = e->severity;
         finding->confidence = e->confidence;
         finding->priority = e->priority;
         finding->reported = false;
         finding->evidence = e->evidence;
         finding->firstSeen = finding->lastChanged = now;
         inserts.add(finding);
         summary->created++;
      }
      else
      {
         bool resultChanged = (finding->result != e->result) || (finding->reason != e->reason);
         if (resultChanged || (finding->severity != e->severity) || (finding->confidence != e->confidence) ||
             (finding->priority != e->priority) || (finding->evidence != e->evidence))
         {
            finding->result = e->result;
            finding->reason = e->reason;
            finding->severity = e->severity;
            finding->confidence = e->confidence;
            finding->priority = e->priority;
            finding->evidence = e->evidence;
            if (resultChanged)
            {
               finding->lastChanged = now;
               summary->changed++;
            }
            update = true;
         }
         retained.put(finding->id);
      }
      finding->lastEvaluated = now;

      FindingState newState = GetEffectiveFindingState(*finding, suppressions);
      if (finding->sourceType == FindingSourceType::POLICY)
      {
         summary->policies++;
         RegisterStateChange(*finding, oldState, static_cast<int>(newState), mode, eventThreshold, &events, summary);
         switch(newState)
         {
            case FindingState::COMPLIANT:
               summary->compliant++;
               break;
            case FindingState::VIOLATION:
               summary->violations++;
               summary->violationsBySeverity[std::min(std::max(finding->severity, POLICY_SEVERITY_NORMAL), POLICY_SEVERITY_CRITICAL)]++;
               break;
            case FindingState::NOT_ASSESSABLE:
               summary->notAssessable++;
               break;
            case FindingState::SUPPRESSED:
               summary->suppressed++;
               break;
         }
      }
      else
      {
         Exposure *exposure = GetExposure(&exposures, *finding);
         if (oldState != static_cast<int>(newState))
            exposure->changes++;
         bool reportable = (newState == FindingState::VIOLATION) &&
            IsReportableExposure(finding->severity, static_cast<AdvisoryConfidence>(finding->confidence), advisoryData.enrichment->find(finding->sourceId), exposureThreshold);
         if (reportable && (!exposure->open || (finding->priority > exposure->priority)))
         {
            exposure->open = true;
            exposure->findingId = finding->id;
            exposure->severity = finding->severity;
            exposure->confidence = finding->confidence;
            exposure->priority = finding->priority;
         }
         if (finding->reported != reportable)
         {
            finding->reported = reportable;
            update = true;
         }

         switch(newState)
         {
            case FindingState::COMPLIANT:
               summary->notExposed++;
               break;
            case FindingState::VIOLATION:
               summary->exposures++;
               summary->exposuresBySeverity[std::min(std::max(finding->severity, POLICY_SEVERITY_NORMAL), POLICY_SEVERITY_CRITICAL)]++;
               break;
            case FindingState::NOT_ASSESSABLE:
               summary->possibleExposures++;
               break;
            case FindingState::SUPPRESSED:
               summary->suppressedExposures++;
               break;
         }
      }

      // New finding is in the list of inserts already
      if (update && (oldState != -1))
         updates.add(finding);
   }

   bool modified = !inserts.isEmpty() || !updates.isEmpty();
   bool success = DBBegin(hdb);
   if (success)
   {
      for(int i = 0; (i < inserts.size()) && success; i++)
         success = InsertFinding(hdb, *inserts.get(i));
      for(int i = 0; (i < updates.size()) && success; i++)
         success = UpdateFinding(hdb, *updates.get(i));
      for(int i = 0; (i < existing.size()) && success; i++)
      {
         const AssessmentFinding *f = existing.get(i);
         if (retained.contains(f->id) || (f->componentIndex != -1))
            continue;
         if ((singlePolicyId != nullptr) && ((f->sourceType != FindingSourceType::POLICY) || wcscmp(f->sourceId, singlePolicyId)))
            continue;

         success = ExecuteQueryOnObject(hdb, static_cast<uint64_t>(f->id), L"DELETE FROM assess_findings WHERE id=?");
         summary->deleted++;
         modified = true;
         if (f->sourceType == FindingSourceType::POLICY)
            RegisterStateChange(*f, static_cast<int>(GetEffectiveFindingState(*f, suppressions)), -1, mode, eventThreshold, &events, summary);
         else
            GetExposure(&exposures, *f)->changes++;
      }

      // Time of evaluation is set for all findings that were evaluated with one statement
      if (success && (retained.size() > 0))
      {
         DB_STATEMENT hStmt = DBPrepare(hdb, (singlePolicyId != nullptr) ?
            L"UPDATE assess_findings SET last_evaluated=? WHERE object_id=? AND source_type='0' AND source_id=?" :
            L"UPDATE assess_findings SET last_evaluated=? WHERE object_id=?");
         success = (hStmt != nullptr);
         if (success)
         {
            DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, static_cast<uint32_t>(now));
            DBBind(hStmt, 2, DB_SQLTYPE_INTEGER, object->getId());
            if (singlePolicyId != nullptr)
               DBBind(hStmt, 3, DB_SQLTYPE_VARCHAR, singlePolicyId, DB_BIND_STATIC);
            success = DBExecute(hStmt);
            DBFreeStatement(hStmt);
         }
      }

      if (success)
         success = DBCommit(hdb);
      else
         DBRollback(hdb);
   }
   DBConnectionPoolReleaseConnection(hdb);

   if (success)
   {
      for(int i = 0; i < events.size(); i++)
         PostViolationEvent(events.get(i)->code, events.get(i)->finding);

      // Exposure that is opened or resolved is reported by individual event, unless findings are recorded as a baseline;
      // changes of findings that do not open or resolve the exposure are left to summary event
      exposures.forEach(
         [object, &advisoryData, mode, summary] (const wchar_t *recordId, Exposure *exposure) -> EnumerationCallbackResult
         {
            if (exposure->wasOpen == exposure->open)
               summary->unreported += exposure->changes;
            else if (mode == EvaluationMode::NORMAL)
               PostExposureEvent(object->getId(), *exposure, advisoryData);
            else
               summary->unreported += std::max(exposure->changes, 1);
            return _CONTINUE;
         });

      if (modified)
         NotifyOnFindingsChange(object);
   }

   nxlog_debug_tag(DEBUG_TAG_ASSESS, 5, L"Evaluation of object %s [%u] %s (%d policies: %d compliant, %d violations, %d not assessable, %d suppressed; "
      L"%d exposures, %d possible exposures, %d not exposed, %d suppressed exposures; %d findings created, %d changed, %d deleted)",
      object->getName(), object->getId(), success ? L"completed" : L"failed", summary->policies, summary->compliant, summary->violations,
      summary->notAssessable, summary->suppressed, summary->exposures, summary->possibleExposures, summary->notExposed, summary->suppressedExposures,
      summary->created, summary->changed, summary->deleted);
   return success;
}

/**
 * Update priority of existing advisory findings after change of enrichment data, without evaluating anything:
 * findings of vulnerabilities whose enrichment gives another priority than before get priority calculated
 * from the new enrichment. Finding with result "pass" keeps having no priority. The exception is vulnerability
 * that became or ceased to be known exploited, when that decides if exposure to it is reported by individual
 * events: objects with findings of such vulnerability are evaluated, so that exposures are opened or resolved.
 */
void UpdateAdvisoryPriorities(const AdvisoryDataset& dataset, const EnrichmentData& previous, const EnrichmentData& current)
{
   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();

   // Only vulnerabilities that have findings are of interest; enrichment data covers many more
   StringList recordIds;
   DB_RESULT hResult = DBSelect(hdb, L"SELECT DISTINCT source_id FROM assess_findings WHERE source_type='1'");
   if (hResult != nullptr)
   {
      int count = DBGetNumRows(hResult);
      for(int i = 0; i < count; i++)
      {
         wchar_t id[MAX_FINDING_SOURCE_ID_LENGTH];
         DBGetField(hResult, i, 0, id, MAX_FINDING_SOURCE_ID_LENGTH);
         if (GetEnrichmentPriority(previous.find(id)) != GetEnrichmentPriority(current.find(id)))
            recordIds.add(id);
      }
      DBFreeResult(hResult);
   }

   int32_t exposureThreshold = ConfigReadInt(L"Assessment.Events.ExposureSeverityThreshold", 3);
   IntegerArray<uint32_t> objects(0, 64);
   IntegerArray<uint32_t> objectsToEvaluate(0, 64);
   int updated = 0;
   bool success = !recordIds.isEmpty() && DBBegin(hdb);
   if (success)
   {
      DB_STATEMENT hStmtUpdate = DBPrepare(hdb, L"UPDATE assess_findings SET priority=? WHERE source_type='1' AND source_id=? AND confidence=? AND result<>'0'", true);
      DB_STATEMENT hStmtObjects = DBPrepare(hdb, L"SELECT DISTINCT object_id FROM assess_findings WHERE source_type='1' AND source_id=? AND result<>'0'", true);
      success = (hStmtUpdate != nullptr) && (hStmtObjects != nullptr);
      for(int i = 0; success && (i < recordIds.size()); i++)
      {
         // Findings of a record that is not in the dataset anymore are deleted by evaluation of their objects
         const VulnRecord *record = dataset.findRecord(recordIds.get(i));
         if (record == nullptr)
            continue;

         for(int confidence = static_cast<int>(AdvisoryConfidence::EXACT); success && (confidence <= static_cast<int>(AdvisoryConfidence::POSSIBLE)); confidence++)
         {
            wchar_t confidenceText[2] = { static_cast<wchar_t>(L'0' + confidence), 0 };
            DBBind(hStmtUpdate, 1, DB_SQLTYPE_INTEGER, GetAdvisoryPriority(record->getCvssScore(), static_cast<AdvisoryConfidence>(confidence), current.find(record->getId())));
            DBBind(hStmtUpdate, 2, DB_SQLTYPE_VARCHAR, record->getId(), DB_BIND_STATIC);
            DBBind(hStmtUpdate, 3, DB_SQLTYPE_VARCHAR, confidenceText, DB_BIND_STATIC);
            success = DBExecute(hStmtUpdate);
         }
         if (!success)
            break;

         int severity = GetAdvisorySeverity(record->getCvssScore());
         bool evaluate = IsReportableExposure(severity, AdvisoryConfidence::EXACT, previous.find(record->getId()), exposureThreshold) !=
            IsReportableExposure(severity, AdvisoryConfidence::EXACT, current.find(record->getId()), exposureThreshold);

         DBBind(hStmtObjects, 1, DB_SQLTYPE_VARCHAR, record->getId(), DB_BIND_STATIC);
         hResult = DBSelectPrepared(hStmtObjects);
         if (hResult != nullptr)
         {
            int count = DBGetNumRows(hResult);
            for(int j = 0; j < count; j++)
            {
               uint32_t objectId = DBGetFieldUInt32(hResult, j, 0);
               if (!objects.contains(objectId))
                  objects.add(objectId);
               if (evaluate && !objectsToEvaluate.contains(objectId))
                  objectsToEvaluate.add(objectId);
            }
            DBFreeResult(hResult);
            updated++;
         }
         else
         {
            success = false;
         }
      }
      if (hStmtUpdate != nullptr)
         DBFreeStatement(hStmtUpdate);
      if (hStmtObjects != nullptr)
         DBFreeStatement(hStmtObjects);

      if (success)
         success = DBCommit(hdb);
      else
         DBRollback(hdb);
   }
   DBConnectionPoolReleaseConnection(hdb);

   if (recordIds.isEmpty())
   {
      nxlog_debug_tag(DEBUG_TAG_ASSESS, 4, L"Change of enrichment data does not change priority of any finding");
      return;
   }
   if (!success)
   {
      // Priority is corrected by next evaluation of each object
      nxlog_write_tag(NXLOG_WARNING, DEBUG_TAG_ASSESS, L"Cannot update priority of findings after change of enrichment data (database failure)");
      return;
   }

   for(int i = 0; i < objects.size(); i++)
   {
      shared_ptr<NetObj> object = FindObjectById(objects.get(i));
      if (object != nullptr)
         NotifyOnFindingsChange(object);
   }
   for(int i = 0; i < objectsToEvaluate.size(); i++)
      RequestEvaluation(objectsToEvaluate.get(i), true);
   nxlog_debug_tag(DEBUG_TAG_ASSESS, 4, L"Priority of findings of %d vulnerabilities on %d objects updated after change of enrichment data (evaluation requested for %d objects)",
      updated, objects.size(), objectsToEvaluate.size());
}

/**
 * Evaluate all policies and given advisory data for an object and update its findings
 */
bool EvaluateObject(const shared_ptr<NetObj>& object, const AdvisoryData& advisoryData, EvaluationMode mode, EvaluationSummary *summary)
{
   // Evaluation can run scripts and read stored configuration, so it is done before database is touched
   ObjectSubject subject(object);
   ObjectArray<ExpectedFinding> expected(0, 64, Ownership::True);
   unique_ptr<SharedObjectArray<Policy>> policies = GetPolicies();
   EvaluatePolicies(subject, *policies, &expected);
   EvaluateAdvisories(subject, advisoryData, &expected);
   return ReconcileFindings(object, expected, nullptr, advisoryData, mode, summary);
}

/**
 * Evaluate single policy for an object after change of that policy and update finding of that policy. Policy
 * that does not exist anymore has no objects in scope. Summary event is left to the caller, which evaluates
 * the policy for all objects.
 */
bool EvaluateObjectForPolicy(const shared_ptr<NetObj>& object, const wchar_t *policyId, EvaluationSummary *summary)
{
   SharedObjectArray<Policy> policies(1, 1);
   shared_ptr<Policy> policy = FindPolicy(policyId);
   if (policy != nullptr)
      policies.add(policy);

   ObjectArray<ExpectedFinding> expected(0, 1, Ownership::True);
   EvaluatePolicies(ObjectSubject(object), policies, &expected);
   return ReconcileFindings(object, expected, policyId, GetAdvisoryData(), EvaluationMode::POLICY_CHANGE, summary);
}

/**
 * Delete all suppressions of given source (within transaction started by caller)
 */
bool DeleteSuppressionsBySource(DB_HANDLE hdb, FindingSourceType sourceType, const wchar_t *sourceId)
{
   wchar_t query[256];
   nx_swprintf(query, 256, L"DELETE FROM assess_suppressions WHERE source_type='%d' AND source_id=?", static_cast<int>(sourceType));
   return ExecuteQueryOnObject(hdb, sourceId, query);
}

/**
 * Bind key of suppression (object and finding source) starting from given position. Type buffer has to stay valid
 * until statement execution.
 */
static void BindSuppressionKey(DB_STATEMENT hStmt, int pos, uint32_t objectId, int32_t componentIndex, wchar_t *typeBuffer, FindingSourceType sourceType, const wchar_t *sourceId)
{
   typeBuffer[0] = static_cast<wchar_t>(static_cast<int>(sourceType) + '0');
   typeBuffer[1] = 0;
   DBBind(hStmt, pos, DB_SQLTYPE_INTEGER, objectId);
   DBBind(hStmt, pos + 1, DB_SQLTYPE_INTEGER, componentIndex);
   DBBind(hStmt, pos + 2, DB_SQLTYPE_VARCHAR, typeBuffer, DB_BIND_STATIC);
   DBBind(hStmt, pos + 3, DB_SQLTYPE_VARCHAR, sourceId, DB_BIND_STATIC);
}

/**
 * Delete suppression records for given object and finding source: with sub-ID, record for that sub-ID;
 * without sub-ID, all records of the source (record without sub-ID covers all sub-IDs of the source).
 */
static bool DeleteSuppression(DB_HANDLE hdb, uint32_t objectId, int32_t componentIndex, FindingSourceType sourceType, const wchar_t *sourceId, const wchar_t *sourceSubId)
{
   // Empty sub-ID is stored as NULL by some databases, so it cannot be compared with bound value
   StringBuffer query(L"DELETE FROM assess_suppressions WHERE object_id=? AND component_index=? AND source_type=? AND source_id=?");
   if (*sourceSubId != 0)
      query.append(L" AND source_sub_id=?");
   DB_STATEMENT hStmt = DBPrepare(hdb, query);
   if (hStmt == nullptr)
      return false;

   wchar_t typeBuffer[2];
   BindSuppressionKey(hStmt, 1, objectId, componentIndex, typeBuffer, sourceType, sourceId);
   if (*sourceSubId != 0)
      DBBind(hStmt, 5, DB_SQLTYPE_VARCHAR, sourceSubId, DB_BIND_STATIC);
   bool success = DBExecute(hStmt);
   DBFreeStatement(hStmt);
   return success;
}

/**
 * Get finding of given source for an object together with its effective state. Returns false if there is no such finding.
 */
static bool GetFindingWithState(DB_HANDLE hdb, uint32_t objectId, int32_t componentIndex, FindingSourceType sourceType, const wchar_t *sourceId,
   const wchar_t *sourceSubId, AssessmentFinding *finding, FindingState *state)
{
   ObjectArray<AssessmentFinding> findings(0, 32, Ownership::True);
   ObjectArray<FindingSuppression> suppressions(0, 8, Ownership::True);
   if (!LoadObjectFindings(hdb, objectId, &findings) || !LoadObjectSuppressions(hdb, objectId, &suppressions))
      return false;
   for(int i = 0; i < findings.size(); i++)
   {
      const AssessmentFinding *f = findings.get(i);
      if ((f->componentIndex == componentIndex) && (f->sourceType == sourceType) && !wcscmp(f->sourceId, sourceId) && !wcscmp(f->sourceSubId, sourceSubId))
      {
         *finding = *f;
         *state = GetEffectiveFindingState(*f, suppressions);
         return true;
      }
   }
   return false;
}

/**
 * Report change of effective state of policy finding caused by change of suppression: suppressed violation is
 * resolved, violation that is no longer suppressed is opened. Computed result of the finding is not changed.
 */
static void ReportSuppressionChange(DB_HANDLE hdb, const AssessmentFinding& before, FindingState stateBefore)
{
   // Exposures are reported by evaluation of the object
   if (before.sourceType != FindingSourceType::POLICY)
      return;

   AssessmentFinding after;
   FindingState stateAfter;
   if (!GetFindingWithState(hdb, before.objectId, before.componentIndex, before.sourceType, before.sourceId, before.sourceSubId, &after, &stateAfter) ||
       (stateAfter == stateBefore) || (after.severity < ConfigReadInt(L"Assessment.Events.SeverityThreshold", 3)))
      return;

   if (stateAfter == FindingState::VIOLATION)
      PostViolationEvent(EVENT_POLICY_VIOLATION_OPENED, after);
   else if (stateBefore == FindingState::VIOLATION)
      PostViolationEvent(EVENT_POLICY_VIOLATION_RESOLVED, after);
}

/**
 * Actions common to all changes of suppressions of an object: clients are notified, and for advisory findings
 * evaluation of the object is requested. Exposure to a vulnerability depends on all findings of its record,
 * and it is evaluation that tells if it was opened or resolved by the change.
 */
static void OnSuppressionChange(uint32_t objectId, FindingSourceType sourceType)
{
   shared_ptr<NetObj> object = FindObjectById(objectId);
   if (object != nullptr)
      NotifyOnFindingsChange(object);
   if (sourceType == FindingSourceType::ADVISORY)
      RequestEvaluation(objectId, true);
}

/**
 * Mark finding source as false positive for an object. Existing suppression for the same source is replaced.
 */
bool SuppressFinding(uint32_t objectId, int32_t componentIndex, FindingSourceType sourceType, const wchar_t *sourceId, const wchar_t *sourceSubId, uint32_t userId, const wchar_t *comments)
{
   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
   AssessmentFinding before;
   FindingState stateBefore;
   bool findingExists = GetFindingWithState(hdb, objectId, componentIndex, sourceType, sourceId, sourceSubId, &before, &stateBefore);
   bool success = DBBegin(hdb);
   if (success)
   {
      success = DeleteSuppression(hdb, objectId, componentIndex, sourceType, sourceId, sourceSubId);
      if (success)
      {
         DB_STATEMENT hStmt = DBPrepare(hdb,
            L"INSERT INTO assess_suppressions (object_id,component_index,source_type,source_id,source_sub_id,user_id,suppression_time,comments,id) VALUES (?,?,?,?,?,?,?,?,?)");
         if (hStmt != nullptr)
         {
            wchar_t typeBuffer[2];
            BindSuppressionKey(hStmt, 1, objectId, componentIndex, typeBuffer, sourceType, sourceId);
            DBBind(hStmt, 5, DB_SQLTYPE_VARCHAR, sourceSubId, DB_BIND_STATIC);
            DBBind(hStmt, 6, DB_SQLTYPE_INTEGER, userId);
            DBBind(hStmt, 7, DB_SQLTYPE_INTEGER, static_cast<uint32_t>(time(nullptr)));
            DBBind(hStmt, 8, DB_SQLTYPE_TEXT, comments, DB_BIND_STATIC);
            DBBind(hStmt, 9, DB_SQLTYPE_INTEGER, static_cast<uint32_t>(InterlockedIncrement(&s_lastSuppressionId)));
            success = DBExecute(hStmt);
            DBFreeStatement(hStmt);
         }
         else
         {
            success = false;
         }
      }
      if (success)
         success = DBCommit(hdb);
      else
         DBRollback(hdb);
   }
   if (success && findingExists)
      ReportSuppressionChange(hdb, before, stateBefore);
   DBConnectionPoolReleaseConnection(hdb);
   if (success)
      OnSuppressionChange(objectId, sourceType);
   return success;
}

/**
 * Remove suppression of finding source for an object. With sub-ID, suppression of that sub-ID and suppression
 * of all sub-IDs of the source are removed (the latter is what keeps the finding suppressed if it was set for
 * the source as a whole); without sub-ID, all suppressions of the source. Returns NOT_FOUND if there is
 * nothing to remove.
 */
PolicyOperationResult UnsuppressFinding(uint32_t objectId, int32_t componentIndex, FindingSourceType sourceType, const wchar_t *sourceId, const wchar_t *sourceSubId)
{
   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
   ObjectArray<FindingSuppression> suppressions(0, 8, Ownership::True);
   if (!LoadObjectSuppressions(hdb, objectId, &suppressions))
   {
      DBConnectionPoolReleaseConnection(hdb);
      return PolicyOperationResult::DB_FAILURE;
   }

   IntegerArray<uint32_t> ids;
   for(int i = 0; i < suppressions.size(); i++)
   {
      const FindingSuppression *s = suppressions.get(i);
      if ((s->componentIndex == componentIndex) && (s->sourceType == sourceType) && !wcscmp(s->sourceId, sourceId) &&
          ((*sourceSubId == 0) || (s->sourceSubId[0] == 0) || !wcscmp(s->sourceSubId, sourceSubId)))
         ids.add(s->id);
   }
   if (ids.isEmpty())
   {
      DBConnectionPoolReleaseConnection(hdb);
      return PolicyOperationResult::NOT_FOUND;
   }

   AssessmentFinding before;
   FindingState stateBefore;
   bool findingExists = GetFindingWithState(hdb, objectId, componentIndex, sourceType, sourceId, sourceSubId, &before, &stateBefore);
   bool success = DBBegin(hdb);
   if (success)
   {
      for(int i = 0; success && (i < ids.size()); i++)
         success = ExecuteQueryOnObject(hdb, ids.get(i), L"DELETE FROM assess_suppressions WHERE id=?");
      if (success)
         success = DBCommit(hdb);
      else
         DBRollback(hdb);
   }
   if (success && findingExists)
      ReportSuppressionChange(hdb, before, stateBefore);
   DBConnectionPoolReleaseConnection(hdb);
   if (success)
      OnSuppressionChange(objectId, sourceType);
   return success ? PolicyOperationResult::SUCCESS : PolicyOperationResult::DB_FAILURE;
}
