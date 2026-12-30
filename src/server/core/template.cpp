/*
** NetXMS - Network Management System
** Copyright (C) 2003-2026 Victor Kirhenshtein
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
** File: template.cpp
**
**/

#include "nxcore.h"

/**
 * Post-load hook
 */
void TemplateGroup::postLoad()
{
   super::postLoad();
   m_status = STATUS_NORMAL;
}

/**
 * Redefined status calculation for template group
 */
void TemplateGroup::calculateCompoundStatus(bool forcedRecalc)
{
   m_status = STATUS_NORMAL;
}

/**
 * Called by client session handler to check if threshold summary should be shown for this object.
 */
bool TemplateGroup::showThresholdSummary() const
{
   return false;
}

/**
 * Create policy object of correct class based on type ID
 */
static GenericAgentPolicy *CreatePolicy(uuid guid, const TCHAR *type, UINT32 ownerId)
{
   if (!_tcsicmp(type, _T("FileDelivery")))
      return new FileDeliveryPolicy(guid, ownerId);
   if (!_tcsicmp(type, _T("LogParserConfig")))
      return new LogParserPolicy(guid, ownerId);
   return new GenericAgentPolicy(guid, type, ownerId);
}

/**
 * Create policy object of correct class based on type ID
 */
static GenericAgentPolicy *CreatePolicy(const TCHAR *name, const TCHAR *type, UINT32 ownerId)
{
   if (!_tcsicmp(type, _T("FileDelivery")))
      return new FileDeliveryPolicy(name, ownerId);
   if (!_tcsicmp(type, _T("LogParserConfig")))
      return new LogParserPolicy(name, ownerId);
   return new GenericAgentPolicy(name, type, ownerId);
}

/**
 * Default constructor
 */
Template::Template() : super(), AutoBindTarget(this), Pollable(this, Pollable::AUTOBIND), VersionableObject(this), m_removeDCIOnDelete(-1)
{
}

/**
 * Create new template
 */
Template::Template(const TCHAR *name, const uuid& guid) : super(name, guid), AutoBindTarget(this), Pollable(this, Pollable::AUTOBIND), VersionableObject(this), m_removeDCIOnDelete(-1)
{
}

/**
 * Destructor
 */
Template::~Template()
{
}

/**
 * Redefined status calculation for template
 */
void Template::calculateCompoundStatus(bool forcedRecalc)
{
   m_status = STATUS_NORMAL;
}

/**
 * Save template object to database
 */
bool Template::saveToDatabase(DB_HANDLE hdb)
{
   bool success = super::saveToDatabase(hdb);
   if (success && (m_saveFlags & MODIFY_OTHER))
   {
      if (IsDatabaseRecordExist(hdb, _T("templates"), _T("id"), m_id))
      {
         DB_STATEMENT hStmt = DBPrepare(hdb, _T("UPDATE templates SET exclusion_group=? WHERE id=?"));
         if (hStmt != nullptr)
         {
            DBBind(hStmt, 1, DB_SQLTYPE_VARCHAR, m_exclusionGroup, DB_BIND_STATIC);
            DBBind(hStmt, 2, DB_SQLTYPE_INTEGER, m_id);
            success = DBExecute(hStmt);
            DBFreeStatement(hStmt);
         }
      }
      else
      {
         DB_STATEMENT hStmt = DBPrepare(hdb, _T("INSERT INTO templates (id,exclusion_group) VALUES (?,?)"));
         if (hStmt != nullptr)
         {
            DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, m_id);
            DBBind(hStmt, 2, DB_SQLTYPE_VARCHAR, m_exclusionGroup, DB_BIND_STATIC);
            success = DBExecute(hStmt);
            DBFreeStatement(hStmt);
         }
      }
   }

   if (success && (m_saveFlags & MODIFY_RELATIONS))
   {
      // Update members list
      success = executeQueryOnObject(hdb, _T("DELETE FROM dct_node_map WHERE template_id=?"));
      readLockChildList();
      if (success && !getChildList().isEmpty())
      {
         DB_STATEMENT hStmt = DBPrepare(hdb, _T("INSERT INTO dct_node_map (template_id,node_id) VALUES (?,?)"), getChildList().size() > 1);
         if (hStmt != nullptr)
         {
            DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, m_id);
            for(int i = 0; success && (i < getChildList().size()); i++)
            {
               DBBind(hStmt, 2, DB_SQLTYPE_INTEGER, getChildList().get(i)->getId());
               success = DBExecute(hStmt);
            }
            DBFreeStatement(hStmt);
         }
         else
         {
            success = false;
         }
      }
      unlockChildList();
   }

   if (success && (m_saveFlags & MODIFY_OTHER))
      success = AutoBindTarget::saveToDatabase(hdb);
   if (success && (m_saveFlags & MODIFY_OTHER))
      success = VersionableObject::saveToDatabase(hdb);

   if (success && (m_saveFlags & MODIFY_POLICY))
   {
      lockProperties();

      for(int i = 0; (i < m_deletedPolicyList.size()) && success; i++)
         success = m_deletedPolicyList.get(i)->deleteFromDatabase(hdb);

      if (success)
         m_deletedPolicyList.clear();

      for (int i = 0; i < m_policyList.size() && success; i++)
      {
         GenericAgentPolicy *object = m_policyList.get(i);
         success = object->saveToDatabase(hdb);
      }

      unlockProperties();
   }

   return success;
}

