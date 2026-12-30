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
** File: cluster.cpp
**
**/

#include "nxcore.h"

#define DEBUG_TAG_CONF_POLL         _T("poll.conf")
#define DEBUG_TAG_STATUS_POLL       _T("poll.status")

/**
 * Cluster class default constructor
 */
Cluster::Cluster() : super(Pollable::STATUS | Pollable::CONFIGURATION | Pollable::AUTOBIND), AutoBindTarget(this), m_syncNetworks(0, 8, Ownership::True), m_removeDCIOnDelete(-1)
{
	m_clusterType = 0;
	m_dwNumResources = 0;
	m_pResourceList = nullptr;
	m_zoneUIN = 0;
}

/**
 * Cluster class new object constructor
 */
Cluster::Cluster(const TCHAR *pszName, int32_t zoneUIN) : super(pszName, Pollable::STATUS | Pollable::CONFIGURATION | Pollable::AUTOBIND), AutoBindTarget(this), m_syncNetworks(0, 8, Ownership::True), m_removeDCIOnDelete(-1)
{
	m_clusterType = 0;
	m_dwNumResources = 0;
	m_pResourceList = nullptr;
	m_zoneUIN = zoneUIN;
}

/**
 * Destructor
 */
Cluster::~Cluster()
{
	MemFree(m_pResourceList);
}

/**
 * Get event code for object deletion event
 */
uint32_t Cluster::getDeleteEventCode() const
{
   return EVENT_CLUSTER_DELETED;
}

/**
 * Prepare cluster for deletion
 */
void Cluster::prepareForDeletion()
{
   // Remove if m_removeDCIOnDelete is default or explicitly set to remove
   bool remove = (m_removeDCIOnDelete.load() != 0);

   readLockChildList();
   for(int i = 0; i < getChildList().size(); i++)
   {
      NetObj *object = getChildList().get(i);
      if (object->isDataCollectionTarget())
         queueRemoveFromTarget(object->getId(), remove);
   }
   unlockChildList();
   super::prepareForDeletion();
}

/**
 * Create object from database data
 */
bool Cluster::loadFromDatabase(DB_HANDLE hdb, uint32_t id, DB_STATEMENT *preparedStatements)
{
	TCHAR szQuery[256];
   bool bResult = false;
	DB_RESULT hResult;
	int i, nRows;

   m_id = id;

   if (!loadCommonProperties(hdb, preparedStatements) || !super::loadFromDatabase(hdb, id, preparedStatements))
      return false;

   if (Pollable::loadFromDatabase(hdb, m_id))
   {
      if (static_cast<uint32_t>(time(nullptr) - m_configurationPollState.getLastCompleted()) < getCustomAttributeAsUInt32(_T("SysConfig:Objects.ConfigurationPollingInterval"), g_configurationPollingInterval))
         m_runtimeFlags |= ODF_CONFIGURATION_POLL_PASSED;
   }

	_sntprintf(szQuery, 256, _T("SELECT cluster_type,zone_guid FROM clusters WHERE id=%d"), (int)m_id);
	hResult = DBSelect(hdb, szQuery);
	if (hResult == nullptr)
		return false;

	m_clusterType = DBGetFieldULong(hResult, 0, 0);
	m_zoneUIN = DBGetFieldULong(hResult, 0, 1);
	DBFreeResult(hResult);

   // Load DCI and access list
   loadACLFromDB(hdb, preparedStatements);
   loadItemsFromDB(hdb, preparedStatements);
   for(i = 0; i < m_dcObjects.size(); i++)
      if (!m_dcObjects.get(i)->loadThresholdsFromDB(hdb, preparedStatements))
         return false;
   loadDCIListForCleanup(hdb);

   if (!m_isDeleted)
   {
		// Load member nodes
		_sntprintf(szQuery, sizeof(szQuery) / sizeof(TCHAR), _T("SELECT node_id FROM cluster_members WHERE cluster_id=%d"), m_id);
		hResult = DBSelect(hdb, szQuery);
		if (hResult != nullptr)
		{
			nRows = DBGetNumRows(hResult);
			for(i = 0; i < nRows; i++)
			{
				uint32_t nodeId = DBGetFieldULong(hResult, i, 0);
				shared_ptr<NetObj> node = FindObjectById(nodeId, OBJECT_NODE);
				if (node != nullptr)
				{
				   linkObjects(self(), node);
				}
				else
				{
               nxlog_write(NXLOG_ERROR, _T("Inconsistent database: cluster object %s [%u] has reference to non-existent node object [%u]"), m_name, m_id, nodeId);
					break;
				}
			}
			if (i == nRows)
				bResult = true;
			DBFreeResult(hResult);
		}

		// Load sync net list
		if (bResult)
		{
			_sntprintf(szQuery, sizeof(szQuery) / sizeof(TCHAR), _T("SELECT subnet_addr,subnet_mask FROM cluster_sync_subnets WHERE cluster_id=%d"), m_id);
			hResult = DBSelect(hdb, szQuery);
			if (hResult != nullptr)
			{
				int count = DBGetNumRows(hResult);
				for(i = 0; i < count; i++)
				{
               InetAddress *addr = new InetAddress(DBGetFieldInetAddr(hResult, i, 0));
               addr->setMaskBits(DBGetFieldLong(hResult, i, 1));
               m_syncNetworks.add(addr);
				}
				DBFreeResult(hResult);
			}
			else
			{
				bResult = false;
			}
		}

		// Load resources
		if (bResult)
		{
			_sntprintf(szQuery, sizeof(szQuery) / sizeof(TCHAR), _T("SELECT resource_id,resource_name,ip_addr,current_owner FROM cluster_resources WHERE cluster_id=%d"), m_id);
			hResult = DBSelect(hdb, szQuery);
			if (hResult != NULL)
			{
				m_dwNumResources = DBGetNumRows(hResult);
				if (m_dwNumResources > 0)
				{
					m_pResourceList = (CLUSTER_RESOURCE *)malloc(sizeof(CLUSTER_RESOURCE) * m_dwNumResources);
					for(i = 0; i < (int)m_dwNumResources; i++)
					{
						m_pResourceList[i].dwId = DBGetFieldULong(hResult, i, 0);
						DBGetField(hResult, i, 1, m_pResourceList[i].szName, MAX_DB_STRING);
						m_pResourceList[i].ipAddr = DBGetFieldInetAddr(hResult, i, 2);
						m_pResourceList[i].dwCurrOwner = DBGetFieldULong(hResult, i, 3);
					}
				}
				DBFreeResult(hResult);
			}
			else
			{
				bResult = false;
			}
		}

	   if (bResult)
	      bResult = AutoBindTarget::loadFromDatabase(hdb, m_id);
	}
   else
   {
      bResult = true;
   }

   return bResult;
}

