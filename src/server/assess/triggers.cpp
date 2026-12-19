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
** File: triggers.cpp
**
**/

#include "assess.h"
#include <device-backup.h>
#include <map>

/**
 * Evaluation thread pool. Created when server is started (on active cluster node only), so nothing is
 * evaluated, written to database or reported before that.
 */
static ThreadPool *s_threadPool = nullptr;

/**
 * Summary of evaluations requested for many objects by one change (of a policy, of advisories or of advisory
 * rules). Shared by all those evaluations; changes they do not report by individual events are reported by
 * single summary event with the server as source, posted when last of them is completed.
 */
struct EvaluationBatchSummary
{
   Mutex mutex;
   wchar_t policyId[MAX_POLICY_ID_LENGTH];   // Empty if batch is not for single policy
   EvaluationSummary total;

   EvaluationBatchSummary(const wchar_t *_policyId) : mutex(MutexType::FAST)
   {
      wcslcpy(policyId, _policyId, MAX_POLICY_ID_LENGTH);
   }

   ~EvaluationBatchSummary()
   {
      if (total.unreported > 0)
         PostSummaryEvent(g_dwMgmtNode, (policyId[0] != 0) ? L"policy" : L"advisories", policyId, total);
   }

   void add(const EvaluationSummary& summary)
   {
      mutex.lock();
      total.add(summary);
      mutex.unlock();
   }
};

/**
 * Requested evaluation of an object that is not started yet
 */
struct PendingEvaluation
{
   bool force;
   shared_ptr<EvaluationBatchSummary> batch;   // Batch the evaluation belongs to, if any

   PendingEvaluation()
   {
      force = false;
   }
};

/**
 * Objects with requested evaluation that is not started yet
 */
static std::map<uint32_t, PendingEvaluation> s_pending;
static Mutex s_pendingLock(MutexType::FAST);

/**
 * Per-object assessment state: what the object was last evaluated against
 */
struct ObjectState
{
   char firmwareHash[HASH_TEXT_LENGTH];
   char configHash[HASH_TEXT_LENGTH];
   char policiesHash[HASH_TEXT_LENGTH];
   char advisoriesHash[HASH_TEXT_LENGTH];
   bool exists;

   ObjectState()
   {
      firmwareHash[0] = 0;
      configHash[0] = 0;
      policiesHash[0] = 0;
      advisoriesHash[0] = 0;
      exists = false;
   }

   bool equals(const ObjectState& other) const
   {
      return !strcmp(firmwareHash, other.firmwareHash) && !strcmp(configHash, other.configHash) && !strcmp(policiesHash, other.policiesHash) &&
         !strcmp(advisoriesHash, other.advisoriesHash);
   }
};

/**
 * Get key for serialized execution of tasks related to given object
 */
static inline void GetObjectKey(uint32_t objectId, wchar_t *key)
{
   nx_swprintf(key, 16, L"%u", objectId);
}

/**
 * Calculate current state of the node. Firmware hash covers firmware list with definitions of its platforms and
 * device properties that conditions and selections can refer to; configuration hash covers latest stored configuration; advisories hash covers
 * affects entries of given advisory dataset on platforms of node's firmware (empty if there are none) and
 * rules that target those entries.
 */