/**
 * Delete template object from database
 */
bool Template::deleteFromDatabase(DB_HANDLE hdb)
{
   bool success = super::deleteFromDatabase(hdb);
   if (success)
      success = executeQueryOnObject(hdb, _T("DELETE FROM templates WHERE id=?"));
   if (success)
      success = executeQueryOnObject(hdb, _T("DELETE FROM dct_node_map WHERE template_id=?"));
   if (success)
      success = AutoBindTarget::deleteFromDatabase(hdb);
   if (success)
      success = VersionableObject::deleteFromDatabase(hdb);
   for (int i = 0; i < m_policyList.size() && success; i++)
   {
      GenericAgentPolicy *object = m_policyList.get(i);
      success = object->deleteFromDatabase(hdb);
   }
   for (int i = 0; i < m_deletedPolicyList.size() && success; i++)
   {
      GenericAgentPolicy *object = m_deletedPolicyList.get(i);
      success = object->deleteFromDatabase(hdb);
   }
   return success;
}

/**
 * Load template object from database
 */
bool Template::loadFromDatabase(DB_HANDLE hdb, uint32_t id, DB_STATEMENT *preparedStatements)
{
   bool success = super::loadFromDatabase(hdb, id, preparedStatements);

   if (success)
      success = AutoBindTarget::loadFromDatabase(hdb, id);

   if (success)
      success = Pollable::loadFromDatabase(hdb, id);

   if (success)
      success = VersionableObject::loadFromDatabase(hdb, id);

   if (success)
   {
      DB_STATEMENT hStmt = DBPrepare(hdb, _T("SELECT exclusion_group FROM templates WHERE id=?"));
      if (hStmt != nullptr)
      {
         DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, id);
         DB_RESULT hResult = DBSelectPrepared(hStmt);
         if (hResult != nullptr)
         {
            if (DBGetNumRows(hResult) > 0)
               m_exclusionGroup = DBGetFieldAsSharedString(hResult, 0, 0);
            DBFreeResult(hResult);
         }
         else
         {
            success = false;
         }
         DBFreeStatement(hStmt);
      }
      else
      {
         success = false;
      }
   }

   if (success)
   {
      DB_STATEMENT hStmt = DBPrepare(hdb, _T("SELECT guid,policy_type FROM ap_common WHERE owner_id=?"));
      if (hStmt != nullptr)
      {
         DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, m_id);
         DB_RESULT hResult = DBSelectPrepared(hStmt);
         if (hResult != nullptr)
         {
            int count = DBGetNumRows(hResult);
            for(int i = 0; i < count && success; i++)
            {
               TCHAR type[32];
               uuid guid = DBGetFieldGUID(hResult, i, 0);
               DBGetField(hResult, i, 1, type, 32);
               GenericAgentPolicy *curr = CreatePolicy(guid, type, m_id);
               success = curr->loadFromDatabase(hdb);
               m_policyList.add(curr);
            }
            DBFreeResult(hResult);
         }
         else
         {
            success = false;
         }
         DBFreeStatement(hStmt);
      }
      else
      {
         success = false;
      }
   }

   // Load related nodes list
   if (!m_isDeleted)
   {
      TCHAR szQuery[256];
      _sntprintf(szQuery, sizeof(szQuery) / sizeof(TCHAR), _T("SELECT node_id FROM dct_node_map WHERE template_id=%d"), m_id);
      DB_RESULT hResult = DBSelect(hdb, szQuery);
      if (hResult != nullptr)
      {
         int count = DBGetNumRows(hResult);
         for(int i = 0; i < count; i++)
         {
            uint32_t objectId = DBGetFieldULong(hResult, i, 0);
            shared_ptr<NetObj> object = FindObjectById(objectId);
            if (object != nullptr)
            {
               if (object->isDataCollectionTarget())
               {
                  linkObjects(self(), object);
               }
               else
               {
                  nxlog_write(NXLOG_ERROR,
                           _T("Inconsistent database: template object %s [%u] has reference to object %s [%u] which is not data collection target"),
                           m_name, m_id, object->getName(), object->getId());
               }
            }
            else
            {
               nxlog_write(NXLOG_ERROR, _T("Inconsistent database: template object %s [%u] has reference to non-existent object [%u]"),
                        m_name, m_id, objectId);
            }
         }
         DBFreeResult(hResult);
      }
   }

   return success;
}

/**
 * Create template JSON export record. Problems that prevent export of template parts are added to errors.
 */