/**
 * Called by client session handler to check if threshold summary should be shown for this object.
 */
bool Cluster::showThresholdSummary() const
{
   return true;
}

/**
 * Save object to database
 */
bool Cluster::saveToDatabase(DB_HANDLE hdb)
{
   bool success = super::saveToDatabase(hdb);

   if (success && (m_saveFlags & MODIFY_OTHER))
   {
      static const wchar_t *columns[] = { L"cluster_type", L"zone_guid", nullptr };
      DB_STATEMENT hStmt = DBPrepareMerge(hdb, L"clusters", L"id", m_id, columns);
      if (hStmt != nullptr)
      {
         DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, m_clusterType);
         DBBind(hStmt, 2, DB_SQLTYPE_INTEGER, m_zoneUIN);
         DBBind(hStmt, 3, DB_SQLTYPE_INTEGER, m_id);
         success = DBExecute(hStmt);
         DBFreeStatement(hStmt);
      }
      else
      {
         success = false;
      }
   }

   if (success && (m_saveFlags & MODIFY_RELATIONS))
   {
		// Save cluster members list
      success = executeQueryOnObject(hdb, L"DELETE FROM cluster_members WHERE cluster_id=?");
      if (success)
      {
         DB_STATEMENT hStmt = DBPrepare(hdb, L"INSERT INTO cluster_members (cluster_id,node_id) VALUES (?,?)");
         if (hStmt != nullptr)
         {
            DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, m_id);
            readLockChildList();
            for(int i = 0; (i < getChildList().size()) && success; i++)
            {
               if (getChildList().get(i)->getObjectClass() != OBJECT_NODE)
                  continue;

               DBBind(hStmt, 2, DB_SQLTYPE_INTEGER, getChildList().get(i)->getId());
               success = DBExecute(hStmt);
            }
            unlockChildList();
            DBFreeStatement(hStmt);
         }
         else
         {
            success = false;
         }
		}
   }

   if (success && (m_saveFlags & MODIFY_OTHER))
   {
		// Save sync net list
      success = executeQueryOnObject(hdb, _T("DELETE FROM cluster_sync_subnets WHERE cluster_id=?"));
      if (success && !m_syncNetworks.isEmpty())
      {
         DB_STATEMENT hStmt = DBPrepare(hdb, _T("INSERT INTO cluster_sync_subnets (cluster_id,subnet_addr,subnet_mask) VALUES (?,?,?)"), m_syncNetworks.size() > 1);
         if (hStmt != nullptr)
         {
            DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, m_id);
            lockProperties();
            for(int i = 0; (i < m_syncNetworks.size()) && success; i++)
            {
               const InetAddress *net = m_syncNetworks.get(i);
               DBBind(hStmt, 2, DB_SQLTYPE_VARCHAR, net->toString(), DB_BIND_TRANSIENT);
               DBBind(hStmt, 3, DB_SQLTYPE_INTEGER, net->getMaskBits());
               success = DBExecute(hStmt);
            }
            unlockProperties();
            DBFreeStatement(hStmt);
         }
         else
         {
            success = false;
         }
		}
   }

   if (success && (m_saveFlags & MODIFY_CLUSTER_RESOURCES))
   {
		// Save resource list
      success = executeQueryOnObject(hdb, _T("DELETE FROM cluster_resources WHERE cluster_id=?"));
      if (success)
      {
         DB_STATEMENT hStmt = DBPrepare(hdb, _T("INSERT INTO cluster_resources (cluster_id,resource_id,resource_name,ip_addr,current_owner) VALUES (?,?,?,?,?)"));
         if (hStmt != nullptr)
         {
            DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, m_id);
            lockProperties();
				for(uint32_t i = 0; (i < m_dwNumResources) && success; i++)
				{
               DBBind(hStmt, 2, DB_SQLTYPE_INTEGER, m_pResourceList[i].dwId);
		         DBBind(hStmt, 3, DB_SQLTYPE_VARCHAR, m_pResourceList[i].szName, DB_BIND_STATIC);
               DBBind(hStmt, 4, DB_SQLTYPE_VARCHAR, m_pResourceList[i].ipAddr.toString(), DB_BIND_TRANSIENT);
               DBBind(hStmt, 5, DB_SQLTYPE_INTEGER, m_pResourceList[i].dwCurrOwner);
               success = DBExecute(hStmt);
				}
				unlockProperties();
				DBFreeStatement(hStmt);
			}
			else
			{
	         success = false;
			}
		}
   }

   if (success && (m_saveFlags & MODIFY_OTHER))
      success = AutoBindTarget::saveToDatabase(hdb);

   return success;
}

/**
 * Delete object from database
 */
bool Cluster::deleteFromDatabase(DB_HANDLE hdb)
{
   bool success = super::deleteFromDatabase(hdb);
   if (success)
   {
      success = executeQueryOnObject(hdb, _T("DELETE FROM clusters WHERE id=?"));
      if (success)
         success = executeQueryOnObject(hdb, _T("DELETE FROM cluster_members WHERE cluster_id=?"));
      if (success)
         success = executeQueryOnObject(hdb, _T("DELETE FROM cluster_sync_subnets WHERE cluster_id=?"));
      if (success)
         success = executeQueryOnObject(hdb, _T("DELETE FROM cluster_resources WHERE cluster_id=?"));
      if (success)
         success = AutoBindTarget::deleteFromDatabase(hdb);
   }
   return success;
}