static void GetCurrentState(const Node& node, const AdvisoryDataset& dataset, const AdvisoryRuleSet& rules, ObjectState *state)
{
   StringBuffer identity;
   StructArray<FirmwareInfo> firmware = node.getFirmwareInformation();
   for(int i = 0; i < firmware.size(); i++)
   {
      const FirmwareInfo *fw = firmware.get(i);
      identity.appendFormattedString(L"%d/%d/%s/%s/%s", static_cast<int>(fw->role), fw->componentIndex, fw->platform, fw->version, fw->raw);
      // Definition of the platform decides how versions are compared and configuration is read
      const FirmwarePlatform *platform = FindFirmwarePlatform(fw->platform);
      if (platform != nullptr)
         identity.appendFormattedString(L"/%d/%d\n", static_cast<int>(platform->scheme), static_cast<int>(platform->configDialect));
      else
         identity.append(L"/-\n");
   }
   identity.appendFormattedString(L"%s\n%s\n%s\n" UINT64X_FMT(L"016") L"\n%u/%u", node.getProductCode().cstr(), node.getProductName().cstr(),
      node.getSNMPObjectId().toString().cstr(), node.getCapabilities(), node.getCipVendorCode(), node.getCipDeviceType());
   char *text = identity.getUTF8String();
   BYTE hash[SHA256_DIGEST_SIZE];
   CalculateSHA256Hash(text, strlen(text), hash);
   MemFree(text);
   BinToStrA(hash, SHA256_DIGEST_SIZE, state->firmwareHash);

   // List of backups has metadata only and starts with latest backup
   std::pair<DeviceBackupApiStatus, std::vector<BackupData>> backups = DevBackupGetBackupList(node);
   if ((backups.first == DeviceBackupApiStatus::SUCCESS) && !backups.second.empty())
   {
      SHA256_STATE context;
      SHA256Init(&context);
      SHA256Update(&context, backups.second[0].runningConfigHash, SHA256_DIGEST_SIZE);
      SHA256Update(&context, backups.second[0].startupConfigHash, SHA256_DIGEST_SIZE);
      SHA256Final(&context, hash);
      BinToStrA(hash, SHA256_DIGEST_SIZE, state->configHash);
   }

   GetPolicySetHash(state->policiesHash);

   SHA256_STATE context;
   SHA256Init(&context);
   bool platformFound = false;
   for(int i = 0; i < firmware.size(); i++)
   {
      const FirmwareInfo *fw = firmware.get(i);
      const BYTE *digest = (fw->componentIndex == -1) ? dataset.getPlatformDigest(fw->platform) : nullptr;
      if (digest != nullptr)
      {
         SHA256Update(&context, fw->platform, wcslen(fw->platform) * sizeof(wchar_t));
         SHA256Update(&context, digest, SHA256_DIGEST_SIZE);
         const BYTE *rulesDigest = rules.getPlatformDigest(fw->platform);
         if (rulesDigest != nullptr)
            SHA256Update(&context, rulesDigest, SHA256_DIGEST_SIZE);
         platformFound = true;
      }
   }
   SHA256Final(&context, hash);   // Finalized in any case to release hash context
   if (platformFound)
      BinToStrA(hash, SHA256_DIGEST_SIZE, state->advisoriesHash);
}

/**
 * Load stored state of the object
 */
static void LoadObjectState(DB_HANDLE hdb, uint32_t objectId, ObjectState *state)
{
   DB_STATEMENT hStmt = DBPrepare(hdb, L"SELECT firmware_hash,config_hash,policies_hash,advisories_hash FROM assess_object_state WHERE object_id=?");
   if (hStmt == nullptr)
      return;

   DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, objectId);
   DB_RESULT hResult = DBSelectPrepared(hStmt);
   if (hResult != nullptr)
   {
      if (DBGetNumRows(hResult) > 0)
      {
         DBGetFieldA(hResult, 0, 0, state->firmwareHash, HASH_TEXT_LENGTH);
         DBGetFieldA(hResult, 0, 1, state->configHash, HASH_TEXT_LENGTH);
         DBGetFieldA(hResult, 0, 2, state->policiesHash, HASH_TEXT_LENGTH);
         DBGetFieldA(hResult, 0, 3, state->advisoriesHash, HASH_TEXT_LENGTH);
         state->exists = true;
      }
      DBFreeResult(hResult);
   }
   DBFreeStatement(hStmt);
}

/**
 * Save state of the object
 */
