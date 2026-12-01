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
 * Load findings of an object
 */
bool LoadObjectFindings(DB_HANDLE hdb, uint32_t objectId, ObjectArray<AssessmentFinding> *findings)
{
   DB_STATEMENT hStmt = DBPrepare(hdb,
      L"SELECT id,component_index,source_type,source_id,source_sub_id,result,reason,severity,evidence,first_seen,last_changed,last_evaluated"
      L" FROM assess_findings WHERE object_id=?");
   if (hStmt == nullptr)
      return false;

   DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, objectId);
   DB_RESULT hResult = DBSelectPrepared(hStmt);
   if (hResult != nullptr)
   {
      int count = DBGetNumRows(hResult);
      for(int i = 0; i < count; i++)
      {
         auto f = new AssessmentFinding();
         f->id = DBGetFieldInt64(hResult, i, 0);
         f->objectId = objectId;
         f->componentIndex = DBGetFieldLong(hResult, i, 1);
         f->sourceType = static_cast<FindingSourceType>(DBGetFieldLong(hResult, i, 2));
         DBGetField(hResult, i, 3, f->sourceId, MAX_FINDING_SOURCE_ID_LENGTH);
         DBGetField(hResult, i, 4, f->sourceSubId, MAX_FINDING_SOURCE_ID_LENGTH);
         f->result = static_cast<FindingResult>(DBGetFieldLong(hResult, i, 5));
         f->reason = DBGetFieldLong(hResult, i, 6);
         f->severity = DBGetFieldLong(hResult, i, 7);
         char *evidence = DBGetFieldUTF8(hResult, i, 8, nullptr, 0);
         if (evidence != nullptr)
         {
            f->evidence = evidence;
            MemFree(evidence);
         }
         f->firstSeen = static_cast<time_t>(DBGetFieldInt64(hResult, i, 9));
         f->lastChanged = static_cast<time_t>(DBGetFieldInt64(hResult, i, 10));
         f->lastEvaluated = static_cast<time_t>(DBGetFieldInt64(hResult, i, 11));
         findings->add(f);
      }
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
   DB_STATEMENT hStmt = DBPrepare(hdb,
      L"SELECT id,component_index,source_type,source_id,source_sub_id,user_id,suppression_time,comments FROM assess_suppressions WHERE object_id=?");
   if (hStmt == nullptr)
      return false;

   DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, objectId);
   DB_RESULT hResult = DBSelectPrepared(hStmt);
   if (hResult != nullptr)
   {
      int count = DBGetNumRows(hResult);
      for(int i = 0; i < count; i++)
      {
         auto s = new FindingSuppression();
         s->id = DBGetFieldUInt32(hResult, i, 0);
         s->objectId = objectId;
         s->componentIndex = DBGetFieldLong(hResult, i, 1);
         s->sourceType = static_cast<FindingSourceType>(DBGetFieldLong(hResult, i, 2));
         DBGetField(hResult, i, 3, s->sourceId, MAX_FINDING_SOURCE_ID_LENGTH);
         DBGetField(hResult, i, 4, s->sourceSubId, MAX_FINDING_SOURCE_ID_LENGTH);
         s->userId = DBGetFieldUInt32(hResult, i, 5);
         s->timestamp = static_cast<time_t>(DBGetFieldInt64(hResult, i, 6));
         s->comments = DBGetFieldAsString(hResult, i, 7);
         suppressions->add(s);
      }
      DBFreeResult(hResult);
   }
   DBFreeStatement(hStmt);
   return hResult != nullptr;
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
      L"INSERT INTO assess_findings (id,object_id,component_index,source_type,source_id,source_sub_id,result,reason,severity,evidence,first_seen,last_changed,last_evaluated)"
      L" VALUES (?,?,?,?,?,?,?,?,?,?,?,?,?)");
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
   bool success = DBExecute(hStmt);
   DBFreeStatement(hStmt);
   return success;
}

/**
 * Update finding in database
 */