/**
 * Create NXCP message with object's data
 */
void Cluster::fillMessageLocked(NXCPMessage *msg, uint32_t userId)
{
	super::fillMessageLocked(msg, userId);
   msg->setField(VID_CLUSTER_TYPE, m_clusterType);
	msg->setField(VID_ZONE_UIN, m_zoneUIN);

   msg->setField(VID_NUM_SYNC_SUBNETS, (UINT32)m_syncNetworks.size());
   uint32_t fieldId = VID_SYNC_SUBNETS_BASE;
   for(int i = 0; i < m_syncNetworks.size(); i++)
      msg->setField(fieldId++, *m_syncNetworks.get(i));

   msg->setField(VID_NUM_RESOURCES, m_dwNumResources);
   fieldId = VID_RESOURCE_LIST_BASE;
	for(uint32_t i = 0; i < m_dwNumResources; i++, fieldId += 6)
	{
		msg->setField(fieldId++, m_pResourceList[i].dwId);
		msg->setField(fieldId++, m_pResourceList[i].szName);
		msg->setField(fieldId++, m_pResourceList[i].ipAddr);
		msg->setField(fieldId++, m_pResourceList[i].dwCurrOwner);
	}
}

/**
 * Create NXCP message with object's data
 */
void Cluster::fillMessageUnlocked(NXCPMessage *msg, uint32_t userId)
{
   super::fillMessageUnlocked(msg, userId);
   AutoBindTarget::fillMessage(msg);
}

/**
 * Change cluster's zone
 */
void Cluster::changeZone(uint32_t newZoneUIN)
{
   lockProperties();
   m_zoneUIN = newZoneUIN;
   setModified(MODIFY_OTHER);
   unlockProperties();

   readLockChildList();
   SharedObjectArray<NetObj> childList = SharedObjectArray<NetObj>(getChildList());
   unlockChildList();

   for(int i = 0; i < childList.size(); i++)
   {
      Node *node = static_cast<Node*>(childList.get(i));
      node->changeZone(newZoneUIN);
   }
}

/**
 * Modify object from message
 */
uint32_t Cluster::modifyFromMessageInternal(const NXCPMessage& msg, ClientSession *session)
{
   // Change cluster type
   if (msg.isFieldExist(VID_CLUSTER_TYPE))
      m_clusterType = msg.getFieldAsUInt32(VID_CLUSTER_TYPE);

   // Change sync subnets
   if (msg.isFieldExist(VID_NUM_SYNC_SUBNETS))
	{
      m_syncNetworks.clear();
      int count = msg.getFieldAsInt32(VID_NUM_SYNC_SUBNETS);
      uint32_t fieldId = VID_SYNC_SUBNETS_BASE;
      for(int i = 0; i < count; i++)
      {
         m_syncNetworks.add(new InetAddress(msg.getFieldAsInetAddress(fieldId++)));
      }
	}

   // Change resource list
   if (msg.isFieldExist(VID_NUM_RESOURCES))
	{
      uint32_t count = msg.getFieldAsUInt32(VID_NUM_RESOURCES);
		if (count > 0)
		{
			auto pList = MemAllocArray<CLUSTER_RESOURCE>(count);
			for(uint32_t i = 0, fieldId = VID_RESOURCE_LIST_BASE; i < count; i++, fieldId += 7)
			{
				pList[i].dwId = msg.getFieldAsUInt32(fieldId++);
				msg.getFieldAsString(fieldId++, pList[i].szName, MAX_DB_STRING);
				pList[i].ipAddr = msg.getFieldAsInetAddress(fieldId++);
			}

			// Update current owner information in existing resources
			for(uint32_t i = 0; i < m_dwNumResources; i++)
			{
				for(uint32_t j = 0; j < count; j++)
				{
					if (m_pResourceList[i].dwId == pList[j].dwId)
					{
						pList[j].dwCurrOwner = m_pResourceList[i].dwCurrOwner;
						break;
					}
				}
			}

			// Replace list
			MemFree(m_pResourceList);
			m_pResourceList = pList;
		}
		else
		{
			MemFreeAndNull(m_pResourceList);
		}
		m_dwNumResources = count;
	}

   AutoBindTarget::modifyFromMessage(msg);

   return super::modifyFromMessageInternal(msg, session);
}

/**
 * Check if given address is within sync network
 */
bool Cluster::isSyncAddr(const InetAddress& addr)
{
	bool bRet = false;

	lockProperties();
	for(int i = 0; i < m_syncNetworks.size(); i++)
	{
		if (m_syncNetworks.get(i)->contains(addr))
		{
			bRet = true;
			break;
		}
	}
	unlockProperties();
	return bRet;
}

/**
 * Check if given address is a resource address
 */
bool Cluster::isVirtualAddr(const InetAddress& addr)
{
	bool bRet = false;

	lockProperties();
	for(uint32_t i = 0; i < m_dwNumResources; i++)
	{
      if (m_pResourceList[i].ipAddr.equals(addr))
		{
			bRet = true;
			break;
		}
	}
	unlockProperties();
	return bRet;
}

/**
 * Configuration poll
 */