static void SaveObjectState(DB_HANDLE hdb, uint32_t objectId, const ObjectState& state, bool exists)
{
   DB_STATEMENT hStmt = DBPrepare(hdb, exists ?
      L"UPDATE assess_object_state SET firmware_hash=?,config_hash=?,policies_hash=?,advisories_hash=?,last_evaluated=? WHERE object_id=?" :
      L"INSERT INTO assess_object_state (firmware_hash,config_hash,policies_hash,advisories_hash,last_evaluated,object_id) VALUES (?,?,?,?,?,?)");
   if (hStmt == nullptr)
      return;

   DBBind(hStmt, 1, DB_SQLTYPE_VARCHAR, DB_CTYPE_UTF8_STRING, state.firmwareHash, DB_BIND_STATIC);
   DBBind(hStmt, 2, DB_SQLTYPE_VARCHAR, DB_CTYPE_UTF8_STRING, state.configHash, DB_BIND_STATIC);
   DBBind(hStmt, 3, DB_SQLTYPE_VARCHAR, DB_CTYPE_UTF8_STRING, state.policiesHash, DB_BIND_STATIC);
   DBBind(hStmt, 4, DB_SQLTYPE_VARCHAR, DB_CTYPE_UTF8_STRING, state.advisoriesHash, DB_BIND_STATIC);
   DBBind(hStmt, 5, DB_SQLTYPE_INTEGER, static_cast<uint32_t>(time(nullptr)));
   DBBind(hStmt, 6, DB_SQLTYPE_INTEGER, objectId);
   DBExecute(hStmt);
   DBFreeStatement(hStmt);
}

/**
 * Evaluate all policies and advisories for an object if it is requested by force or if object's state differs
 * from stored one
 */
static void EvaluationTask(void *arg)
{
   uint32_t objectId = CAST_FROM_POINTER(arg, uint32_t);

   PendingEvaluation request;
   s_pendingLock.lock();
   auto it = s_pending.find(objectId);
   if (it != s_pending.end())
   {
      request = it->second;
      s_pending.erase(it);
   }
   s_pendingLock.unlock();

   shared_ptr<NetObj> object = FindObjectById(objectId, OBJECT_NODE);
   if ((object == nullptr) || object->isDeleteInitiated())
      return;

   // State is calculated for the same advisory dataset and rules the object is evaluated against, so that
   // an import or a change of rules that happens in between is not missed
   AdvisoryData advisoryData = GetAdvisoryData();
   ObjectState current, stored;
   GetCurrentState(static_cast<Node&>(*object), *advisoryData.dataset, *advisoryData.rules, &current);

   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
   LoadObjectState(hdb, objectId, &stored);
   DBConnectionPoolReleaseConnection(hdb);

   if (!request.force && stored.exists && current.equals(stored))
   {
      nxlog_debug_tag(DEBUG_TAG_ASSESS, 6, L"Evaluation of object %s [%u] skipped (nothing changed)", object->getName(), objectId);
      return;
   }

   // Findings are recorded without individual events when the object is evaluated for the first time; for exposures,
   // also when advisories for platforms of its firmware are there for the first time (object was not evaluated against any)
   EvaluationMode mode = EvaluationMode::NORMAL;
   if (!stored.exists)
      mode = EvaluationMode::FIRST_EVALUATION;
   else if ((stored.advisoriesHash[0] == 0) && (current.advisoriesHash[0] != 0))
      mode = EvaluationMode::ADVISORY_BASELINE;

   EvaluationSummary summary;
   if (EvaluateObject(object, advisoryData, mode, &summary))
   {
      hdb = DBConnectionPoolAcquireConnection();
      SaveObjectState(hdb, objectId, current, stored.exists);
      DBConnectionPoolReleaseConnection(hdb);

      if (request.batch != nullptr)
         request.batch->add(summary);
      else if (summary.unreported > 0)
         PostSummaryEvent(objectId, L"object", L"", summary);
   }

   // Enrichment data is not part of object state: when it is replaced, priority of existing findings is updated
   // without evaluation. Evaluation that was running at that moment could have stored priority calculated from
   // the old data after that, so it is repeated.
   if (GetAdvisoryData().enrichment != advisoryData.enrichment)
      RequestEvaluation(objectId, true);
}