void Template::createExportRecord(json_t *array, StringList *errors)
{
   json_t *templateObj = json_object();
   
   json_object_set_new(templateObj, "id", json_integer(m_id));
   json_object_set_new(templateObj, "guid", json_string_t(m_guid.toString()));
   json_object_set_new(templateObj, "name", json_string_t(m_name));
   json_object_set_new(templateObj, "comments", json_string_t(m_comments));
   json_object_set_new(templateObj, "exclusionGroup", json_string_t(m_exclusionGroup));

   // Path in groups
   json_t *pathArray = json_array();
   StringList path;
   unique_ptr<SharedObjectArray<NetObj>> list = getParents(OBJECT_TEMPLATEGROUP);
   TemplateGroup *parent = nullptr;
   while(list->size() > 0)
   {
      parent = static_cast<TemplateGroup*>(list->get(0));
      path.add(parent->getName());
      list = parent->getParents(OBJECT_TEMPLATEGROUP);
   }

   for(int i = path.size() - 1; i >= 0; i--)
   {
      json_array_append_new(pathArray, json_string_t(path.get(i)));
   }
   json_object_set_new(templateObj, "path", pathArray);

   // Data collection objects
   json_t *dataCollectionObj = json_object();
   json_t *dcisArray = json_array();
   json_t *dcTablesArray = json_array();
   
   readLockDciAccess();
   for(int i = 0; i < m_dcObjects.size(); i++)
   {
      DCObject *dcObj = m_dcObjects.get(i);
      json_t *dciObj = dcObj->createExportRecord();
      
      // Add to appropriate array based on type
      if (dcObj->getType() == DCO_TYPE_TABLE)
      {
         json_array_append_new(dcTablesArray, dciObj);
      }
      else
      {
         json_array_append_new(dcisArray, dciObj);
      }
   }
   unlockDciAccess();
   
   json_object_set_new(dataCollectionObj, "dcis", dcisArray);
   json_object_set_new(dataCollectionObj, "dcTables", dcTablesArray);
   json_object_set_new(templateObj, "dataCollection", dataCollectionObj);

   // Agent policies
   json_t *agentPoliciesArray = json_array();
   lockProperties();
   for (int i = 0; i < m_policyList.size(); i++)
   {
      json_t *policyObj = m_policyList.get(i)->createExportRecord(errors);
      if (policyObj != nullptr)
      {
         json_object_set_new(policyObj, "id", json_integer(i + 1));
         json_array_append_new(agentPoliciesArray, policyObj);
      }
   }
   unlockProperties();
   json_object_set_new(templateObj, "agentPolicies", agentPoliciesArray);

   // Auto bind configuration
   json_t *autoBindConfig = AutoBindTarget::createExportRecord();
   if (json_object_size(autoBindConfig) > 0)
   {
      json_object_set_new(templateObj, "autoBind", autoBindConfig);
   }
   else
   {
      json_decref(autoBindConfig);  // Free unused empty object
   }
   
   json_array_append_new(array, templateObj);
}

/**
 * Get list of events used by DCIs and policies
 */
HashSet<uint32_t> *Template::getRelatedEventsList() const
{
   HashSet<uint32_t> *eventList = super::getRelatedEventsList();

   lockProperties();
   for (int i = 0; i < m_policyList.size(); i++)
   {
      m_policyList.get(i)->getEventList(eventList);
   }
   unlockProperties();

   return eventList;
}

/**
 * Apply template to data collection target
 */
bool Template::applyToTarget(const shared_ptr<DataCollectionTarget>& target)
{
   // Print in log that policies will be installed
   nxlog_debug_tag(DEBUG_TAG_DC_TEMPLATES, 4, _T("Apply %d policy items from template \"%s\" to target \"%s\""),
         m_policyList.size(), m_name, target->getName());

   if (target->getObjectClass() == OBJECT_NODE)
   {
      forceDeployPolicies(static_pointer_cast<Node>(target));
   }
   else if (target->getObjectClass() == OBJECT_CLUSTER)
   {
      unique_ptr<SharedObjectArray<NetObj>> clusterNodes = target->getChildren(OBJECT_NODE);
      for (int i = 0; i < clusterNodes->size(); i++)
         forceDeployPolicies(static_pointer_cast<Node>(clusterNodes->getShared(i)));
   }

   return super::applyToTarget(target);
}

/**
 * Initiate forced policy installation
 */
void Template::forceDeployPolicies(const shared_ptr<Node>& target)
{
   wchar_t key[64] = L"AgentPolicyDeployment_";
   IntegerToString(target->getId(), &key[22], 42);

   lockProperties();
   for (int i = 0; i < m_policyList.size(); i++)
   {
      const shared_ptr<GenericAgentPolicy>& policy = m_policyList.getShared(i);
      shared_ptr<AgentPolicyDeploymentData> data = make_shared<AgentPolicyDeploymentData>(target, target->isNewPolicyTypeFormatSupported());
      data->forceInstall = true;
      _sntprintf(data->debugId, 256, _T("%s [%u] from %s/%s"), target->getName(), target->getId(), getName(), policy->getName());
      ThreadPoolExecuteSerialized(g_mainThreadPool, key, policy, &GenericAgentPolicy::deploy, data);
   }
   setModified(MODIFY_POLICY, false);
   unlockProperties();
}

/**
 * Unlock data collection items list
 */
void Template::applyDCIChanges(bool forcedChange)
{
   lockProperties();
   if (m_dciListModified || forcedChange)
   {
      updateVersion();
      setModified(MODIFY_OTHER);
   }
   unlockProperties();
   super::applyDCIChanges(forcedChange);
}

/**
 * Create NXCP message with object's data
 */