void Cluster::configurationPoll(PollerInfo *poller, PollOutputWriter *output)
{
   lockProperties();
   if (m_isDeleteInitiated || IsShutdownInProgress())
   {
      m_configurationPollState.complete(0);
      unlockProperties();
      return;
   }
   unlockProperties();

   poller->setStatus(_T("wait for lock"));
   pollerLock(configuration, output);

   if (IsShutdownInProgress())
   {
      pollerUnlock();
      return;
   }

   poller->setStatus(_T("hook"));
   executeHookScript(_T("ConfigurationPoll"));

   nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 5, _T("ClusterConfPoll(%s): applying templates"), m_name);
   if (ConfigReadBoolean(_T("Objects.Clusters.TemplateAutoApply"), false))
      applyTemplates();

   nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 5, _T("ClusterConfPoll(%s): Updating container bindings"), m_name);
   if (ConfigReadBoolean(_T("Objects.Clusters.ContainerAutoBind"), false))
      updateContainerMembership();

   sendPollerMsg(_T("Bind cluster to subnets"));
   nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 6, _T("ClusterConfPoll(%s): Bind cluster to subnets"), m_name);
   HashSet<uint32_t> parentIds;
   SharedObjectArray<NetObj> addList;
   auto children = getChildren();
   for(const auto& child : *children)
   {
      unique_ptr<SharedObjectArray<NetObj>> parents = child->getParents(OBJECT_SUBNET);
      for (shared_ptr<NetObj> parent : *parents)
      {
         parentIds.put(parent->getId());
         if (!isParent(parent->getId()))
         {
            addList.add(parent);
         }
      }
   }
   for (auto parent : addList)
   {
      linkObjects(parent, self());
      parent->calculateCompoundStatus();
      sendPollerMsg(_T("   Bind to subnet %s"), parent->getName());
      nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 4, _T("ClusterConfPoll(%s): bind cluster %d \"%s\" to subnet %d \"%s\""),
            m_name, m_id, m_name, parent->getId(), parent->getName());
   }

   unique_ptr<SharedObjectArray<NetObj>> parents = getParents(OBJECT_SUBNET);
   for(int i = 0; i < parents->size(); i++)
   {
      shared_ptr<NetObj> parent = parents->getShared(i);
      if (!parentIds.contains(parent->getId()))
      {
         unlinkObjects(parent.get(), this);
         parent->calculateCompoundStatus();
         sendPollerMsg(_T("   Unbind from subnet %s"), parent->getName());
         nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 4, _T("ClusterConfPoll(%s): unbind cluster %d \"%s\" from subnet %d \"%s\""),
               m_name, m_id, m_name, parent->getId(), parent->getName());
      }
   }

   sendPollerMsg(_T("Configuration poll finished"));
   nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 6, _T("ClusterConfPoll(%s): finished"), m_name);

   lockProperties();
   m_runtimeFlags &= ~ODF_CONFIGURATION_POLL_PENDING;
   m_runtimeFlags |= ODF_CONFIGURATION_POLL_PASSED;
   unlockProperties();

   pollerUnlock();
}

/**
 * Detection result for single cluster resource, collected during status poll
 */
struct ResourceDetectionResult
{
   uint32_t resourceId;
   InetAddress address;
   uint32_t owner;   // ID of the node that has resource address on one of its interfaces, 0 if not found
   bool ambiguous;   // true if resource address was found on multiple nodes

   ResourceDetectionResult(const CLUSTER_RESOURCE& r) : address(r.ipAddr)
   {
      resourceId = r.dwId;
      owner = 0;
      ambiguous = false;
   }

   void addOwner(uint32_t nodeId)
   {
      if (owner == 0)
         owner = nodeId;
      else if (owner != nodeId)
         ambiguous = true;
   }
};

/**
 * Status poll
 */
