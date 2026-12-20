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
** File: registry.cpp
**
**/

#include "assess.h"

/**
 * Policies by ID. Protected by s_registryLock; policy objects themselves are immutable.
 */
static SharedStringObjectMap<Policy> s_policies;
static Mutex s_registryLock;
static VolatileCounter s_lastAssignmentId = 0;
static char s_policySetHash[HASH_TEXT_LENGTH] = "";

/**
 * Update hash of all policies and assignments (registry lock must be held). Objects evaluated against
 * policy set with different hash are not up to date.
 */
static void UpdatePolicySetHash()
{
   StringList ids;
   auto it = s_policies.begin();
   while(it.hasNext())
      ids.add(it.next()->key);
   ids.sort(true, true);

   SHA256_STATE state;
   SHA256Init(&state);
   for(int i = 0; i < ids.size(); i++)
   {
      shared_ptr<Policy> policy = s_policies.getShared(ids.get(i));
      char *text = json_dumps(policy->getDefinition().getJson(), JSON_COMPACT | JSON_SORT_KEYS);
      SHA256Update(&state, text, strlen(text) + 1);
      MemFree(text);
      SHA256Update(&state, policy->isEnabled() ? "E" : "D", 1);
      for(int j = 0; j < policy->getAssignments().size(); j++)
      {
         const PolicyAssignment *a = policy->getAssignments().get(j);
         text = json_dumps(a->selectionJson, JSON_COMPACT | JSON_SORT_KEYS);
         SHA256Update(&state, text, strlen(text) + 1);
         MemFree(text);
         char properties[64];
         snprintf(properties, 64, "%u/%d/%d", a->id, a->severityOverride, a->enabled ? 1 : 0);
         SHA256Update(&state, properties, strlen(properties) + 1);
      }
   }
   BYTE hash[SHA256_DIGEST_SIZE];
   SHA256Final(&state, hash);
   BinToStrA(hash, SHA256_DIGEST_SIZE, s_policySetHash);
}

/**
 * Get hash of all policies and assignments
 */
void GetPolicySetHash(char *hash)
{
   LockGuard lockGuard(s_registryLock);
   memcpy(hash, s_policySetHash, HASH_TEXT_LENGTH);
}

/**
 * Process change of policy or its assignments (registry lock must be held): objects in old and new scope
 * of the policy have to be evaluated against it, and clients have to reload list of policies.
 */
static void OnPolicyChange(const wchar_t *policyId)
{
   char oldHash[HASH_TEXT_LENGTH];
   memcpy(oldHash, s_policySetHash, HASH_TEXT_LENGTH);
   UpdatePolicySetHash();
   RequestPolicyEvaluation(policyId, oldHash, s_policySetHash);
   NotifyClientSessions(NX_NOTIFY_COMPLIANCE_POLICY_CHANGED, 0);
}

/**
 * Find assignment by ID. Returns index of assignment or -1.
 */
int Policy::findAssignment(uint32_t id) const
{
   for(int i = 0; i < m_assignments.size(); i++)
   {
      if (m_assignments.get(i)->id == id)
         return i;
   }
   return -1;
}

/**
 * Check if object is in scope of the policy: policy is enabled and applicable to the object, and object is
 * selected by at least one enabled assignment. Severity is the highest one requested by matching assignments
 * (assignment without override requests severity of the policy).
 */
bool Policy::isInScope(const AssessmentSubject& subject, int *severity) const
{
   if (!m_enabled || !m_definition->isApplicable(subject))
      return false;

   int result = -1;
   for(int i = 0; i < m_assignments.size(); i++)
   {
      const PolicyAssignment *a = m_assignments.get(i);
      if (a->enabled && a->selection->matches(subject))
         result = std::max(result, (a->severityOverride != -1) ? a->severityOverride : m_definition->getSeverity());
   }
   if (result == -1)
      return false;
   *severity = result;
   return true;
}