static bool UpdateFinding(DB_HANDLE hdb, const AssessmentFinding& f)
{
   DB_STATEMENT hStmt = DBPrepare(hdb, L"UPDATE assess_findings SET result=?,reason=?,severity=?,evidence=?,last_changed=?,last_evaluated=? WHERE id=?");
   if (hStmt == nullptr)
      return false;

   wchar_t result[2] = { static_cast<wchar_t>(static_cast<int>(f.result) + '0'), 0 };
   DBBind(hStmt, 1, DB_SQLTYPE_VARCHAR, result, DB_BIND_STATIC);
   DBBind(hStmt, 2, DB_SQLTYPE_INTEGER, f.reason);
   DBBind(hStmt, 3, DB_SQLTYPE_INTEGER, f.severity);
   DBBind(hStmt, 4, DB_SQLTYPE_TEXT, DB_CTYPE_UTF8_STRING, f.evidence.c_str(), DB_BIND_STATIC);
   DBBind(hStmt, 5, DB_SQLTYPE_INTEGER, static_cast<uint32_t>(f.lastChanged));
   DBBind(hStmt, 6, DB_SQLTYPE_INTEGER, static_cast<uint32_t>(f.lastEvaluated));
   DBBind(hStmt, 7, DB_SQLTYPE_BIGINT, f.id);
   bool success = DBExecute(hStmt);
   DBFreeStatement(hStmt);
   return success;
}

/**
 * Convert condition result to finding result
 */
static inline FindingResult ToFindingResult(ConditionResult result)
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
 * Evaluate given policies for an object and bring its findings in line with the results: finding exists for
 * every policy the object is in scope of and is deleted when object leaves the scope. If single policy ID
 * is given, only findings of that policy are touched; otherwise all findings of policies are. Findings of
 * other sources are never touched.
 */
static bool ReconcileFindings(const shared_ptr<NetObj>& object, const SharedObjectArray<Policy>& policies, const wchar_t *singlePolicyId, EvaluationSummary *summary)
{
   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();

   ObjectArray<AssessmentFinding> existing(0, 32, Ownership::True);
   ObjectArray<FindingSuppression> suppressions(0, 8, Ownership::True);
   if (!LoadObjectFindings(hdb, object->getId(), &existing) || !LoadObjectSuppressions(hdb, object->getId(), &suppressions))
   {
      DBConnectionPoolReleaseConnection(hdb);
      return false;
   }

   // Evaluation can run scripts and read stored configuration, so it is done before transaction is started
   ObjectSubject subject(object);
   time_t now = time(nullptr);
   ObjectArray<AssessmentFinding> inserts(0, 32, Ownership::True);
   ObjectArray<AssessmentFinding> updates(0, 32, Ownership::False);
   IntegerArray<int64_t> inScope(32, 32);   // IDs of existing findings that stay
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
      FindingResult result = ToFindingResult(outcome.result);
      int32_t reason = static_cast<int32_t>(outcome.reason);

      AssessmentFinding *finding = nullptr;
      for(int j = 0; j < existing.size(); j++)
      {
         AssessmentFinding *f = existing.get(j);
         if ((f->sourceType == FindingSourceType::POLICY) && (f->componentIndex == -1) && !wcscmp(f->sourceId, policy->getId()) && (f->sourceSubId[0] == 0))
         {
            finding = f;
            break;
         }
      }

      if (finding == nullptr)
      {
         finding = new AssessmentFinding();
         finding->id = ++s_lastFindingId;
         finding->objectId = object->getId();
         finding->componentIndex = -1;
         finding->sourceType = FindingSourceType::POLICY;
         wcslcpy(finding->sourceId, policy->getId(), MAX_FINDING_SOURCE_ID_LENGTH);
         finding->sourceSubId[0] = 0;
         finding->result = result;
         finding->reason = reason;
         finding->severity = severity;
         finding->evidence = evidence;
         finding->firstSeen = finding->lastChanged = now;
         inserts.add(finding);
         summary->created++;
      }
      else
      {
         bool resultChanged = (finding->result != result) || (finding->reason != reason);
         if (resultChanged || (finding->severity != severity) || (finding->evidence != evidence))
         {
            finding->result = result;
            finding->reason = reason;
            finding->severity = severity;
            finding->evidence = evidence;
            if (resultChanged)
            {
               finding->lastChanged = now;
               summary->changed++;
            }
            updates.add(finding);
         }
         inScope.add(finding->id);
      }
      finding->lastEvaluated = now;
      MemFree(evidence);

      summary->policies++;
      switch(GetEffectiveFindingState(*finding, suppressions))
      {
         case FindingState::COMPLIANT:
            summary->compliant++;
            break;
         case FindingState::VIOLATION:
            summary->violations++;
            break;
         case FindingState::NOT_ASSESSABLE:
            summary->notAssessable++;
            break;
         case FindingState::SUPPRESSED:
            summary->suppressed++;
            break;
      }
   }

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
         if ((f->sourceType == FindingSourceType::POLICY) && !inScope.contains(f->id) && ((singlePolicyId == nullptr) || !wcscmp(f->sourceId, singlePolicyId)))
         {
            success = ExecuteQueryOnObject(hdb, static_cast<uint64_t>(f->id), L"DELETE FROM assess_findings WHERE id=?");
            summary->deleted++;
         }
      }
      for(int i = 0; (i < inScope.size()) && success; i++)
      {
         wchar_t query[256];
         nx_swprintf(query, 256, L"UPDATE assess_findings SET last_evaluated=%u WHERE id=?", static_cast<uint32_t>(now));
         success = ExecuteQueryOnObject(hdb, static_cast<uint64_t>(inScope.get(i)), query);
      }
      if (success)
         success = DBCommit(hdb);
      else
         DBRollback(hdb);
   }
   DBConnectionPoolReleaseConnection(hdb);

   nxlog_debug_tag(DEBUG_TAG_ASSESS, 5, L"Evaluation of object %s [%u] %s (%d policies, %d compliant, %d violations, %d not assessable, %d suppressed; %d findings created, %d changed, %d deleted)",
      object->getName(), object->getId(), success ? L"completed" : L"failed", summary->policies, summary->compliant, summary->violations,
      summary->notAssessable, summary->suppressed, summary->created, summary->changed, summary->deleted);
   return success;
}