void Cluster::statusPoll(PollerInfo *poller, PollOutputWriter *output)
{
   lockProperties();
   if (m_isDeleteInitiated || IsShutdownInProgress())
   {
      m_statusPollState.complete(0);
      unlockProperties();
      return;
   }
   unlockProperties();

   poller->setStatus(_T("wait for lock"));
   pollerLock(status, output);

   if (IsShutdownInProgress())
   {
      pollerUnlock();
      return;
   }

   uint32_t modified = 0;

   // Create polling list
   auto children = getChildren();
   SharedObjectArray<NetObj> pollList(children->size(), 16);
   for(const auto& object : *children)
   {
      if ((object->getStatus() != STATUS_UNMANAGED) && object->isPollable() && object->getAsPollable()->isStatusPollAvailable())
      {
         object->getAsPollable()->lockForStatusPoll();
         pollList.add(object);
      }
   }

	// Perform status poll on all member nodes

   sendPollerMsg(_T("Polling member nodes"));
   nxlog_debug_tag(DEBUG_TAG_STATUS_POLL, 5, _T("ClusterStatusPoll(%s): Polling member nodes"), m_name);
	bool allDown = true;
	for(int i = 0; i < pollList.size(); i++)
	{
		NetObj *object = pollList.get(i);
		poller->setStatus(_T("child poll"));
		object->getAsPollable()->doStatusPoll(poller, output);
		if ((object->getObjectClass() == OBJECT_NODE) && !static_cast<Node*>(object)->isDown())
			allDown = false;
	}

	if (allDown)
	{
		if (!(m_state & CLSF_DOWN))
		{
		   m_state |= CLSF_DOWN;
			PostSystemEvent(EVENT_CLUSTER_DOWN, m_id);
		}
	}
	else
	{
		if (m_state & CLSF_DOWN)
		{
		   m_state &= ~CLSF_DOWN;
			PostSystemEvent(EVENT_CLUSTER_UP, m_id);
		}
	}

	// Check for cluster resource movement
	if (!allDown)
	{
      // Resource list can be changed by user while member nodes are being polled, so detection
      // works on a copy and results are matched back to the current list by resource ID and address
      lockProperties();
      StructArray<ResourceDetectionResult> detectionResults(m_dwNumResources);
      for(uint32_t i = 0; i < m_dwNumResources; i++)
         detectionResults.add(ResourceDetectionResult(m_pResourceList[i]));
      unlockProperties();

      // Phase 1: Collect which nodes currently own each resource
      // If multiple nodes report the same resource IP (transient state during failover),
      // resource is marked as ambiguous to avoid generating spurious move events.
      poller->setStatus(_T("resource poll"));
      sendPollerMsg(_T("Polling resources"));
      nxlog_debug_tag(DEBUG_TAG_STATUS_POLL, 5, _T("ClusterStatusPoll(%s): polling resources"), m_name);
      for(int i = 0; i < pollList.size(); i++)
      {
         if (pollList.get(i)->getObjectClass() != OBJECT_NODE)
            continue;

         Node *node = static_cast<Node*>(pollList.get(i));

         if (node->isDown())
         {
            // For unreachable nodes, use cached interface objects to avoid
            // blocking on agent connection timeouts (see issue #3164)
            nxlog_debug_tag(DEBUG_TAG_STATUS_POLL, 5, _T("ClusterStatusPoll(%s): node %s is down, using cached interface data"),
                     m_name, node->getName());
            unique_ptr<SharedObjectArray<NetObj>> interfaces = node->getChildren(OBJECT_INTERFACE);
            for(int j = 0; j < interfaces->size(); j++)
            {
               Interface *iface = static_cast<Interface*>(interfaces->get(j));
               for(int k = 0; k < detectionResults.size(); k++)
               {
                  ResourceDetectionResult *r = detectionResults.get(k);
                  if (iface->hasIpAddress(r->address))
                     r->addOwner(node->getId());
               }
            }
         }
         else
         {
            InterfaceList *ifList = node->getInterfaceList();
            if (ifList != nullptr)
            {
               for(int j = 0; j < ifList->size(); j++)
               {
                  for(int k = 0; k < detectionResults.size(); k++)
                  {
                     ResourceDetectionResult *r = detectionResults.get(k);
                     if (ifList->get(j)->hasAddress(r->address))
                        r->addOwner(node->getId());
                  }
               }
               delete ifList;
            }
            else
            {
               sendPollerMsg(_T("Cannot get interface list from %s"), node->getName());
               nxlog_debug_tag(DEBUG_TAG_STATUS_POLL, 5, _T("ClusterStatusPoll(%s): Cannot get interface list from %s"),
                        m_name, node->getName());
            }
         }
      }

      // Phase 2: Process collected results and generate events
      lockProperties();
      for(int i = 0; i < detectionResults.size(); i++)
      {
         const ResourceDetectionResult *r = detectionResults.get(i);

         CLUSTER_RESOURCE *resource = nullptr;
         for(uint32_t j = 0; j < m_dwNumResources; j++)
         {
            if ((m_pResourceList[j].dwId == r->resourceId) && m_pResourceList[j].ipAddr.equals(r->address))
            {
               resource = &m_pResourceList[j];
               break;
            }
         }
         if (resource == nullptr)
         {
            nxlog_debug_tag(DEBUG_TAG_STATUS_POLL, 5, _T("ClusterStatusPoll(%s): Resource [%u] was changed or deleted during poll, ignoring detection result"),
                     m_name, r->resourceId);
            continue;
         }

         if (r->ambiguous)
         {
            // Resource IP found on multiple nodes - transient failover state, keep current owner
            nxlog_debug_tag(DEBUG_TAG_STATUS_POLL, 5, _T("ClusterStatusPoll(%s): Resource \"%s\" found on multiple nodes, keeping current owner"),
                     m_name, resource->szName);
            sendPollerMsg(_T("Resource %s found on multiple nodes (possible failover in progress)"), resource->szName);
         }
         else if (r->owner != 0)
         {
            // Resource found on exactly one node
            if (resource->dwCurrOwner != r->owner)
            {
               sendPollerMsg(_T("Resource %s owner changed"), resource->szName);
               nxlog_debug_tag(DEBUG_TAG_STATUS_POLL, 5, _T("ClusterStatusPoll(%s): Resource \"%s\" owner changed"), m_name, resource->szName);

               if (resource->dwCurrOwner == 0)
               {
                  // Resource up
                  shared_ptr<NetObj> newOwner = FindObjectById(r->owner);
                  EventBuilder(EVENT_CLUSTER_RESOURCE_UP, m_id)
                     .param(_T("resourceId"), resource->dwId)
                     .param(_T("resourceName"), resource->szName)
                     .param(_T("newOwnerNodeId"), r->owner)
                     .param(_T("newOwnerNodeName"), (newOwner != nullptr) ? newOwner->getName() : _T("<unknown>"))
                     .post();
               }
               else
               {
                  // Resource moved
                  shared_ptr<NetObj> prevOwner = FindObjectById(resource->dwCurrOwner);
                  shared_ptr<NetObj> newOwner = FindObjectById(r->owner);
                  EventBuilder(EVENT_CLUSTER_RESOURCE_MOVED, m_id)
                     .param(_T("resourceId"), resource->dwId)
                     .param(_T("resourceName"), resource->szName)
                     .param(_T("previousOwnerNodeId"), resource->dwCurrOwner)
                     .param(_T("previousOwnerNodeName"), (prevOwner != nullptr) ? prevOwner->getName() : _T("<unknown>"))
                     .param(_T("newOwnerNodeId"), r->owner)
                     .param(_T("newOwnerNodeName"), (newOwner != nullptr) ? newOwner->getName() : _T("<unknown>"))
                     .post();
               }
               resource->dwCurrOwner = r->owner;
               modified |= MODIFY_CLUSTER_RESOURCES;
            }
         }
         else
         {
            // Resource not found on any node
            if (resource->dwCurrOwner != 0)
            {
               shared_ptr<NetObj> prevOwner = FindObjectById(resource->dwCurrOwner);
               EventBuilder(EVENT_CLUSTER_RESOURCE_DOWN, m_id)
                  .param(_T("resourceId"), resource->dwId)
                  .param(_T("resourceName"), resource->szName)
                  .param(_T("lastOwnerNodeId"), resource->dwCurrOwner)
                  .param(_T("lastOwnerNodeName"), (prevOwner != nullptr) ? prevOwner->getName() : _T("<unknown>"))
                  .post();
               resource->dwCurrOwner = 0;
               modified |= MODIFY_CLUSTER_RESOURCES;
            }
         }
      }
      unlockProperties();
	}

   // Execute hook script
   poller->setStatus(_T("hook"));
   executeHookScript(_T("StatusPoll"));

   calculateCompoundStatus(true);
   poller->setStatus(_T("cleanup"));

	lockProperties();
	if (modified != 0)
		setModified(modified);
	unlockProperties();

   sendPollerMsg(_T("Status poll finished"));
   nxlog_debug_tag(DEBUG_TAG_STATUS_POLL, 5, _T("ClusterStatusPoll(%s): finished"), m_name);

   pollerUnlock();
}