/**
 * Parse JSON document read from database
 */
static json_t *LoadJsonField(DB_RESULT hResult, int row, int column)
{
   char *text = DBGetFieldUTF8(hResult, row, column, nullptr, 0);
   json_error_t error;
   json_t *json = (text != nullptr) ? json_loads(text, 0, &error) : nullptr;
   MemFree(text);
   return json;
}

/**
 * Load policies and assignments from database. Invalid records are reported and skipped.
 */
void LoadPolicies()
{
   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();

   DB_RESULT hResult = DBSelect(hdb, L"SELECT policy_id,definition,enabled FROM assess_policies");
   if (hResult != nullptr)
   {
      int count = DBGetNumRows(hResult);
      for(int i = 0; i < count; i++)
      {
         wchar_t id[MAX_POLICY_ID_LENGTH];
         DBGetField(hResult, i, 0, id, MAX_POLICY_ID_LENGTH);

         json_t *json = LoadJsonField(hResult, i, 1);
         StringBuffer error;
         PolicyDefinition *definition = PolicyDefinition::parse(json, &error);
         json_decref(json);
         if ((definition == nullptr) || (wcscmp(definition->getId(), id) != 0))
         {
            nxlog_write_tag(NXLOG_WARNING, DEBUG_TAG_ASSESS, L"Compliance policy \"%s\" cannot be loaded (%s)", id,
               (definition != nullptr) ? L"policy ID does not match definition" : error.cstr());
            delete definition;
            continue;
         }
         s_policies.set(id, make_shared<Policy>(shared_ptr<PolicyDefinition>(definition), DBGetFieldLong(hResult, i, 2) != 0));
      }
      DBFreeResult(hResult);
   }

   hResult = DBSelect(hdb, L"SELECT id,policy_id,selection,severity_override,enabled,created_by FROM assess_assignments");
   if (hResult != nullptr)
   {
      int count = DBGetNumRows(hResult);
      for(int i = 0; i < count; i++)
      {
         uint32_t id = DBGetFieldUInt32(hResult, i, 0);
         if (static_cast<VolatileCounter>(id) > s_lastAssignmentId)
            s_lastAssignmentId = static_cast<VolatileCounter>(id);

         wchar_t policyId[MAX_POLICY_ID_LENGTH];
         DBGetField(hResult, i, 1, policyId, MAX_POLICY_ID_LENGTH);
         shared_ptr<Policy> policy = s_policies.getShared(policyId);

         json_t *json = LoadJsonField(hResult, i, 2);
         StringBuffer error;
         AssessmentSelection *selection = (policy != nullptr) ? AssessmentSelection::parse(json, &error) : nullptr;
         if (selection != nullptr)
         {
            policy->addAssignment(make_shared<PolicyAssignment>(id, selection, json, DBGetFieldLong(hResult, i, 3), DBGetFieldLong(hResult, i, 4) != 0, DBGetFieldUInt32(hResult, i, 5)));
         }
         else
         {
            nxlog_write_tag(NXLOG_WARNING, DEBUG_TAG_ASSESS, L"Assignment [%u] of compliance policy \"%s\" cannot be loaded (%s)", id, policyId,
               (policy != nullptr) ? error.cstr() : L"policy does not exist");
         }
         json_decref(json);
      }
      DBFreeResult(hResult);
   }

   DBConnectionPoolReleaseConnection(hdb);
   UpdatePolicySetHash();
   nxlog_debug_tag(DEBUG_TAG_ASSESS, 2, L"%d compliance policies loaded", s_policies.size());
}

/**
 * Get all policies
 */
unique_ptr<SharedObjectArray<Policy>> GetPolicies()
{
   auto policies = make_unique<SharedObjectArray<Policy>>(0, 64);
   LockGuard lockGuard(s_registryLock);
   auto it = s_policies.begin();
   while(it.hasNext())
      policies->add(*it.next()->value);
   return policies;
}

/**
 * Find policy by ID
 */