void Template::fillMessageLocked(NXCPMessage *msg, uint32_t userId)
{
   super::fillMessageLocked(msg, userId);
   VersionableObject::fillMessage(msg);
   msg->setField(VID_POLICY_COUNT, m_policyList.size());
   msg->setField(VID_EXCLUSION_GROUP, m_exclusionGroup);
}

/**
 * Create NXCP message with object's data
 */
void Template::fillMessageUnlocked(NXCPMessage *msg, uint32_t userId)
{
   super::fillMessageUnlocked(msg, userId);
   AutoBindTarget::fillMessage(msg);
}

/**
 * Modify template object from NXCP message
 */
uint32_t Template::modifyFromMessageInternal(const NXCPMessage& msg, ClientSession *session)
{
   AutoBindTarget::modifyFromMessage(msg);
   if (msg.isFieldExist(VID_EXCLUSION_GROUP))
      m_exclusionGroup = msg.getFieldAsSharedString(VID_EXCLUSION_GROUP);
   return super::modifyFromMessageInternal(msg, session);
}

/**
 * Update object from imported configuration
 */
void Template::updateFromImport(ConfigEntry *config, ImportContext *context, bool nxslV5)
{
   super::updateFromImport(config, context, nxslV5);

   // Templates exported by older server version will have auto bind flags in separate field
   // In that case, bit 0 in flags will be set to 1
   uint32_t flags = config->getSubEntryValueAsUInt(_T("flags"), 0, 0);
   AutoBindTarget::updateFromImport(*config, (flags & 1) != 0, nxslV5);

   VersionableObject::updateFromImport(config);

   lockProperties();

   m_exclusionGroup = config->getSubEntryValue(_T("exclusionGroup"), 0, _T(""));

   m_policyList.clear();
   ConfigEntry *policyRoot = config->findEntry(_T("agentPolicies"));
   if (policyRoot != nullptr)
   {
      unique_ptr<ObjectArray<ConfigEntry>> policies = policyRoot->getSubEntries(_T("agentPolicy#*"));
      for(int i = 0; i < policies->size(); i++)
      {
         ConfigEntry *e = policies->get(i);
         uuid guid = e->getSubEntryValueAsUUID(_T("guid"));
         GenericAgentPolicy *curr = CreatePolicy(guid, e->getSubEntryValue(_T("type"), 0, _T("Unknown")), m_id);
         curr->updateFromImport(e, context);
         for (int i = 0; i < m_policyList.size(); i++)
         {
            if (m_policyList.get(i)->getGuid().equals(guid))
               break;
         }
         if (i != m_policyList.size())
            m_policyList.replace(i, curr);
         else
            m_policyList.add(curr);
      }
   }

   setModified(MODIFY_ALL);
   unlockProperties();
}

/**
 * Update object from imported JSON configuration
 */
void Template::updateFromImport(json_t *data, ImportContext *context)
{
   // Call base class implementation first for common properties (name, flags, comments, data collection)
   super::updateFromImport(data, context);
   
   // Update auto-bind configuration using AutoBindTarget's JSON method
   AutoBindTarget::updateFromImport(data);

   // Update version using VersionableObject's JSON method
   VersionableObject::updateFromImport(data);

   // Handle exclusion group
   lockProperties();
   m_exclusionGroup = json_object_get_string(data, "exclusionGroup", _T(""));
   unlockProperties();

   // Handle agent policies
   lockProperties();
   m_policyList.clear();
   json_t *policiesArray = json_object_get(data, "agentPolicies");
   if (json_is_array(policiesArray))
   {
      size_t index;
      json_t *policyJson;
      json_array_foreach(policiesArray, index, policyJson)
      {
         if (!json_is_object(policyJson))
            continue;
            
         uuid guid = json_object_get_uuid(policyJson, "guid");
         String policyType = json_object_get_string(policyJson, "type", _T("Unknown"));
         
         GenericAgentPolicy *policy = CreatePolicy(guid, policyType, m_id);
         if (policy != nullptr)
         {
            // Use JSON updateFromImport method
            policy->updateFromImport(policyJson, context);
            bool found = false;
            for (int j = 0; j < m_policyList.size(); j++)
            {
               if (m_policyList.get(j)->getGuid().equals(guid))
               {
                  m_policyList.replace(j, policy);
                  found = true;
                  break;
               }
            }
            if (!found)
               m_policyList.add(policy);
         }
      }
   }

   setModified(MODIFY_ALL);
   unlockProperties();
}

/**
 * Serialize object to JSON
 */
json_t *Template::toJson(uint32_t flags)
{
   json_t *root = super::toJson(flags);
   AutoBindTarget::toJson(root);
   VersionableObject::toJson(root);

   lockProperties();
   json_object_set_new(root, "exclusionGroup", json_string_t(m_exclusionGroup));
   unlockProperties();

   // Policy content may contain secrets (for example, agent configuration)
   if (flags & OBJECT_JSON_SENSITIVE_DATA)
      json_object_set_new(root, "agentPolicies", getPolicyListAsJson());

   return root;
}

/**
 * Called when data collection configuration changed
 */
void Template::onDataCollectionChange()
{
   queueUpdate();
}

/**
 * Prepare template for deletion
 */
