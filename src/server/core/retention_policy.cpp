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
** File: retention_policy.cpp
**
**/

#include "nxcore.h"

#define DEBUG_TAG L"dc.retention"

/**
 * Configured retention policies
 */
static ObjectArray<RetentionPolicy> s_policies(0, 16, Ownership::True);
static RWLock s_policyLock;

/**
 * Create retention policy from database record. Expected column order: id,name,description,retention_time,hourly_retention,daily_retention
 */
RetentionPolicy::RetentionPolicy(DB_RESULT hResult, int row)
{
   m_id = DBGetFieldUInt32(hResult, row, 0);
   DBGetField(hResult, row, 1, m_name, 64);
   DBGetField(hResult, row, 2, m_description, 256);
   m_retentionTime = DBGetFieldInt32(hResult, row, 3);
   m_hourlyRetention = DBGetFieldInt32(hResult, row, 4);
   m_dailyRetention = DBGetFieldInt32(hResult, row, 5);
}

/**
 * Create retention policy from NXCP message
 */
RetentionPolicy::RetentionPolicy(const NXCPMessage& msg)
{
   m_id = msg.getFieldAsUInt32(VID_RETENTION_POLICY_ID);
   msg.getFieldAsString(VID_NAME, m_name, 64);
   Trim(m_name);
   msg.getFieldAsString(VID_DESCRIPTION, m_description, 256);
   m_retentionTime = msg.getFieldAsInt32(VID_RETENTION_TIME);
   m_hourlyRetention = msg.getFieldAsInt32(VID_DCI_HOURLY_RETENTION);
   m_dailyRetention = msg.getFieldAsInt32(VID_DCI_DAILY_RETENTION);
}

/**
 * Create empty retention policy (to be filled from JSON)
 */
RetentionPolicy::RetentionPolicy()
{
   m_id = 0;
   m_name[0] = 0;
   m_description[0] = 0;
   m_retentionTime = 0;
   m_hourlyRetention = 0;
   m_dailyRetention = 0;
}

/**
 * Update policy from JSON. Fields absent in JSON are left unchanged; policy ID is never taken from JSON. Returns false
 * if any field has incompatible type.
 */
bool RetentionPolicy::updateFromJson(json_t *json)
{
   if (!json_object_update_string(json, "name", m_name, 64) ||
       !json_object_update_string(json, "description", m_description, 256) ||
       !json_object_update_integer(json, "retentionTime", &m_retentionTime) ||
       !json_object_update_integer(json, "hourlyRetention", &m_hourlyRetention) ||
       !json_object_update_integer(json, "dailyRetention", &m_dailyRetention))
      return false;
   Trim(m_name);
   return true;
}

/**
 * Fill NXCP message with policy data starting at given field ID
 */
void RetentionPolicy::fillMessage(NXCPMessage *msg, uint32_t baseId) const
{
   msg->setField(baseId, m_id);
   msg->setField(baseId + 1, m_name);
   msg->setField(baseId + 2, m_description);
   msg->setField(baseId + 3, m_retentionTime);
   msg->setField(baseId + 4, m_hourlyRetention);
   msg->setField(baseId + 5, m_dailyRetention);
}

/**
 * Serialize to JSON
 */
json_t *RetentionPolicy::toJson() const
{
   json_t *json = json_object();
   json_object_set_new(json, "id", json_integer(m_id));
   json_object_set_new(json, "name", json_string_t(m_name));
   json_object_set_new(json, "description", json_string_t(m_description));
   json_object_set_new(json, "retentionTime", json_integer(m_retentionTime));
   json_object_set_new(json, "hourlyRetention", json_integer(m_hourlyRetention));
   json_object_set_new(json, "dailyRetention", json_integer(m_dailyRetention));
   return json;
}

/**
 * Save policy to database
 */
bool RetentionPolicy::saveToDatabase() const
{
   static const wchar_t *columns[] = { L"name", L"description", L"retention_time", L"hourly_retention", L"daily_retention", nullptr };

   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
   DB_STATEMENT hStmt = DBPrepareMerge(hdb, L"dci_retention_policies", L"id", m_id, columns);
   bool success = false;
   if (hStmt != nullptr)
   {
      DBBind(hStmt, 1, DB_SQLTYPE_VARCHAR, m_name, DB_BIND_STATIC);
      DBBind(hStmt, 2, DB_SQLTYPE_VARCHAR, m_description, DB_BIND_STATIC);
      DBBind(hStmt, 3, DB_SQLTYPE_INTEGER, m_retentionTime);
      DBBind(hStmt, 4, DB_SQLTYPE_INTEGER, m_hourlyRetention);
      DBBind(hStmt, 5, DB_SQLTYPE_INTEGER, m_dailyRetention);
      DBBind(hStmt, 6, DB_SQLTYPE_INTEGER, m_id);
      success = DBExecute(hStmt);
      DBFreeStatement(hStmt);
   }
   DBConnectionPoolReleaseConnection(hdb);
   return success;
}