/**
 * Request evaluation of all policies and advisories for an object, optionally as part of a batch. Evaluation
 * that is already requested and not started is not requested again; it joins the batch if it has none.
 */
static void RequestEvaluation(uint32_t objectId, bool force, const shared_ptr<EvaluationBatchSummary>& batch)
{
   if (s_threadPool == nullptr)
      return;

   s_pendingLock.lock();
   auto it = s_pending.find(objectId);
   bool queued = (it != s_pending.end());
   PendingEvaluation& request = queued ? it->second : s_pending[objectId];
   request.force = request.force || force;
   if (request.batch == nullptr)
      request.batch = batch;
   s_pendingLock.unlock();

   if (!queued)
   {
      wchar_t key[16];
      GetObjectKey(objectId, key);
      ThreadPoolExecuteSerialized(s_threadPool, key, EvaluationTask, CAST_TO_POINTER(objectId, void*));
   }
}

/**
 * Request evaluation of all policies and advisories for an object. Evaluation is done by evaluation thread pool;
 * unless forced, it is skipped when firmware, stored configuration, policies and advisories for platforms of
 * object's firmware are the same as at previous evaluation.
 */
void RequestEvaluation(uint32_t objectId, bool force)
{
   RequestEvaluation(objectId, force, shared_ptr<EvaluationBatchSummary>());
}

/**
 * Request forced evaluation of all nodes
 */
void RequestEvaluationOfAllNodes()
{
   unique_ptr<SharedObjectArray<NetObj>> nodes = g_idxNodeById.getObjects();
   for(int i = 0; i < nodes->size(); i++)
      RequestEvaluation(nodes->get(i)->getId(), true);
   nxlog_debug_tag(DEBUG_TAG_ASSESS, 4, L"Evaluation of all nodes requested (%d nodes)", nodes->size());
}

/**
 * Request evaluation of nodes that have firmware on any of given platforms (after change of advisories or
 * advisory rules for those platforms). Evaluation is not forced: node is evaluated if advisories or rules for
 * its platforms did change. Changes that are not reported by individual events are reported by one summary
 * event for all nodes.
 */
void RequestEvaluationForPlatforms(const StringSet& platforms)
{
   shared_ptr<EvaluationBatchSummary> batch = make_shared<EvaluationBatchSummary>(L"");
   int count = 0;
   unique_ptr<SharedObjectArray<NetObj>> nodes = g_idxNodeById.getObjects();
   for(int i = 0; i < nodes->size(); i++)
   {
      StructArray<FirmwareInfo> firmware = static_cast<Node*>(nodes->get(i))->getFirmwareInformation();
      for(int j = 0; j < firmware.size(); j++)
      {
         if ((firmware.get(j)->componentIndex == -1) && platforms.contains(firmware.get(j)->platform))
         {
            RequestEvaluation(nodes->get(i)->getId(), false, batch);
            count++;
            break;
         }
      }
   }
   nxlog_debug_tag(DEBUG_TAG_ASSESS, 4, L"Evaluation requested for %d nodes with firmware on platforms with changed definition, advisories or advisory rules", count);
}

/**
 * Evaluation of single policy for an object
 */
struct PolicyEvaluationRequest
{
   shared_ptr<EvaluationBatchSummary> batch;
   uint32_t objectId;
   wchar_t policyId[MAX_POLICY_ID_LENGTH];
   char oldPolicySetHash[HASH_TEXT_LENGTH];
   char newPolicySetHash[HASH_TEXT_LENGTH];
};

/**
 * Evaluate single policy for an object after change of that policy. Object that was up to date with
 * policies before the change is up to date after it.
 */