void Template::prepareForDeletion()
{
   // Remove if m_removeDCIOnDelete is default or explicitly set to remove
   bool remove = (m_removeDCIOnDelete.load() != 0);

   readLockChildList();
   for(int i = 0; i < getChildList().size(); i++)
   {
      NetObj *object = getChildList().get(i);
      if (object->isDataCollectionTarget())
         queueRemoveFromTarget(object->getId(), remove);
      if (object->getObjectClass() == OBJECT_NODE)
         removeAllPolicies(static_cast<Node*>(object));
   }
   unlockChildList();
   super::prepareForDeletion();
}

/**
 * Remove all policies of this template from given node
 */
void Template::removeAllPolicies(Node *node)
{
   wchar_t key[64] = L"AgentPolicyDeployment_";
   IntegerToString(node->getId(), &key[22], 42);

   for (int i = 0; i < m_policyList.size(); i++)
   {
      GenericAgentPolicy *policy = m_policyList.get(i);
      auto data = make_shared<AgentPolicyRemovalData>(node->self(), policy->getGuid(), policy->getType(), node->isNewPolicyTypeFormatSupported());
      _sntprintf(data->debugId, 256, _T("%s [%u] from %s/%s"), node->getName(), node->getId(), getName(), policy->getName());
      ThreadPoolExecuteSerialized(g_mainThreadPool, key, RemoveAgentPolicy, data);
   }
}

/**
 * Collects information about all agent policies that are using specified event
 */
void Template::getEventReferences(uint32_t eventCode, ObjectArray<EventReference>* eventReferences) const
{
   DataCollectionOwner::getEventReferences(eventCode, eventReferences);

   lockProperties();
   for (int i = 0; i < m_policyList.size(); i++)
   {
      if (m_policyList.get(i)->isUsingEvent(eventCode))
      {
         eventReferences->add(new EventReference(
            EventReferenceType::AGENT_POLICY,
            0,
            m_policyList.get(i)->getGuid(),
            m_policyList.get(i)->getName(),
            m_id,
            m_guid,
            m_name));
      }
   }
   unlockProperties();
}

/**
 * Check policy exist
 */
bool Template::hasPolicy(const uuid& guid) const
{
   lockProperties();
   bool hasPolicy = false;
   for (int i = 0; i < m_policyList.size(); i++)
   {
      if (m_policyList.get(i)->getGuid().equals(guid))
      {
         hasPolicy = true;
         break;
      }
   }
   unlockProperties();
   return hasPolicy;
}

/**
 * Fill given NXCP message with details for specific policy
 */
bool Template::fillPolicyDetailsMessage(NXCPMessage *msg, const uuid& guid) const
{
   bool hasPolicy = false;
   lockProperties();
   for (int i = 0; i < m_policyList.size(); i++)
   {
      if(m_policyList.get(i)->getGuid().equals(guid))
      {
         m_policyList.get(i)->fillMessage(msg, VID_AGENT_POLICY_BASE);
         hasPolicy = true;
         break;
      }
   }
   unlockProperties();
   return hasPolicy;
}

/**
 * Resolve on-disk file name for a file referenced by file delivery policy.
 * Returns RCC_SUCCESS and writes "FileDelivery-<guid>" to outName if found.
 */
uint32_t Template::resolvePolicyFile(const uuid& policyGuid, const uuid& fileGuid, wchar_t *outName, size_t outNameSize) const
{
   shared_ptr<GenericAgentPolicy> policy;
   lockProperties();
   for (int i = 0; i < m_policyList.size(); i++)
   {
      if (m_policyList.get(i)->getGuid().equals(policyGuid))
      {
         policy = m_policyList.getShared(i);
         break;
      }
   }
   unlockProperties();

   if (policy == nullptr)
      return RCC_INVALID_POLICY_ID;

   if (wcscmp(policy->getType(), L"FileDelivery") != 0)
      return RCC_INVALID_POLICY_ID;

   if (!static_cast<FileDeliveryPolicy*>(policy.get())->hasFile(fileGuid))
      return RCC_INVALID_REQUEST;

   nx_swprintf(outName, outNameSize, L"FileDelivery-%s", fileGuid.toString().cstr());
   return RCC_SUCCESS;
}

/**
 * Fill NXCP message with data for all policies
 */
void Template::fillPolicyListMessage(NXCPMessage *msg) const
{
   lockProperties();
   uint32_t fieldId = VID_AGENT_POLICY_BASE;
   int count = 0;
   for (int i = 0; i < m_policyList.size(); i++)
   {
      GenericAgentPolicy *object = m_policyList.get(i);
      object->fillMessage(msg, fieldId);
      fieldId += 100;
      count++;
   }
   msg->setField(VID_POLICY_COUNT, count);
   unlockProperties();
}

/**
 * Update policy if GUID is provided and create policy if GUID is nullptr
 */