/**
 * Load retention policies from database, replacing already loaded ones
 */
void LoadRetentionPolicies()
{
   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
   DB_RESULT hResult = DBSelect(hdb, L"SELECT id,name,description,retention_time,hourly_retention,daily_retention FROM dci_retention_policies");
   if (hResult != nullptr)
   {
      int count = DBGetNumRows(hResult);
      s_policyLock.writeLock();
      s_policies.clear();
      for(int i = 0; i < count; i++)
         s_policies.add(new RetentionPolicy(hResult, i));
      s_policyLock.unlock();
      DBFreeResult(hResult);
      nxlog_debug_tag(DEBUG_TAG, 2, L"%d DCI retention policies loaded", count);
   }
   DBConnectionPoolReleaseConnection(hdb);
}

/**
 * Find index of policy with given ID. Caller must hold lock.
 */
static int FindPolicyIndex(uint32_t id)
{
   for(int i = 0; i < s_policies.size(); i++)
   {
      if (s_policies.get(i)->getId() == id)
         return i;
   }
   return -1;
}

/**
 * Check if any other policy has the same name (case-insensitive). Caller must hold lock.
 */
static bool IsPolicyNameTaken(const RetentionPolicy *policy)
{
   for(int i = 0; i < s_policies.size(); i++)
   {
      const RetentionPolicy *p = s_policies.get(i);
      if ((p->getId() != policy->getId()) && !wcsicmp(p->getName(), policy->getName()))
         return true;
   }
   return false;
}

/**
 * Re-read retention values of all DCIs using given policy. DCIs of deleted policy are moved to default policy and saved.
 */
static void ApplyRetentionPolicyChange(uint32_t policyId)
{
   unique_ptr<SharedObjectArray<NetObj>> owners = g_idxObjectById.getObjects(
      [] (NetObj *object) -> bool { return object->isDataCollectionTarget() || (object->getObjectClass() == OBJECT_TEMPLATE); });
   int updated = 0, moved = 0;
   for(int i = 0; i < owners->size(); i++)
   {
      DataCollectionOwner *owner = static_cast<DataCollectionOwner*>(owners->get(i));
      SharedObjectArray<DCObject> dcObjects = owner->getDCObjectsByFilter(
         [policyId] (DCObject *dco) -> bool { return dco->getRetentionPolicyId() == policyId; });
      bool ownerModified = false;
      for(int j = 0; j < dcObjects.size(); j++)
      {
         DCObject *dco = dcObjects.get(j);
         if (dco->reapplyRetentionPolicy(policyId))
         {
            NotifyClientsOnDCIUpdate(*owner, dco);
            ownerModified = true;
            moved++;
         }
         updated++;
      }
      if (ownerModified)
         owner->markAsModified(MODIFY_DATA_COLLECTION);
   }
   nxlog_debug_tag(DEBUG_TAG, 4, L"Retention policy [%u] applied to %d data collection objects (%d moved to default policy)", policyId, updated, moved);
}

/**
 * Create (policy ID 0) or modify retention policy. ID of created or modified policy is returned in policyId. Audit log
 * is written only when session is given.
 */