/**
 * Check if node is current owner of resource
 */
bool Cluster::isResourceOnNode(uint32_t resourceId, uint32_t nodeId)
{
	bool bRet = false;

	lockProperties();
	for(uint32_t i = 0; i < m_dwNumResources; i++)
	{
		if (m_pResourceList[i].dwId == resourceId)
		{
			if (m_pResourceList[i].dwCurrOwner == nodeId)
				bRet = true;
			break;
		}
	}
	unlockProperties();
	return bRet;
}

/**
 * Get node ID of resource owner
 */
uint32_t Cluster::getResourceOwnerInternal(uint32_t id, const TCHAR *name)
{
   uint32_t ownerId = 0;
   lockProperties();
   for(uint32_t i = 0; i < m_dwNumResources; i++)
   {
      if (((name != NULL) && !_tcsicmp(name, m_pResourceList[i].szName)) ||
          (m_pResourceList[i].dwId == id))
      {
         ownerId = m_pResourceList[i].dwCurrOwner;
         break;
      }
   }
   unlockProperties();
   return ownerId;
}

/**
 * A member can leave after the collecting cluster takes its child list snapshot, and a node
 * can belong to more than one cluster. Resource IDs are local to the cluster.
 */
static bool MatchAggregationResource(Cluster& cluster, const Node& node, uint32_t resourceId)
{
   return (resourceId == 0) || (node.isDirectParent(cluster.getId()) && cluster.isResourceOnNode(resourceId, node.getId()));
}

/**
 * Find DCI on member node that provides values for given cluster DCI. For an instance DCI created by
 * cluster instance discovery it is the member's instance DCI with same instance key, created from the
 * member's copy of the cluster instance discovery DCI.
 */
static shared_ptr<DCObject> FindMemberDCObject(const Node& node, const DCObject& dci, uint32_t clusterId)
{
   if (dci.getTemplateId() != clusterId)
      return node.getDCObjectByTemplateId(dci.getId(), 0);

   shared_ptr<DCObject> memberRoot = node.getDCObjectByTemplateId(dci.getTemplateItemId(), 0);
   if (memberRoot == nullptr)
      return shared_ptr<DCObject>();

   uint32_t memberRootId = memberRoot->getId();
   SharedString instance = dci.getInstanceDiscoveryData();
   return node.getDCObjectByFilter(
      [memberRootId, &instance] (DCObject *dco) -> bool
      {
         return (dco->getTemplateItemId() == memberRootId) && !wcscmp(dco->getInstanceDiscoveryData(), instance);
      });
}

/**
 * Collect aggregated data for cluster nodes - single value
 */
uint32_t Cluster::collectAggregatedData(const DCItem& dci, TCHAR *buffer)
{
   auto members = getChildren(OBJECT_NODE);
   ObjectArray<ItemValue> values(members->size(), 32, Ownership::True);
   for(const auto& member : *members)
   {
      Node *node = static_cast<Node*>(member.get());
      shared_ptr<DCObject> dco = FindMemberDCObject(*node, dci, m_id);
      if ((dco != nullptr) &&
          (dco->getType() == DCO_TYPE_ITEM) &&
          (dco->getStatus() == ITEM_STATUS_ACTIVE) &&
          ((dco->getErrorCount() == 0) || dco->isAggregateWithErrors()) &&
          MatchAggregationResource(*this, *node, dco->getResourceId()))
      {
         ItemValue *v = static_cast<DCItem*>(dco.get())->getInternalLastValue();
         if (v != nullptr)
         {
            // Immediately after server startup cache may be filled with placeholder values
            // They can be identified by timestamp equals 1
            if (v->getTimeStamp().asMilliseconds() > 1)
               values.add(v);
            else
               delete v;
         }
      }
   }

   uint32_t rcc = DCE_SUCCESS;
   if (!values.isEmpty())
   {
      ItemValue result;
      switch(dci.getAggregationFunction())
      {
         case DCF_FUNCTION_AVG:
            CalculateItemValueAverage(&result, dci.getTransformedDataType(), values.getBuffer(), values.size());
            break;
         case DCF_FUNCTION_MAX:
            CalculateItemValueMax(&result, dci.getTransformedDataType(), values.getBuffer(), values.size());
            break;
         case DCF_FUNCTION_MIN:
            CalculateItemValueMin(&result, dci.getTransformedDataType(), values.getBuffer(), values.size());
            break;
         case DCF_FUNCTION_SUM:
            CalculateItemValueTotal(&result, dci.getTransformedDataType(), values.getBuffer(), values.size());
            break;
         default:
            rcc = DCE_NOT_SUPPORTED;
            break;
      }
      _tcslcpy(buffer, result.getString(), MAX_RESULT_LENGTH);
   }
   else
   {
      rcc = DCE_COLLECTION_ERROR;
   }

   return rcc;
}

/**
 * Collect aggregated data for cluster nodes - table
 */