static void PolicyEvaluationTask(PolicyEvaluationRequest *request)
{
   shared_ptr<NetObj> object = FindObjectById(request->objectId, OBJECT_NODE);
   if ((object != nullptr) && !object->isDeleteInitiated())
   {
      EvaluationSummary summary;
      if (EvaluateObjectForPolicy(object, request->policyId, &summary))
      {
         request->batch->add(summary);

         DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
         DB_STATEMENT hStmt = DBPrepare(hdb, L"UPDATE assess_object_state SET policies_hash=? WHERE object_id=? AND policies_hash=?");
         if (hStmt != nullptr)
         {
            DBBind(hStmt, 1, DB_SQLTYPE_VARCHAR, DB_CTYPE_UTF8_STRING, request->newPolicySetHash, DB_BIND_STATIC);
            DBBind(hStmt, 2, DB_SQLTYPE_INTEGER, request->objectId);
            DBBind(hStmt, 3, DB_SQLTYPE_VARCHAR, DB_CTYPE_UTF8_STRING, request->oldPolicySetHash, DB_BIND_STATIC);
            DBExecute(hStmt);
            DBFreeStatement(hStmt);
         }
         DBConnectionPoolReleaseConnection(hdb);
      }
   }
   delete request;
}

/**
 * Request evaluation of single policy for all nodes after change of that policy or its assignments
 */
void RequestPolicyEvaluation(const wchar_t *policyId, const char *oldPolicySetHash, const char *newPolicySetHash)
{
   if (s_threadPool == nullptr)
      return;

   shared_ptr<EvaluationBatchSummary> batch = make_shared<EvaluationBatchSummary>(policyId);
   unique_ptr<SharedObjectArray<NetObj>> nodes = g_idxNodeById.getObjects();
   for(int i = 0; i < nodes->size(); i++)
   {
      auto request = new PolicyEvaluationRequest();
      request->batch = batch;
      request->objectId = nodes->get(i)->getId();
      wcslcpy(request->policyId, policyId, MAX_POLICY_ID_LENGTH);
      memcpy(request->oldPolicySetHash, oldPolicySetHash, HASH_TEXT_LENGTH);
      memcpy(request->newPolicySetHash, newPolicySetHash, HASH_TEXT_LENGTH);
      wchar_t key[16];
      GetObjectKey(request->objectId, key);
      ThreadPoolExecuteSerialized(s_threadPool, key, PolicyEvaluationTask, request);
   }
   nxlog_debug_tag(DEBUG_TAG_ASSESS, 4, L"Evaluation of policy \"%s\" requested for %d nodes", policyId, nodes->size());
}

/**
 * Delete findings, suppressions and state of deleted object
 */
static void ObjectCleanupTask(void *arg)
{
   uint32_t objectId = CAST_FROM_POINTER(arg, uint32_t);
   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
   if (DBBegin(hdb))
   {
      if (ExecuteQueryOnObject(hdb, objectId, L"DELETE FROM assess_findings WHERE object_id=?") &&
          ExecuteQueryOnObject(hdb, objectId, L"DELETE FROM assess_suppressions WHERE object_id=?") &&
          ExecuteQueryOnObject(hdb, objectId, L"DELETE FROM assess_object_state WHERE object_id=?"))
         DBCommit(hdb);
      else
         DBRollback(hdb);
   }
   DBConnectionPoolReleaseConnection(hdb);
}

/**
 * Request deletion of everything stored for an object. Executed after evaluations of that object that are already queued.
 */
void RequestObjectCleanup(uint32_t objectId)
{
   if (s_threadPool == nullptr)
      return;
   wchar_t key[16];
   GetObjectKey(objectId, key);
   ThreadPoolExecuteSerialized(s_threadPool, key, ObjectCleanupTask, CAST_TO_POINTER(objectId, void*));
}

/**
 * Start evaluation: from this point requests are accepted
 */
void StartEvaluation()
{
   s_threadPool = ThreadPoolCreate(L"ASSESS", ConfigReadInt(L"ThreadPool.Assessment.BaseSize", 2), ConfigReadInt(L"ThreadPool.Assessment.MaxSize", 16));
}

/**
 * Stop evaluation
 */
void StopEvaluation()
{
   ThreadPool *pool = s_threadPool;
   s_threadPool = nullptr;
   if (pool != nullptr)
      ThreadPoolDestroy(pool);
}