shared_ptr<Policy> FindPolicy(const wchar_t *id)
{
   LockGuard lockGuard(s_registryLock);
   return s_policies.getShared(id);
}

/**
 * Find policy that owns given assignment (registry lock must be held). Returns index of assignment within policy.
 */
static shared_ptr<Policy> FindPolicyByAssignment(uint32_t assignmentId, int *index)
{
   auto it = s_policies.begin();
   while(it.hasNext())
   {
      const shared_ptr<Policy>& policy = *it.next()->value;
      *index = policy->findAssignment(assignmentId);
      if (*index != -1)
         return policy;
   }
   return shared_ptr<Policy>();
}

/**
 * Bind JSON document as UTF-8 text. Returned text has to be freed after statement execution.
 */
static char *BindJson(DB_STATEMENT hStmt, int pos, json_t *json)
{
   char *text = json_dumps(json, JSON_COMPACT);
   DBBind(hStmt, pos, DB_SQLTYPE_TEXT, DB_CTYPE_UTF8_STRING, text, DB_BIND_STATIC);
   return text;
}

/**
 * Execute query with policy ID as the only parameter
 */
static bool ExecuteQueryOnPolicy(DB_HANDLE hdb, const wchar_t *query, const wchar_t *policyId)
{
   DB_STATEMENT hStmt = DBPrepare(hdb, query);
   if (hStmt == nullptr)
      return false;
   DBBind(hStmt, 1, DB_SQLTYPE_VARCHAR, policyId, DB_BIND_STATIC);
   bool success = DBExecute(hStmt);
   DBFreeStatement(hStmt);
   return success;
}

/**
 * Save policy definition and state to database. New policy replaces stored policy with same ID that could not be
 * loaded, together with its assignments.
 */