uint32_t ModifyRetentionPolicy(const RetentionPolicy& policy, uint32_t *policyId, GenericClientSession *session)
{
   if (policy.getName()[0] == 0)
      return RCC_INVALID_OBJECT_NAME;
   if ((policy.getRetentionTime() < 1) || (policy.getHourlyRetention() < 1) || (policy.getDailyRetention() < 1))
      return RCC_INVALID_ARGUMENT;

   RetentionPolicy *newPolicy = new RetentionPolicy(policy);
   json_t *oldValue = nullptr;
   bool rawRetentionChanged = false;
   bool aggregateRetentionChanged = false;

   s_policyLock.writeLock();

   int index = -1;
   uint32_t rcc = RCC_SUCCESS;
   if (newPolicy->getId() != 0)
   {
      index = FindPolicyIndex(newPolicy->getId());
      if (index != -1)
      {
         RetentionPolicy *oldPolicy = s_policies.get(index);
         if ((oldPolicy->getId() == DEFAULT_RETENTION_POLICY_ID) && wcscmp(oldPolicy->getName(), newPolicy->getName()))
            rcc = RCC_INVALID_ARGUMENT;
         oldValue = oldPolicy->toJson();
         rawRetentionChanged = (oldPolicy->getRetentionTime() != newPolicy->getRetentionTime());
         aggregateRetentionChanged = (oldPolicy->getHourlyRetention() != newPolicy->getHourlyRetention()) ||
                  (oldPolicy->getDailyRetention() != newPolicy->getDailyRetention());
      }
      else
      {
         rcc = RCC_INVALID_RETENTION_POLICY_ID;
      }
   }

   if ((rcc == RCC_SUCCESS) && IsPolicyNameTaken(newPolicy))
      rcc = RCC_NAME_ALEARDY_EXISTS;

   if (rcc == RCC_SUCCESS)
   {
      if (index == -1)
         newPolicy->setId(CreateUniqueId(IDG_RETENTION_POLICY));
      if (newPolicy->saveToDatabase())
      {
         if (session != nullptr)
         {
            json_t *newValue = newPolicy->toJson();
            session->writeAuditLogWithValues(AUDIT_SYSCFG, true, 0, oldValue, newValue, L"DCI retention policy \"%s\" [%u] %s",
                     newPolicy->getName(), newPolicy->getId(), (index == -1) ? L"created" : L"modified");
            json_decref(newValue);
         }
         nxlog_debug_tag(DEBUG_TAG, 4, L"DCI retention policy \"%s\" [%u] %s (raw=%d hourly=%d daily=%d)", newPolicy->getName(), newPolicy->getId(),
                  (index == -1) ? L"created" : L"modified", newPolicy->getRetentionTime(), newPolicy->getHourlyRetention(), newPolicy->getDailyRetention());
         *policyId = newPolicy->getId();
         if (index == -1)
            s_policies.add(newPolicy);
         else
            s_policies.set(index, newPolicy);
      }
      else
      {
         rcc = RCC_DB_FAILURE;
      }
   }

   s_policyLock.unlock();
   json_decref(oldValue);

   if (rcc != RCC_SUCCESS)
   {
      delete newPolicy;
      return rcc;
   }

   NotifyClientSessions(NX_NOTIFY_DCI_RETENTION_POLICY_CHANGED, *policyId);
   if (rawRetentionChanged)
      ApplyRetentionPolicyChange(*policyId);
   if (aggregateRetentionChanged && (*policyId == DEFAULT_RETENTION_POLICY_ID))
      ThreadPoolExecute(g_mainThreadPool, UpdateTSDBAggregateRetention);
   return RCC_SUCCESS;
}

/**
 * Delete retention policy. Built-in default policy cannot be deleted. Audit log is written only when session is given.
 */
uint32_t DeleteRetentionPolicy(uint32_t id, GenericClientSession *session)
{
   if (id == DEFAULT_RETENTION_POLICY_ID)
      return RCC_INVALID_ARGUMENT;

   s_policyLock.writeLock();
   int index = FindPolicyIndex(id);
   if (index == -1)
   {
      s_policyLock.unlock();
      return RCC_INVALID_RETENTION_POLICY_ID;
   }

   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
   bool success = ExecuteQueryOnObject(hdb, id, L"DELETE FROM dci_retention_policies WHERE id=?");
   DBConnectionPoolReleaseConnection(hdb);
   if (!success)
   {
      s_policyLock.unlock();
      return RCC_DB_FAILURE;
   }

   RetentionPolicy *policy = s_policies.get(index);
   if (session != nullptr)
   {
      json_t *oldValue = policy->toJson();
      session->writeAuditLogWithValues(AUDIT_SYSCFG, true, 0, oldValue, nullptr, L"DCI retention policy \"%s\" [%u] deleted", policy->getName(), id);
      json_decref(oldValue);
   }
   nxlog_debug_tag(DEBUG_TAG, 4, L"DCI retention policy \"%s\" [%u] deleted", policy->getName(), id);
   s_policies.remove(index);
   s_policyLock.unlock();

   NotifyClientSessions(NX_NOTIFY_DCI_RETENTION_POLICY_DELETED, id);
   ApplyRetentionPolicyChange(id);
   return RCC_SUCCESS;
}