uint32_t Cluster::collectAggregatedData(const DCTable& dci, shared_ptr<Table> *result)
{
   auto members = getChildren(OBJECT_NODE);
   SharedObjectArray<Table> values(members->size());
   for(const auto& member : *members)
   {
      Node *node = static_cast<Node*>(member.get());
      shared_ptr<DCObject> dco = FindMemberDCObject(*node, dci, m_id);
      if ((dco != nullptr) &&
          (dco->getType() == DCO_TYPE_TABLE) &&
          (dco->getStatus() == ITEM_STATUS_ACTIVE) &&
          ((dco->getErrorCount() == 0) || dco->isAggregateWithErrors()) &&
          MatchAggregationResource(*this, *node, dco->getResourceId()))
      {
         shared_ptr<Table> v = static_cast<DCTable*>(dco.get())->getLastValue();
         if (v != nullptr)
            values.add(v);
      }
   }

   uint32_t rcc = DCE_SUCCESS;
   if (!values.isEmpty())
   {
      *result = make_shared<Table>(*values.get(0));
      for(int i = 1; i < values.size(); i++)
         dci.mergeValues(result->get(), values.get(i), i);
   }
   else
   {
      rcc = DCE_COLLECTION_ERROR;
   }

   return rcc;
}

/**
 * Build instance list for cluster instance discovery DCI from instance DCIs that member nodes created
 * from their copies of it. Members have already filtered their instances, so the instance filter is not
 * run again (it would run with the cluster instead of a node as $node). Instance DCIs on the cluster only
 * make sense for aggregated DCIs; for other DCIs an empty list is returned, which also removes instance
 * DCIs left after aggregation was turned off.
 */
StringObjectMap<InstanceDiscoveryData> *Cluster::discoverInstances(DCObject *root)
{
   auto instances = new StringObjectMap<InstanceDiscoveryData>(Ownership::True);
   if (!root->isAggregateOnCluster())
      return instances;

   // Process members in ID order, so that when members report different names for same instance
   // the name is always taken from the same member and does not change between polls
   unique_ptr<SharedObjectArray<NetObj>> members = getChildren(OBJECT_NODE);
   members->sort(
      [] (const NetObj& n1, const NetObj& n2) -> int
      {
         return (n1.getId() < n2.getId()) ? -1 : ((n1.getId() > n2.getId()) ? 1 : 0);
      });

   for(int i = 0; i < members->size(); i++)
   {
      Node *node = static_cast<Node*>(members->get(i));
      shared_ptr<DCObject> memberRoot = node->getDCObjectByTemplateId(root->getId(), 0);
      if (memberRoot == nullptr)
         continue;

      uint32_t memberRootId = memberRoot->getId();
      SharedObjectArray<DCObject> memberInstances = node->getDCObjectsByFilter(
         [memberRootId] (DCObject *dco) -> bool
         {
            return (dco->getTemplateItemId() == memberRootId) && (dco->getStatus() != ITEM_STATUS_DISABLED);
         });
      for(int j = 0; j < memberInstances.size(); j++)
      {
         DCObject *dco = memberInstances.get(j);
         SharedString instance = dco->getInstanceDiscoveryData();
         if (!instance.isEmpty() && !instances->contains(instance))
            instances->set(instance, new InstanceDiscoveryData(dco->getInstanceName(), 0));
      }
   }

   nxlog_debug_tag(DEBUG_TAG_INSTANCE_POLL, 5, L"Cluster::discoverInstances(%s [%u]): %d instances of DCO %s [%u] found on %d member nodes",
      m_name, m_id, instances->size(), root->getName().cstr(), root->getId(), members->size());
   return instances;
}

/**
 * Called when instances discovered by member node for one of cluster instance discovery DCIs change
 */
void Cluster::onMemberInstancesChange()
{
   nxlog_debug_tag(DEBUG_TAG_INSTANCE_POLL, 5, L"Instances changed on member node of cluster %s [%u], instance discovery poll scheduled", m_name, m_id);
   lockProperties();
   m_instanceDiscoveryPending = true;
   unlockProperties();
}

/**
 * Request instance discovery poll on the cluster that aggregates values of instances discovered by given
 * member node instance discovery DCI, so that cluster instance DCIs follow changes on member nodes without
 * waiting for regular instance discovery poll of the cluster.
 */
void NXCORE_EXPORTABLE ScheduleClusterInstanceDiscovery(const DCObject& root)
{
   if ((root.getTemplateId() == 0) || !root.isAggregateOnCluster())
      return;

   shared_ptr<NetObj> cluster = FindObjectById(root.getTemplateId(), OBJECT_CLUSTER);
   if (cluster != nullptr)
      static_cast<Cluster&>(*cluster).onMemberInstancesChange();
}

/**
 * Process template removal
 */
void Cluster::onTemplateRemove(const shared_ptr<DataCollectionOwner>& templateObject, bool removeDCI)
{
   super::onTemplateRemove(templateObject, removeDCI);
   queueUpdate();
}

/**
 * Called when data collection configuration changed
 */
void Cluster::onDataCollectionChange()
{
   queueUpdate();
}

/**
 * Create NXSL object for this object
 */
NXSL_Value *Cluster::createNXSLObject(NXSL_VM *vm)
{
   return vm->createValue(vm->createObject(&g_nxslClusterClass, new shared_ptr<Cluster>(self())));
}

/**
 * Get cluster nodes as NXSL array
 */
NXSL_Value *Cluster::getNodesForNXSL(NXSL_VM *vm)
{
   NXSL_Array *nodes = new NXSL_Array(vm);

   readLockChildList();
   for(int i = 0; i < getChildList().size(); i++)
   {
      NetObj *object = getChildList().get(i);
      if (object->getObjectClass() == OBJECT_NODE)
      {
         nodes->append(object->createNXSLObject(vm));
      }
   }
   unlockChildList();

   return vm->createValue(nodes);
}

/**
 * Serialize object to JSON
 */