uuid Template::updatePolicyFromMessage(const NXCPMessage& request, json_t **oldValue, json_t **newValue)
{
   NXCPMessage msg(CMD_UPDATE_AGENT_POLICY, 0);
   bool updated = false;

   lockProperties();

   uuid guid;
   if (request.isFieldExist(VID_GUID))
   {
      guid = request.getFieldAsGUID(VID_GUID);
      GenericAgentPolicy *policy = nullptr;
      for (int i = 0; i < m_policyList.size(); i++)
      {
         if (m_policyList.get(i)->getGuid().equals(guid))
         {
            policy = m_policyList.get(i);
            break;
         }
      }
      if (policy != nullptr)
      {
         *oldValue = policy->toJson();
         policy->modifyFromMessage(request);
         *newValue = policy->toJson();
         policy->fillUpdateMessage(&msg);
         updated = true;
      }
      else
      {
         guid = uuid::NULL_UUID;
      }
   }
   else
   {
      TCHAR name[MAX_DB_STRING], policyType[32];
      GenericAgentPolicy *curr = CreatePolicy(request.getFieldAsString(VID_NAME, name, MAX_DB_STRING), request.getFieldAsString(VID_POLICY_TYPE, policyType, 32), m_id);
      curr->modifyFromMessage(request);
      *newValue = curr->toJson();
      m_policyList.add(curr);
      curr->fillUpdateMessage(&msg);
      guid = curr->getGuid();
      updated = true;
   }

   if (updated)
   {
      updateVersion();
      setModified(MODIFY_POLICY, false);
   }

   unlockProperties();

   if (updated)
   {
      msg.setField(VID_TEMPLATE_ID, m_id);
      NotifyClientsOnPolicyUpdate(msg, *this);
   }
   return guid;
}

/**
 * Get all policies as JSON array
 */
json_t *Template::getPolicyListAsJson() const
{
   json_t *policies = json_array();
   lockProperties();
   for (int i = 0; i < m_policyList.size(); i++)
      json_array_append_new(policies, m_policyList.get(i)->toJson());
   unlockProperties();
   return policies;
}

/**
 * Get policy with given GUID as JSON object. Returns nullptr if there is no such policy.
 */
json_t *Template::getPolicyAsJson(const uuid& guid) const
{
   json_t *policy = nullptr;
   lockProperties();
   for (int i = 0; i < m_policyList.size(); i++)
   {
      if (m_policyList.get(i)->getGuid().equals(guid))
      {
         policy = m_policyList.get(i)->toJson();
         break;
      }
   }
   unlockProperties();
   return policy;
}

/**
 * Create new policy from JSON document. Document must contain policy name and type. Returns GUID of new policy.
 */
uuid Template::createPolicyFromJSON(json_t *data)
{
   GenericAgentPolicy *policy = CreatePolicy(json_object_get_string(data, "name", L""), json_object_get_string(data, "type", L""), m_id);
   policy->modifyFromJSON(data);
   uuid guid = policy->getGuid();

   NXCPMessage msg(CMD_UPDATE_AGENT_POLICY, 0);
   lockProperties();
   m_policyList.add(policy);
   policy->fillUpdateMessage(&msg);
   updateVersion();
   setModified(MODIFY_POLICY, false);
   unlockProperties();

   msg.setField(VID_TEMPLATE_ID, m_id);
   NotifyClientsOnPolicyUpdate(msg, *this);
   return guid;
}

/**
 * Update existing policy from JSON document. Returns false if there is no policy with given GUID.
 */
bool Template::updatePolicyFromJSON(const uuid& guid, json_t *data)
{
   NXCPMessage msg(CMD_UPDATE_AGENT_POLICY, 0);
   bool found = false;

   lockProperties();
   for (int i = 0; i < m_policyList.size(); i++)
   {
      GenericAgentPolicy *policy = m_policyList.get(i);
      if (policy->getGuid().equals(guid))
      {
         policy->modifyFromJSON(data);
         policy->fillUpdateMessage(&msg);
         found = true;
         break;
      }
   }
   if (found)
   {
      updateVersion();
      setModified(MODIFY_POLICY, false);
   }
   unlockProperties();

   if (found)
   {
      msg.setField(VID_TEMPLATE_ID, m_id);
      NotifyClientsOnPolicyUpdate(msg, *this);
   }
   return found;
}

/**
 * Remove policy by uuid
 */
bool Template::removePolicy(const uuid& guid, json_t **oldValue)
{
   bool success = false;
   shared_ptr<GenericAgentPolicy> policy;

   lockProperties();
   for (int i = 0; i < m_policyList.size(); i++)
   {
      if (m_policyList.get(i)->getGuid().equals(guid))
      {
         policy = m_policyList.getShared(i);
         *oldValue = policy->toJson();
         m_deletedPolicyList.add(policy);
         m_policyList.remove(i);
         break;
      }
   }
   unlockProperties();

   if (policy != nullptr)
   {
      readLockChildList();
      for(int i = 0; i < getChildList().size(); i++)
      {
         shared_ptr<NetObj> object = getChildList().getShared(i);
         if (object->getObjectClass() == OBJECT_NODE)
         {
            auto data = make_shared<AgentPolicyRemovalData>(static_pointer_cast<Node>(object), policy->getGuid(), policy->getType(), static_cast<Node*>(object.get())->isNewPolicyTypeFormatSupported());
            _sntprintf(data->debugId, 256, _T("%s [%u] from %s/%s"), object->getName(), object->getId(), getName(), policy->getName());

            wchar_t key[64] = L"AgentPolicyDeployment_";
            IntegerToString(object->getId(), &key[22], 42);
            ThreadPoolExecuteSerialized(g_mainThreadPool, key, RemoveAgentPolicy, data);
         }
      }
      unlockChildList();

      updateVersion();

      NotifyClientsOnPolicyDelete(guid, *this);
      setModified(MODIFY_POLICY, false);

      success = true;
   }

   return success;
}