/**
 * Fill NXCP message with list of all retention policies
 */
void FillRetentionPolicyListMessage(NXCPMessage *msg)
{
   s_policyLock.readLock();
   msg->setField(VID_NUM_ELEMENTS, s_policies.size());
   uint32_t fieldId = VID_ELEMENT_LIST_BASE;
   for(int i = 0; i < s_policies.size(); i++, fieldId += 10)
      s_policies.get(i)->fillMessage(msg, fieldId);
   s_policyLock.unlock();
}

/**
 * Get all retention policies as JSON array
 */
json_t *GetRetentionPoliciesAsJson()
{
   json_t *output = json_array();
   s_policyLock.readLock();
   for(int i = 0; i < s_policies.size(); i++)
      json_array_append_new(output, s_policies.get(i)->toJson());
   s_policyLock.unlock();
   return output;
}

/**
 * Get copy of retention policy with given ID. Returns nullptr if policy does not exist.
 */
unique_ptr<RetentionPolicy> FindRetentionPolicyById(uint32_t id)
{
   s_policyLock.readLock();
   int index = FindPolicyIndex(id);
   unique_ptr<RetentionPolicy> policy = (index != -1) ? make_unique<RetentionPolicy>(*s_policies.get(index)) : unique_ptr<RetentionPolicy>();
   s_policyLock.unlock();
   return policy;
}

/**
 * Check if retention policy with given ID exists
 */
bool IsRetentionPolicyExist(uint32_t id)
{
   s_policyLock.readLock();
   bool found = (FindPolicyIndex(id) != -1);
   s_policyLock.unlock();
   return found;
}

/**
 * Get retention value (in days) of policy with given ID. Returns 0 if policy does not exist.
 */
int32_t GetRetentionPolicyValue(uint32_t id, RetentionPolicyValue value)
{
   int32_t days = 0;
   s_policyLock.readLock();
   int index = FindPolicyIndex(id);
   if (index != -1)
   {
      RetentionPolicy *policy = s_policies.get(index);
      switch(value)
      {
         case RetentionPolicyValue::RAW_DATA:
            days = policy->getRetentionTime();
            break;
         case RetentionPolicyValue::HOURLY_AGGREGATES:
            days = policy->getHourlyRetention();
            break;
         case RetentionPolicyValue::DAILY_AGGREGATES:
            days = policy->getDailyRetention();
            break;
      }
   }
   s_policyLock.unlock();
   return days;
}

/**
 * Find retention policy by name (case-insensitive). Returns 0 if policy does not exist.
 */
uint32_t FindRetentionPolicyByName(const wchar_t *name)
{
   uint32_t id = 0;
   s_policyLock.readLock();
   for(int i = 0; i < s_policies.size(); i++)
   {
      RetentionPolicy *policy = s_policies.get(i);
      if (!wcsicmp(policy->getName(), name))
      {
         id = policy->getId();
         break;
      }
   }
   s_policyLock.unlock();
   return id;
}

/**
 * Import retention policy from JSON. Existing policy with same name (case-insensitive) is updated only if overwrite is true.
 */
bool ImportRetentionPolicy(json_t *config, bool overwrite, ImportContext *context)
{
   RetentionPolicy policy;
   if (!policy.updateFromJson(config))
   {
      context->log(NXLOG_ERROR, L"ImportRetentionPolicy()", L"Invalid retention policy record");
      return false;
   }
   uint32_t existingId = FindRetentionPolicyByName(policy.getName());
   if (existingId != 0)
   {
      if (!overwrite)
      {
         context->log(NXLOG_INFO, L"ImportRetentionPolicy()", L"Retention policy \"%s\" already exists (skipping)", policy.getName());
         return true;
      }
      unique_ptr<RetentionPolicy> existing = FindRetentionPolicyById(existingId);
      if (existing != nullptr)
      {
         policy.setId(existingId);
         policy.setName(existing->getName());
      }
   }

   uint32_t policyId;
   uint32_t rcc = ModifyRetentionPolicy(policy, &policyId, nullptr);
   if (rcc != RCC_SUCCESS)
   {
      context->log(NXLOG_ERROR, L"ImportRetentionPolicy()", L"Cannot import retention policy \"%s\" (error %u)", policy.getName(), rcc);
      return false;
   }
   context->log(NXLOG_INFO, L"ImportRetentionPolicy()", L"Retention policy \"%s\" %s", policy.getName(), (existingId != 0) ? L"updated" : L"imported");
   return true;
}