json_t *Cluster::toJson(uint32_t flags)
{
   json_t *root = super::toJson(flags);
   AutoBindTarget::toJson(root);

   lockProperties();
   json_object_set_new(root, "clusterType", json_integer(m_clusterType));
   json_object_set_new(root, "syncNetworks", json_object_array(m_syncNetworks));
   json_object_set_new(root, "zoneUIN", json_integer(m_zoneUIN));

   json_t *resources = json_array();
   for(UINT32 i = 0; i < m_dwNumResources; i++)
   {
      json_t *r = json_object();
      json_object_set_new(r, "id", json_integer(m_pResourceList[i].dwId));
      json_object_set_new(r, "name", json_string_t(m_pResourceList[i].szName));
      json_object_set_new(r, "address", m_pResourceList[i].ipAddr.toJson());
      if (flags & OBJECT_JSON_RUNTIME_DATA)
         json_object_set_new(r, "currentOwner", json_integer(m_pResourceList[i].dwCurrOwner));
      json_array_append_new(resources, r);
   }
   json_object_set_new(root, "resources", resources);
   unlockProperties();

   return root;
}

/**
 * Add node to the cluster
 */
bool Cluster::addNode(const shared_ptr<Node>& node)
{
   if (m_zoneUIN != node->getZoneUIN())
      return false;

   if (!applyToTarget(node))
      return false;
   node->setRecheckCapsFlag();
   node->forceConfigurationPoll();
   return true;
}

/**
 * Remove node form cluster
 */
void Cluster::removeNode(const shared_ptr<Node>& node)
{
   queueRemoveFromTarget(node->getId(), true);
   node->setRecheckCapsFlag();
   node->forceConfigurationPoll();
}

/**
 * Perform automatic object binding
 */
void Cluster::autobindPoll(PollerInfo *poller, PollOutputWriter *output)
{
   poller->setStatus(_T("wait for lock"));
   pollerLock(autobind, output);

   if (IsShutdownInProgress())
   {
      pollerUnlock();
      return;
   }

   nxlog_debug_tag(DEBUG_TAG_AUTOBIND_POLL, 5, _T("Starting autobind poll of cluster %s [%u]"), m_name, m_id);
   poller->setStatus(_T("checking objects"));

   if (!isAutoBindEnabled())
   {
      sendPollerMsg(_T("Automatic object binding is disabled"));
      nxlog_debug_tag(DEBUG_TAG_AUTOBIND_POLL, 5, _T("Finished autobind poll of cluster %s [%u])"), m_name, m_id);
      pollerUnlock();
      return;
   }

   NXSL_VM *cachedFilterVM = nullptr;
   unique_ptr<SharedObjectArray<NetObj>> nodes = g_idxNodeById.getObjects();
   for (int i = 0; i < nodes->size(); i++)
   {
      shared_ptr<NetObj> node = nodes->getShared(i);
      if (node->isDeleteInitiated())
         continue;

      AutoBindDecision decision = isApplicable(&cachedFilterVM, node, this);
      if ((decision == AutoBindDecision_Ignore) || ((decision == AutoBindDecision_Unbind) && !isAutoUnbindEnabled()))
         continue;   // Decision cannot affect checks

      if ((decision == AutoBindDecision_Bind) && !isDirectChild(node->getId()))
      {
         sendPollerMsg(_T("   Adding node %s"), node->getName());
         if (addNode(static_pointer_cast<Node>(node)))
         {
            nxlog_debug_tag(DEBUG_TAG_AUTOBIND_POLL, 4, _T("Cluster::autobindPoll(): binding node \"%s\" [%u] to cluster \"%s\" [%u]"), node->getName(), node->getId(), m_name, m_id);
            EventBuilder(EVENT_CLUSTER_AUTOADD, GetServerEventSourceId())
               .param(_T("nodeId"), node->getId(), EventBuilder::OBJECT_ID_FORMAT)
               .param(_T("nodeName"), node->getName())
               .param(_T("clusterId"), m_id, EventBuilder::OBJECT_ID_FORMAT)
               .param(_T("clusterName"), m_name)
               .post();

            calculateCompoundStatus();
         }
         else
         {
            sendPollerMsg(_T("   Node %s not added - zone mismatch or node is being deleted"), node->getName());
            nxlog_debug_tag(DEBUG_TAG_AUTOBIND_POLL, 4, _T("Cluster::autobindPoll(): node \"%s\" [%u] not added to cluster \"%s\" [%u] (zone mismatch or node is being deleted)"), node->getName(), node->getId(), m_name, m_id);
         }
      }
      else if ((decision == AutoBindDecision_Unbind) && isDirectChild(node->getId()))
      {
         sendPollerMsg(_T("   Removing node %s"), node->getName());
         nxlog_debug_tag(DEBUG_TAG_AUTOBIND_POLL, 4, _T("Cluster::autobindPoll(): removing node \"%s\" [%u] from cluster \"%s\" [%u]"), node->getName(), node->getId(), m_name, m_id);

         removeNode(static_pointer_cast<Node>(node));
         EventBuilder(EVENT_CLUSTER_AUTOREMOVE, GetServerEventSourceId())
            .param(_T("nodeId"), node->getId(), EventBuilder::OBJECT_ID_FORMAT)
            .param(_T("nodeName"), node->getName())
            .param(_T("clusterId"), m_id, EventBuilder::OBJECT_ID_FORMAT)
            .param(_T("clusterName"), m_name)
            .post();
         calculateCompoundStatus();
      }
   }
   delete cachedFilterVM;

   pollerUnlock();
   nxlog_debug_tag(DEBUG_TAG_AUTOBIND_POLL, 5, _T("Finished autobind poll of container %s [%u])"), m_name, m_id);
}

/**
 * Enter maintenance mode
 */
void Cluster::enterMaintenanceMode(uint32_t userId, const TCHAR *comments)
{
   super::enterMaintenanceMode(userId, comments);

   auto members = getChildren(OBJECT_NODE);
   for(const auto& member : *members)
   {
      if (member->getStatus() != STATUS_UNMANAGED)
         member->enterMaintenanceMode(userId, comments);
   }
}

/**
 * Leave maintenance mode
 */
void Cluster::leaveMaintenanceMode(uint32_t userId)
{
   super::leaveMaintenanceMode(userId);

   auto members = getChildren(OBJECT_NODE);
   for(const auto& member : *members)
   {
      if (member->getStatus() != STATUS_UNMANAGED)
         member->leaveMaintenanceMode(userId);
   }
}