/**
 * Evaluate all policies for an object and update its findings
 */
bool EvaluateObject(const shared_ptr<NetObj>& object, EvaluationSummary *summary)
{
   unique_ptr<SharedObjectArray<Policy>> policies = GetPolicies();
   return ReconcileFindings(object, *policies, nullptr, summary);
}

/**
 * Evaluate single policy for an object and update finding of that policy. Policy that does not exist
 * anymore has no objects in scope.
 */
bool EvaluateObjectForPolicy(const shared_ptr<NetObj>& object, const wchar_t *policyId, EvaluationSummary *summary)
{
   SharedObjectArray<Policy> policies(1, 1);
   shared_ptr<Policy> policy = FindPolicy(policyId);
   if (policy != nullptr)
      policies.add(policy);
   return ReconcileFindings(object, policies, policyId, summary);
}

/**
 * Delete all findings and suppressions of given source (within transaction started by caller)
 */
bool DeleteFindingsBySource(DB_HANDLE hdb, FindingSourceType sourceType, const wchar_t *sourceId)
{
   wchar_t query[256];
   nx_swprintf(query, 256, L"DELETE FROM assess_findings WHERE source_type='%d' AND source_id=?", static_cast<int>(sourceType));
   if (!ExecuteQueryOnObject(hdb, sourceId, query))
      return false;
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
 * Delete suppression records for given object and finding source
 */
static bool DeleteSuppression(DB_HANDLE hdb, uint32_t objectId, int32_t componentIndex, FindingSourceType sourceType, const wchar_t *sourceId, const wchar_t *sourceSubId)
{
   // Empty sub-ID is stored as NULL by some databases, so it cannot be compared with bound value
   StringBuffer query(L"DELETE FROM assess_suppressions WHERE object_id=? AND component_index=? AND source_type=? AND source_id=? AND ");
   query.append((*sourceSubId != 0) ? L"source_sub_id=?" : L"(source_sub_id IS NULL OR source_sub_id='')");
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
 * Mark finding source as false positive for an object. Existing suppression for the same source is replaced.
 */
bool SuppressFinding(uint32_t objectId, int32_t componentIndex, FindingSourceType sourceType, const wchar_t *sourceId, const wchar_t *sourceSubId, uint32_t userId, const wchar_t *comments)
{
   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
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
   DBConnectionPoolReleaseConnection(hdb);
   return success;
}

/**
 * Remove suppression of finding source for an object
 */
bool UnsuppressFinding(uint32_t objectId, int32_t componentIndex, FindingSourceType sourceType, const wchar_t *sourceId, const wchar_t *sourceSubId)
{
   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
   bool success = DeleteSuppression(hdb, objectId, componentIndex, sourceType, sourceId, sourceSubId);
   DBConnectionPoolReleaseConnection(hdb);
   return success;
}