/**
 * Apply policy changes to set of nodes
 */
void Template::applyPolicyChanges(const SharedObjectArray<NetObj>& nodes)
{
   for(int i = 0; (i < nodes.size()) && !IsShutdownInProgress(); i++)
   {
      shared_ptr<Node> node = static_pointer_cast<Node>(nodes.getShared(i));
      AgentPolicyInfo *ap;
      shared_ptr<AgentConnectionEx> conn = node->getAgentConnection();
      if (conn != nullptr)
      {
         uint32_t rcc = conn->getPolicyInventory(&ap);
         if (rcc == RCC_SUCCESS)
         {
            checkPolicyDeployment(node, ap);
            delete ap;
         }
      }
   }
}

/**
 * Apply policy changes to all targets
 */
void Template::applyPolicyChanges()
{
   applyPolicyChanges(*getChildren(OBJECT_NODE));

   unique_ptr<SharedObjectArray<NetObj>> clusters = getChildren(OBJECT_CLUSTER);
   for (int i = 0; i < clusters->size(); i++)
   {
      unique_ptr<SharedObjectArray<NetObj>> clusterNodes = clusters->get(i)->getChildren(OBJECT_NODE);
      applyPolicyChanges(*clusterNodes);
   }
}

/**
 * Verify agent policy list with current policy versions
 */
void Template::forceApplyPolicyChanges()
{
   unique_ptr<SharedObjectArray<NetObj>> nodes = getChildren(OBJECT_NODE);

   unique_ptr<SharedObjectArray<NetObj>> clusters = getChildren(OBJECT_CLUSTER);
   for (int i = 0; i < clusters->size(); i++)
   {
      unique_ptr<SharedObjectArray<NetObj>> clusterNodes = clusters->get(i)->getChildren(OBJECT_NODE);
      for (int j = 0; j < clusterNodes->size(); j++)
         nodes->add(clusterNodes->getShared(j));
   }

   if (!nodes->isEmpty() && !IsShutdownInProgress())
   {
      lockProperties();
      for(int i = 0; i < nodes->size(); i++)
      {
         const shared_ptr<Node> node = static_pointer_cast<Node>(nodes->getShared(i));
         for (int i = 0; i < m_policyList.size(); i++)
         {
            const shared_ptr<GenericAgentPolicy>& policy = m_policyList.getShared(i);
            auto data = make_shared<AgentPolicyDeploymentData>(node, node->isNewPolicyTypeFormatSupported());
            data->forceInstall = true;
            _sntprintf(data->debugId, 256, _T("%s [%u] from %s/%s"), node->getName(), node->getId(), getName(), policy->getName());

            wchar_t key[64] = L"AgentPolicyDeployment_";
            IntegerToString(node->getId(), &key[22], 42);
            ThreadPoolExecuteSerialized(g_mainThreadPool, key, policy, &GenericAgentPolicy::deploy, data);
         }
      }
      unlockProperties();
   }
}

/**
 * Check agent policy deployment for exact template
 */
void Template::checkPolicyDeployment(const shared_ptr<Node>& node, AgentPolicyInfo *ap)
{
   if (IsShutdownInProgress() || (node->getAgentConnection() == nullptr))
      return;

   wchar_t key[64] = L"AgentPolicyDeployment_";
   IntegerToString(node->getId(), &key[22], 42);

   lockProperties();
   for (int i = 0; i < m_policyList.size(); i++)
   {
      const shared_ptr<GenericAgentPolicy>& policy = m_policyList.getShared(i);
      auto data = make_shared<AgentPolicyDeploymentData>(node, node->isNewPolicyTypeFormatSupported());

      int j;
      for(j = 0; j < ap->size(); j++)
      {
         if (ap->getGuid(j).equals(policy->getGuid()))
         {
            if (ap->getHash(j) != nullptr)
               memcpy(data->currHash, ap->getHash(j), MD5_DIGEST_SIZE);
            else
               memset(data->currHash, 0, MD5_DIGEST_SIZE);
            data->currVersion = ap->getVersion(j);
            break;
         }
      }

      node->sendPollerMsg(_T("      Scheduling deployment policy %s from template %s"), policy->getName(), m_name);
      _sntprintf(data->debugId, 256, _T("%s [%u] from %s/%s"), node->getName(), node->getId(), m_name, policy->getName());
      ThreadPoolExecuteSerialized(g_mainThreadPool, key, policy, &GenericAgentPolicy::deploy, data);
   }
   unlockProperties();
}

/**
 * Initiate validation of policies within this template
 */
void Template::initiatePolicyValidation()
{
   lockProperties();
   for (int i = 0; i < m_policyList.size(); i++)
   {
      ThreadPoolExecute(g_mainThreadPool, m_policyList.getShared(i), &GenericAgentPolicy::validate);
   }
   unlockProperties();
}

/**
 * Create NXSL object for this object
 */
NXSL_Value *Template::createNXSLObject(NXSL_VM *vm)
{
   return vm->createValue(vm->createObject(&g_nxslTemplateClass, new shared_ptr<Template>(self())));
}