static bool SavePolicy(const PolicyDefinition& definition, bool enabled, bool isNew)
{
   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
   bool success = DBBegin(hdb);
   if (success && isNew)
   {
      success = ExecuteQueryOnPolicy(hdb, L"DELETE FROM assess_assignments WHERE policy_id=?", definition.getId()) &&
                ExecuteQueryOnPolicy(hdb, L"DELETE FROM assess_policies WHERE policy_id=?", definition.getId());
   }
   if (success)
   {
      DB_STATEMENT hStmt = DBPrepare(hdb, isNew ?
         L"INSERT INTO assess_policies (rev,definition,enabled,policy_id) VALUES (?,?,?,?)" :
         L"UPDATE assess_policies SET rev=?,definition=?,enabled=? WHERE policy_id=?");
      if (hStmt != nullptr)
      {
         DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, definition.getRevision());
         char *text = BindJson(hStmt, 2, definition.getJson());
         DBBind(hStmt, 3, DB_SQLTYPE_VARCHAR, enabled ? L"1" : L"0", DB_BIND_STATIC);
         DBBind(hStmt, 4, DB_SQLTYPE_VARCHAR, definition.getId(), DB_BIND_STATIC);
         success = DBExecute(hStmt);
         DBFreeStatement(hStmt);
         MemFree(text);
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
   DBConnectionPoolReleaseConnection(hdb);
   return success;
}

/**
 * Create policy or replace definition and state of existing policy. Assignments of existing policy are kept;
 * new policy has no assignments.
 */
PolicyOperationResult UpdatePolicy(json_t *definition, bool enabled, StringBuffer *error)
{
   shared_ptr<PolicyDefinition> parsed(PolicyDefinition::parse(definition, error));
   if (parsed == nullptr)
      return PolicyOperationResult::INVALID_DEFINITION;

   LockGuard lockGuard(s_registryLock);
   shared_ptr<Policy> current = s_policies.getShared(parsed->getId());
   bool sameDefinition = (current != nullptr) && json_equal(current->getDefinition().getJson(), definition);
   if (sameDefinition && (current->isEnabled() == enabled))
      return PolicyOperationResult::SUCCESS;

   // Stored definition can refer to a platform that is not known anymore; that does not prevent change of its state
   if (!sameDefinition && !parsed->checkPlatforms(error))
      return PolicyOperationResult::INVALID_DEFINITION;
   if (!SavePolicy(*parsed, enabled, current == nullptr))
      return PolicyOperationResult::DB_FAILURE;

   s_policies.set(parsed->getId(), (current != nullptr) ? make_shared<Policy>(*current, parsed, enabled) : make_shared<Policy>(parsed, enabled));
   OnPolicyChange(parsed->getId());
   nxlog_debug_tag(DEBUG_TAG_ASSESS, 4, L"Compliance policy \"%s\" %s (revision %d, %s)", parsed->getId(), (current != nullptr) ? L"updated" : L"created",
      parsed->getRevision(), enabled ? L"enabled" : L"disabled");
   return PolicyOperationResult::SUCCESS;
}

/**
 * Enable or disable policy
 */
PolicyOperationResult SetPolicyEnabled(const wchar_t *id, bool enabled)
{
   LockGuard lockGuard(s_registryLock);
   shared_ptr<Policy> current = s_policies.getShared(id);
   if (current == nullptr)
      return PolicyOperationResult::NOT_FOUND;
   if (current->isEnabled() == enabled)
      return PolicyOperationResult::SUCCESS;
   if (!SavePolicy(current->getDefinition(), enabled, false))
      return PolicyOperationResult::DB_FAILURE;

   s_policies.set(id, make_shared<Policy>(*current, current->getSharedDefinition(), enabled));
   OnPolicyChange(id);
   nxlog_debug_tag(DEBUG_TAG_ASSESS, 4, L"Compliance policy \"%s\" %s", id, enabled ? L"enabled" : L"disabled");
   return PolicyOperationResult::SUCCESS;
}

/**
 * Delete policy with all its assignments and suppressions. Findings are deleted by evaluation that follows
 * policy change (deleted policy has no objects in scope), so that open violations are reported as resolved.
 */
PolicyOperationResult DeletePolicy(const wchar_t *id)
{
   LockGuard lockGuard(s_registryLock);
   if (!s_policies.contains(id))
      return PolicyOperationResult::NOT_FOUND;

   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
   bool success = DBBegin(hdb);
   if (success)
   {
      success = ExecuteQueryOnObject(hdb, id, L"DELETE FROM assess_assignments WHERE policy_id=?") &&
                ExecuteQueryOnObject(hdb, id, L"DELETE FROM assess_policies WHERE policy_id=?") &&
                DeleteSuppressionsBySource(hdb, FindingSourceType::POLICY, id);
      if (success)
         success = DBCommit(hdb);
      else
         DBRollback(hdb);
   }
   DBConnectionPoolReleaseConnection(hdb);
   if (!success)
      return PolicyOperationResult::DB_FAILURE;

   s_policies.remove(id);
   OnPolicyChange(id);
   nxlog_debug_tag(DEBUG_TAG_ASSESS, 4, L"Compliance policy \"%s\" deleted", id);
   return PolicyOperationResult::SUCCESS;
}

/**
 * Create assignment (ID 0) or replace existing assignment. Existing assignment cannot be moved to another policy.
 */
PolicyOperationResult UpdateAssignment(uint32_t id, const wchar_t *policyId, json_t *selection, int severityOverride, bool enabled, uint32_t userId, uint32_t *assignmentId, StringBuffer *error)
{
   if ((severityOverride < -1) || (severityOverride > POLICY_SEVERITY_CRITICAL))
   {
      error->append(L"invalid severity override");
      return PolicyOperationResult::INVALID_DEFINITION;
   }

   AssessmentSelection *parsed = AssessmentSelection::parse(selection, error);
   if (parsed == nullptr)
      return PolicyOperationResult::INVALID_DEFINITION;

   LockGuard lockGuard(s_registryLock);
   shared_ptr<Policy> current = s_policies.getShared(policyId);
   int index = (id != 0) ? ((current != nullptr) ? current->findAssignment(id) : -1) : -1;
   if ((current == nullptr) || ((id != 0) && (index == -1)))
   {
      delete parsed;
      return PolicyOperationResult::NOT_FOUND;
   }

   // Stored selection can refer to a platform that is not known anymore; that does not prevent other changes
   if (((index == -1) || !json_equal(current->getAssignments().get(index)->selectionJson, selection)) && !parsed->checkPlatforms(error))
   {
      delete parsed;
      return PolicyOperationResult::INVALID_DEFINITION;
   }

   bool isNew = (id == 0);
   if (isNew)
      id = static_cast<uint32_t>(InterlockedIncrement(&s_lastAssignmentId));
   else
      userId = current->getAssignments().get(index)->createdBy;
   auto assignment = make_shared<PolicyAssignment>(id, parsed, selection, severityOverride, enabled, userId);

   bool success = false;
   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
   DB_STATEMENT hStmt = DBPrepare(hdb, isNew ?
      L"INSERT INTO assess_assignments (policy_id,selection,severity_override,enabled,created_by,id) VALUES (?,?,?,?,?,?)" :
      L"UPDATE assess_assignments SET policy_id=?,selection=?,severity_override=?,enabled=?,created_by=? WHERE id=?");
   if (hStmt != nullptr)
   {
      DBBind(hStmt, 1, DB_SQLTYPE_VARCHAR, policyId, DB_BIND_STATIC);
      char *text = BindJson(hStmt, 2, selection);
      DBBind(hStmt, 3, DB_SQLTYPE_INTEGER, static_cast<int32_t>(severityOverride));
      DBBind(hStmt, 4, DB_SQLTYPE_VARCHAR, enabled ? L"1" : L"0", DB_BIND_STATIC);
      DBBind(hStmt, 5, DB_SQLTYPE_INTEGER, userId);
      DBBind(hStmt, 6, DB_SQLTYPE_INTEGER, id);
      success = DBExecute(hStmt);
      DBFreeStatement(hStmt);
      MemFree(text);
   }
   DBConnectionPoolReleaseConnection(hdb);
   if (!success)
      return PolicyOperationResult::DB_FAILURE;

   auto updated = make_shared<Policy>(*current, current->getSharedDefinition(), current->isEnabled());
   if (isNew)
      updated->addAssignment(assignment);
   else
      updated->replaceAssignment(index, assignment);
   s_policies.set(policyId, updated);
   OnPolicyChange(policyId);
   *assignmentId = id;
   nxlog_debug_tag(DEBUG_TAG_ASSESS, 4, L"Assignment [%u] of compliance policy \"%s\" %s", id, policyId, isNew ? L"created" : L"updated");
   return PolicyOperationResult::SUCCESS;
}

/**
 * Delete assignment
 */
PolicyOperationResult DeleteAssignment(uint32_t id)
{
   LockGuard lockGuard(s_registryLock);
   int index;
   shared_ptr<Policy> current = FindPolicyByAssignment(id, &index);
   if (current == nullptr)
      return PolicyOperationResult::NOT_FOUND;

   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
   bool success = ExecuteQueryOnObject(hdb, id, L"DELETE FROM assess_assignments WHERE id=?");
   DBConnectionPoolReleaseConnection(hdb);
   if (!success)
      return PolicyOperationResult::DB_FAILURE;

   auto updated = make_shared<Policy>(*current, current->getSharedDefinition(), current->isEnabled());
   updated->removeAssignment(index);
   s_policies.set(current->getId(), updated);
   OnPolicyChange(current->getId());
   nxlog_debug_tag(DEBUG_TAG_ASSESS, 4, L"Assignment [%u] of compliance policy \"%s\" deleted", id, current->getId());
   return PolicyOperationResult::SUCCESS;
}