/**
 * Find template already applied to given target that belongs to same exclusion group as this template.
 * Returns nullptr if this template does not belong to any exclusion group or there is no conflict.
 */
shared_ptr<Template> Template::findExclusionGroupConflict(const NetObj& target) const
{
   SharedString exclusionGroup = getExclusionGroup();
   if (exclusionGroup.isEmpty())
      return shared_ptr<Template>();

   unique_ptr<SharedObjectArray<NetObj>> parents = target.getParents(OBJECT_TEMPLATE);
   for(int i = 0; i < parents->size(); i++)
   {
      Template *t = static_cast<Template*>(parents->get(i));
      if ((t->getId() != m_id) && t->getExclusionGroup().str().equals(exclusionGroup.str()))
         return static_pointer_cast<Template>(parents->getShared(i));
   }
   return shared_ptr<Template>();
}

/**
 * Perform automatic object binding
 */
void Template::autobindPoll(PollerInfo *poller, PollOutputWriter *output)
{
   poller->setStatus(_T("wait for lock"));
   pollerLock(autobind, output);

   if (IsShutdownInProgress())
   {
      pollerUnlock();
      return;
   }

   nxlog_debug_tag(DEBUG_TAG_AUTOBIND_POLL, 5, _T("Starting autobind poll of template %s [%u]"), m_name, m_id);
   poller->setStatus(_T("checking objects"));

   if (!isAutoBindEnabled())
   {
      sendPollerMsg(_T("Automatic object binding is disabled"));
      nxlog_debug_tag(DEBUG_TAG_AUTOBIND_POLL, 5, _T("Finished autobind poll of template %s [%u])"), m_name, m_id);
      pollerUnlock();
      return;
   }

   NXSL_VM *cachedFilterVM = nullptr;
   unique_ptr<SharedObjectArray<NetObj>> objects = getObjectsForAutoBind(_T("TemplateAutoApply"));
   for (int i = 0; i < objects->size(); i++)
   {
      shared_ptr<NetObj> object = objects->getShared(i);
      if (object->isDeleteInitiated())
         continue;

      AutoBindDecision decision = isApplicable(&cachedFilterVM, object, this);
      if ((decision == AutoBindDecision_Ignore) || ((decision == AutoBindDecision_Unbind) && !isAutoUnbindEnabled()))
         continue;   // Decision cannot affect checks

      if (decision == AutoBindDecision_Bind)
      {
         TCHAR key[64];
         _sntprintf(key, 64, _T("Delete.Template.%u.NetObj.%u"), m_id, object->getId());
         if (DeleteScheduledTasksByKey(key) > 0)
         {
            sendPollerMsg(_T("   Pending removal from \"%s\" cancelled"), object->getName());
            nxlog_debug_tag(DEBUG_TAG_AUTOBIND_POLL, 4, _T("Template::autobindPoll(): pending removal of template \"%s\" [%u] from object \"%s\" [%u] cancelled"),
                  m_name, m_id, object->getName(), object->getId());
         }

         if (!isDirectChild(object->getId()))
         {
            // Check exclusion group - existing template wins during auto-apply
            shared_ptr<Template> conflictingTemplate = findExclusionGroupConflict(*object);
            if (conflictingTemplate != nullptr)
            {
               SharedString exclusionGroup = getExclusionGroup();
               sendPollerMsg(_T("   Skipping \"%s\" - template \"%s\" from the same exclusion group \"%s\" already applied"), object->getName(), conflictingTemplate->getName(), exclusionGroup.cstr());
               nxlog_debug_tag(DEBUG_TAG_AUTOBIND_POLL, 4, _T("Template::autobindPoll(): skipping binding of template \"%s\" [%u] to object \"%s\" [%u] - template \"%s\" [%u] from exclusion group \"%s\" already applied"),
                     m_name, m_id, object->getName(), object->getId(), conflictingTemplate->getName(), conflictingTemplate->getId(), exclusionGroup.cstr());
               continue;
            }

            sendPollerMsg(_T("   Applying to \"%s\""), object->getName());
            nxlog_debug_tag(DEBUG_TAG_AUTOBIND_POLL, 4, _T("Template::autobindPoll(): binding object \"%s\" [%u] to template \"%s\" [%u]"), object->getName(), object->getId(), m_name, m_id);
            if (!applyToTarget(static_pointer_cast<DataCollectionTarget>(object)))
               continue;
            EventBuilder(EVENT_TEMPLATE_AUTOAPPLY, GetServerEventSourceId())
               .param(_T("nodeId"), object->getId(), EventBuilder::OBJECT_ID_FORMAT)
               .param(_T("nodeName"), object->getName())
               .param(_T("templateId"), m_id, EventBuilder::OBJECT_ID_FORMAT)
               .param(_T("templateName"), m_name)
               .post();
         }
      }
      else if ((decision == AutoBindDecision_Unbind) && isDirectChild(object->getId()))
      {
         static_cast<DataCollectionTarget&>(*object).scheduleTemplateRemoval(this, this);
      }
   }
   delete cachedFilterVM;

   pollerUnlock();
   nxlog_debug_tag(DEBUG_TAG_AUTOBIND_POLL, 5, _T("Finished autobind poll of template \"%s\" [%u])"), m_name, m_id);
}
