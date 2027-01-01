/*
** NetXMS - Network Management System
** Copyright (C) 2003-2026 Raden Solutions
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
** File: objects.cpp
**
**/

#include "nxcore.h"
#include <netxms-regex.h>
#include <nxcore_agent_tunnel.h>
#include <dci_table_creation.h>
#include <netxms_maps.h>
#include <asset_management.h>
#include <map>
#include <vector>

#if WITH_PRIVATE_EXTENSIONS
#include <nxlicensing.h>
#elif defined(_WIN32) && !defined(WIN32_UNRESTRICTED_BUILD)
#include <licensing.cpp>
#endif

/**
 * Access point address index maintenance
 */
static void AddAccessPointToAddressIndex(const InetAddress& ipAddr, const shared_ptr<AccessPoint>& ap);
static void RemoveAccessPointFromAddressIndex(const InetAddress& ipAddr, uint32_t id);

/**
 * Global data
 */
bool g_modificationsLocked = false;

shared_ptr<Network> NXCORE_EXPORTABLE g_entireNetwork;
shared_ptr<ServiceRoot> NXCORE_EXPORTABLE g_infrastructureServiceRoot;
shared_ptr<TemplateRoot> NXCORE_EXPORTABLE g_templateRoot;
shared_ptr<NetworkMapRoot> NXCORE_EXPORTABLE g_mapRoot;
shared_ptr<DashboardRoot> NXCORE_EXPORTABLE g_dashboardRoot;
shared_ptr<AssetRoot> NXCORE_EXPORTABLE g_assetRoot;
shared_ptr<BusinessServiceRoot> NXCORE_EXPORTABLE g_businessServiceRoot;

uint32_t NXCORE_EXPORTABLE g_dwMgmtNode = 0;
uint32_t NXCORE_EXPORTABLE g_serverClusterObjectId = 0;
wchar_t NXCORE_EXPORTABLE g_mgmtAgentAddress[128] = L"";

ObjectQueue<TemplateUpdateTask> g_templateUpdateQueue(256, Ownership::True);

ObjectIndex g_idxObjectById;
HashIndex<uuid> g_idxObjectByGUID;
ObjectIndex g_idxSubnetById;
InetAddressIndex g_idxSubnetByAddr;
InetAddressIndex g_idxInterfaceByAddr;
ObjectIndex g_idxZoneByUIN;
ObjectIndex g_idxNodeById;
InetAddressIndex g_idxNodeByAddr;
ObjectIndex g_idxClusterById;
ObjectIndex g_idxMobileDeviceById;
ObjectIndex g_idxAccessPointById;
ObjectIndex g_idxConditionById;
ObjectIndex g_idxBusinessServicesById;
ObjectIndex g_idxNetMapById;
ObjectIndex g_idxChassisById;
ObjectIndex g_idxSensorById;
ObjectIndex g_idxCloudDomainById;
ObjectIndex g_idxResourceById;
ObjectIndex g_idxTrafficObserverById;
ObjectIndex g_idxObservationPointById;
ObjectIndex NXCORE_EXPORTABLE g_idxAssetById;
ObjectIndex g_idxCollectorById;
ObjectIndex g_idxFacilityById;
ObjectIndex g_idxPowerDomainById;
ObjectIndex g_idxCoolingZoneById;
ObjectIndex g_idxRoomById;
ObjectIndex g_idxRackById;
ObjectIndex g_idxCircuitById;

/**
 * Static data
 */
static int m_iStatusCalcAlg = SA_CALCULATE_MOST_CRITICAL;
static int m_iStatusPropAlg = SA_PROPAGATE_UNCHANGED;
static int m_iFixedStatus;        // Status if propagation is "Fixed"
static int m_iStatusShift;        // Shift value for "shifted" status propagation
static int m_iStatusTranslation[4];
static int m_iStatusSingleThreshold;
static int m_iStatusThresholds[4];
static THREAD s_applyTemplateThread = INVALID_THREAD_HANDLE;

/**
 * Zone ID selector data
 */
static Mutex s_zoneUinSelectorLock;
static HashSet<int32_t> s_zoneUinSelectorHistory;

/**
 * Save zone selector history (all zone UINs ever used for selection)
 */
static void SaveZoneSelectorHistory()
{
   StringBuffer sb;
   s_zoneUinSelectorLock.lock();
   for(const int32_t *uin : s_zoneUinSelectorHistory)
   {
      sb.append(*uin);
      sb.append(_T(','));
   }
   s_zoneUinSelectorLock.unlock();
   sb.shrink(1);
   ConfigWriteCLOB(_T("Objects.Zones.UINHistory"), sb, true);
}

/**
 * Find unused zone UIN
 */
int32_t FindUnusedZoneUIN()
{
   int32_t uin = 0;
   s_zoneUinSelectorLock.lock();
   for(int32_t i = 1; i < 0x7FFFFFFF; i++)
   {
      if (g_idxZoneByUIN.get(i) != nullptr)
         continue;
      if (s_zoneUinSelectorHistory.contains(i))
         continue;
      s_zoneUinSelectorHistory.put(i);
      uin = i;
      break;
   }
   s_zoneUinSelectorLock.unlock();
   ThreadPoolExecute(g_mainThreadPool, SaveZoneSelectorHistory);
   return uin;
}

/**
 * Thread which apply template updates
 */
static void ApplyTemplateThread()
{
   ThreadSetName("ApplyTemplates");
   nxlog_debug_tag(DEBUG_TAG_DC_TEMPLATES, 1, _T("Background template apply thread started"));
   while(!IsShutdownInProgress())
   {
      TemplateUpdateTask *task = g_templateUpdateQueue.getOrBlock();
      if (task == INVALID_POINTER_VALUE)
         break;

      nxlog_debug_tag(DEBUG_TAG_DC_TEMPLATES, 5, _T("Processing template update task for template \"%s\" [%u] (type=%d target=%u removeDci=%s)"),
            task->source->getName(), task->source->getId(), task->updateType, task->targetId, BooleanToString(task->removeDCI));
      shared_ptr<NetObj> dcTarget = FindObjectById(task->targetId);
      if ((dcTarget != nullptr) && dcTarget->isDataCollectionTarget())
      {
         switch(task->updateType)
         {
            case APPLY_TEMPLATE:
               task->source->applyToTarget(static_pointer_cast<DataCollectionTarget>(dcTarget));
               static_cast<DataCollectionTarget*>(dcTarget.get())->applyDCIChanges(false);
               break;
            case REMOVE_TEMPLATE:
               static_cast<DataCollectionTarget*>(dcTarget.get())->onTemplateRemove(task->source, task->removeDCI);
               static_cast<DataCollectionTarget*>(dcTarget.get())->applyDCIChanges(false);
               break;
            default:
               nxlog_debug_tag(DEBUG_TAG_DC_TEMPLATES, 6, _T("Invalid template update type %d"), task->updateType);
               break;
         }
      }
      else
      {
         nxlog_debug_tag(DEBUG_TAG_DC_TEMPLATES, 5, _T("Invalid template update target %s [%u]"), (dcTarget != nullptr) ? dcTarget->getName() : _T("(null)"), task->targetId);
      }
      delete task;
   }

   nxlog_debug_tag(DEBUG_TAG_DC_TEMPLATES, 1, _T("Background template apply thread stopped"));
}

/**
 * Update DCI cache for all data collection targets referenced by given index
 */
static void UpdateDataCollectionCache(ObjectIndex *idx)
{
	unique_ptr<SharedObjectArray<NetObj>> objects = idx->getObjects();
   for(int i = 0; i < objects->size(); i++)
   {
      DataCollectionTarget *t = static_cast<DataCollectionTarget*>(objects->get(i));
      t->updateDciCache();
   }
}

/**
 * DCI cache loading thread
 */
static void CacheLoadingThread()
{
   ThreadSetName("CacheLoader");
   nxlog_debug_tag(DEBUG_TAG_DC_CACHE, 1, _T("Started caching of DCI values"));

	UpdateDataCollectionCache(&g_idxNodeById);
	UpdateDataCollectionCache(&g_idxClusterById);
   UpdateDataCollectionCache(&g_idxCollectorById);
   UpdateDataCollectionCache(&g_idxFacilityById);
   UpdateDataCollectionCache(&g_idxPowerDomainById);
   UpdateDataCollectionCache(&g_idxCoolingZoneById);
   UpdateDataCollectionCache(&g_idxRoomById);
   UpdateDataCollectionCache(&g_idxCircuitById);
   UpdateDataCollectionCache(&g_idxRackById);
	UpdateDataCollectionCache(&g_idxMobileDeviceById);
	UpdateDataCollectionCache(&g_idxAccessPointById);
   UpdateDataCollectionCache(&g_idxChassisById);
   UpdateDataCollectionCache(&g_idxSensorById);
   UpdateDataCollectionCache(&g_idxTrafficObserverById);
   UpdateDataCollectionCache(&g_idxObservationPointById);

   nxlog_debug_tag(DEBUG_TAG_DC_CACHE, 1, _T("Finished caching of DCI values"));
}

/**
 * Initialize objects infrastructure
 */
void ObjectsInit()
{
   // Load default status calculation info
   m_iStatusCalcAlg = ConfigReadInt(_T("Objects.StatusCalculation.CalculationAlgorithm"), SA_CALCULATE_MOST_CRITICAL);
   m_iStatusPropAlg = ConfigReadInt(_T("Objects.StatusCalculation.PropagationAlgorithm"), SA_PROPAGATE_UNCHANGED);
   m_iFixedStatus = ConfigReadInt(_T("Objects.StatusCalculation.FixedStatusValue"), STATUS_NORMAL);
   m_iStatusShift = ConfigReadInt(_T("Objects.StatusCalculation.Shift"), 0);
   ConfigReadByteArray(_T("Objects.StatusCalculation.Translation"), m_iStatusTranslation, 4, STATUS_WARNING);
   m_iStatusSingleThreshold = ConfigReadInt(_T("Objects.StatusCalculation.SingleThreshold"), 75);
   ConfigReadByteArray(_T("Objects.StatusCalculation.Thresholds"), m_iStatusThresholds, 4, 50);

   // Create "Entire Network" object
   g_entireNetwork = make_shared<Network>();
   NetObjInsert(g_entireNetwork, false, false);

   // Create "Service Root" object
   g_infrastructureServiceRoot = make_shared<ServiceRoot>();
   NetObjInsert(g_infrastructureServiceRoot, false, false);

   // Create "Template Root" object
   g_templateRoot = make_shared<TemplateRoot>();
   NetObjInsert(g_templateRoot, false, false);

	// Create "Network Maps Root" object
   g_mapRoot = make_shared<NetworkMapRoot>();
   NetObjInsert(g_mapRoot, false, false);

	// Create "Dashboard Root" object
   g_dashboardRoot = make_shared<DashboardRoot>();
   NetObjInsert(g_dashboardRoot, false, false);

   // Create "Asset Root" object
   g_assetRoot = make_shared<AssetRoot>();
   NetObjInsert(g_assetRoot, false, false);

   // Create "Business Service Root" object
   g_businessServiceRoot = make_shared<BusinessServiceRoot>();
   NetObjInsert(g_businessServiceRoot, false, false);

	nxlog_debug_tag(DEBUG_TAG_OBJECT_INIT, 1, _T("Built-in objects created"));
}

/**
 * Insert new object into network
 */
void NetObjInsert(const shared_ptr<NetObj>& object, bool newObject, bool importedObject)
{
   if (newObject)
   {
      // Assign unique ID to new object
      object->setId(CreateUniqueId(IDG_NETWORK_OBJECT));
      if (!importedObject && object->getGuid().isNull()) // imported objects already have valid GUID
         object->generateGuid();

      // Create tables for storing data collection values
      if (object->isDataCollectionTarget() && !(g_flags & AF_SINGLE_TABLE_PERF_DATA))
      {
         wchar_t query[512];
         uint32_t objectId = object->getId();

         DB_HANDLE hdb = DBConnectionPoolAcquireConnection();

         for(int i = 0; i < DCI_TABLE_CREATION_SLOT_COUNT; i++)
         {
            if (BuildIDataCreationQuery(g_dbSyntax, objectId, i, query, 512))
               DBQuery(hdb, query);
         }

         for(int i = 0; i < DCI_TABLE_CREATION_SLOT_COUNT; i++)
         {
            if (BuildTDataCreationQuery(g_dbSyntax, objectId, i, query, 512))
               DBQuery(hdb, query);
         }

         DBConnectionPoolReleaseConnection(hdb);
		}
   }

	g_idxObjectById.put(object->getId(), object);
	g_idxObjectByGUID.put(object->getGuid(), object);

   if (!object->isDeleted())
   {
      switch(object->getObjectClass())
      {
         case OBJECT_GENERIC:
         case OBJECT_ASSETGROUP:
         case OBJECT_ASSETROOT:
         case OBJECT_NETWORK:
         case OBJECT_CONTAINER:
         case OBJECT_SERVICEROOT:
         case OBJECT_NETWORKSERVICE:
         case OBJECT_TEMPLATE:
         case OBJECT_TEMPLATEGROUP:
         case OBJECT_TEMPLATEROOT:
			case OBJECT_VPNCONNECTOR:
			case OBJECT_NETWORKMAPROOT:
			case OBJECT_NETWORKMAPGROUP:
         case OBJECT_DASHBOARDTEMPLATE:
			case OBJECT_DASHBOARDROOT:
         case OBJECT_DASHBOARDGROUP:
			case OBJECT_DASHBOARD:
			case OBJECT_BUSINESSSERVICEROOT:
         case OBJECT_WIRELESSDOMAIN:
            break;
         case OBJECT_NODE:
				g_idxNodeById.put(object->getId(), object);
            if (!(static_cast<Node&>(*object).getFlags() & NF_EXTERNAL_GATEWAY))
            {
			      if (IsZoningEnabled())
			      {
				      shared_ptr<Zone> zone = FindZoneByUIN(static_cast<Node&>(*object).getZoneUIN());
				      if (zone != nullptr)
				      {
					      zone->addToIndex(static_pointer_cast<Node>(object));
				      }
				      else
				      {
					      nxlog_write(NXLOG_WARNING, _T("Cannot find zone object with UIN %u for node object %s [%u]"),
					               static_cast<Node&>(*object).getZoneUIN(), object->getName(), object->getId());
				      }
               }
               else
               {
                  if (static_cast<Node&>(*object).getIpAddress().isValidUnicast())
					      g_idxNodeByAddr.put(static_cast<Node&>(*object).getIpAddress(), object);
               }
            }
            if (static_cast<Node&>(*object).getAgentCertificateMappingData() != nullptr)
               UpdateAgentCertificateMappingIndex(static_pointer_cast<Node>(object), MAP_CERTIFICATE_BY_SUBJECT, nullptr,
                  static_cast<Node&>(*object).getAgentCertificateMappingMethod(), static_cast<Node&>(*object).getAgentCertificateMappingData());
            break;
         case OBJECT_BUSINESSSERVICE:
         case OBJECT_BUSINESSSERVICEPROTO:
            g_idxBusinessServicesById.put(object->getId(), object);
            break;
         case OBJECT_ASSET:
            g_idxAssetById.put(object->getId(), object);
            break;
         case OBJECT_CIRCUIT:
            g_idxCircuitById.put(object->getId(), object);
            break;
			case OBJECT_CLUSTER:
            g_idxClusterById.put(object->getId(), object);
            break;
         case OBJECT_COLLECTOR:
            g_idxCollectorById.put(object->getId(), object);
            break;
         case OBJECT_FACILITY:
            g_idxFacilityById.put(object->getId(), object);
            break;
         case OBJECT_POWERDOMAIN:
            g_idxPowerDomainById.put(object->getId(), object);
            break;
         case OBJECT_COOLINGZONE:
            g_idxCoolingZoneById.put(object->getId(), object);
            break;
         case OBJECT_ROOM:
            g_idxRoomById.put(object->getId(), object);
            break;
         case OBJECT_RACK:
            g_idxRackById.put(object->getId(), object);
            break;
			case OBJECT_MOBILEDEVICE:
				g_idxMobileDeviceById.put(object->getId(), object);
            break;
			case OBJECT_ACCESSPOINT:
				g_idxAccessPointById.put(object->getId(), object);
            MacDbAddAccessPoint(static_pointer_cast<AccessPoint>(object));
            AddAccessPointToAddressIndex(static_cast<AccessPoint&>(*object).getIpAddress(), static_pointer_cast<AccessPoint>(object));
            break;
         case OBJECT_CHASSIS:
            g_idxChassisById.put(object->getId(), object);
            break;
         case OBJECT_SUBNET:
            g_idxSubnetById.put(object->getId(), object);
            if (static_cast<Subnet&>(*object).getIpAddress().isValidUnicast())
            {
					if (IsZoningEnabled())
					{
						shared_ptr<Zone> zone = FindZoneByUIN(static_cast<Subnet&>(*object).getZoneUIN());
						if (zone != nullptr)
						{
							zone->addToIndex(static_pointer_cast<Subnet>(object));
						}
						else
						{
						   nxlog_write(NXLOG_WARNING, _T("Cannot find zone object with UIN %u for subnet object %s [%u]"),
						            static_cast<Subnet&>(*object).getZoneUIN(), object->getName(), object->getId());
						}
					}
					else
					{
						g_idxSubnetByAddr.put(static_cast<Subnet&>(*object).getIpAddress(), object);
					}
               if (newObject)
               {
                  InetAddress addr = static_cast<Subnet&>(*object).getIpAddress();
                  EventBuilder(EVENT_SUBNET_ADDED, GetServerEventSourceId())
                     .param(_T("subnetObjectId"), object->getId(), EventBuilder::OBJECT_ID_FORMAT)
                     .param(_T("subnetName"), object->getName())
                     .param(_T("ipAddress"), addr)
                     .param(_T("networkMask"), addr.getMaskBits())
                     .post();
               }
            }
            break;
         case OBJECT_INTERFACE:
            if (!static_cast<Interface&>(*object).isExcludedFromTopology())
            {
					if (IsZoningEnabled())
					{
					   shared_ptr<Zone> zone = FindZoneByUIN(static_cast<Interface&>(*object).getZoneUIN());
						if (zone != nullptr)
						{
							zone->addToIndex(static_pointer_cast<Interface>(object));
						}
						else
						{
							nxlog_write(NXLOG_WARNING, _T("Cannot find zone object with UIN %u for interface object %s [%u]"),
							         static_cast<Interface&>(*object).getZoneUIN(), object->getName(), object->getId());
						}
					}
					else
					{
						g_idxInterfaceByAddr.put(static_cast<Interface&>(*object).getIpAddressList(), object);
					}
            }
            MacDbAddInterface(static_pointer_cast<Interface>(object));
            break;
         case OBJECT_ZONE:
				g_idxZoneByUIN.put(static_cast<Zone&>(*object).getUIN(), object);
            break;
         case OBJECT_CONDITION:
				g_idxConditionById.put(object->getId(), object);
            break;
			case OBJECT_NETWORKMAP:
				g_idxNetMapById.put(object->getId(), object);
            break;
			case OBJECT_SENSOR:
				g_idxSensorById.put(object->getId(), object);
            break;
         case OBJECT_CLOUDDOMAIN:
            g_idxCloudDomainById.put(object->getId(), object);
            break;
         case OBJECT_RESOURCE:
            g_idxResourceById.put(object->getId(), object);
            break;
         case OBJECT_TRAFFICOBSERVER:
            g_idxTrafficObserverById.put(object->getId(), object);
            break;
         case OBJECT_OBSERVATIONPOINT:
            g_idxObservationPointById.put(object->getId(), object);
            break;
         default:
				{
					bool processed = false;
					ENUMERATE_MODULES(pfNetObjInsert)
					{
                  if (CURRENT_MODULE.pfNetObjInsert(object))
                     processed = true;
					}
					if (!processed)
						nxlog_write(NXLOG_ERROR, _T("Internal error: invalid object class %d"), object->getObjectClass());
				}
            break;
      }
   }

	// Notify modules about object creation
	if (newObject)
	{
      CALL_ALL_MODULES(pfPostObjectCreate, (object));
      object->executeHookScript(_T("PostObjectCreate"));
	}
   else
   {
      CALL_ALL_MODULES(pfPostObjectLoad, (object));
   }
}

/**
 * Delete object from indexes
 * If object has an IP address, this function will delete it from
 * appropriate index. Normally this function should be called from
 * NetObj::deleteObject() method.
 */
void NetObjDeleteFromIndexes(const NetObj& object)
{
   g_idxObjectByGUID.remove(object.getGuid());
   switch(object.getObjectClass())
   {
      case OBJECT_GENERIC:
      case OBJECT_ASSETGROUP:
      case OBJECT_ASSETROOT:
      case OBJECT_NETWORK:
      case OBJECT_CONTAINER:
      case OBJECT_SERVICEROOT:
      case OBJECT_NETWORKSERVICE:
      case OBJECT_TEMPLATE:
      case OBJECT_TEMPLATEGROUP:
      case OBJECT_TEMPLATEROOT:
		case OBJECT_VPNCONNECTOR:
		case OBJECT_NETWORKMAPROOT:
		case OBJECT_NETWORKMAPGROUP:
      case OBJECT_DASHBOARDTEMPLATE:
		case OBJECT_DASHBOARDROOT:
      case OBJECT_DASHBOARDGROUP:
		case OBJECT_DASHBOARD:
		case OBJECT_BUSINESSSERVICEROOT:
		case OBJECT_WIRELESSDOMAIN:
			break;
      case OBJECT_NODE:
			g_idxNodeById.remove(object.getId());
         if (!(static_cast<const Node&>(object).getFlags() & NF_EXTERNAL_GATEWAY))
         {
			   if (IsZoningEnabled())
			   {
				   shared_ptr<Zone> zone = FindZoneByUIN(static_cast<const Node&>(object).getZoneUIN());
				   if (zone != nullptr)
				   {
					   zone->removeFromIndex(static_cast<const Node&>(object));
				   }
				   else
				   {
					   nxlog_write(NXLOG_WARNING, _T("Cannot find zone object with UIN %u for node object %s [%u]"),
					            static_cast<const Node&>(object).getZoneUIN(), object.getName(), object.getId());
				   }
            }
            else
            {
			      if (static_cast<const Node&>(object).getIpAddress().isValidUnicast())
				      g_idxNodeByAddr.remove(static_cast<const Node&>(object).getIpAddress());
            }
         }
         if (static_cast<const Node&>(object).getAgentCertificateMappingData() != nullptr)
            UpdateAgentCertificateMappingIndex(const_cast<Node&>(static_cast<const Node&>(object)).self(), static_cast<const Node&>(object).getAgentCertificateMappingMethod(),
               static_cast<const Node&>(object).getAgentCertificateMappingData(), MAP_CERTIFICATE_BY_SUBJECT, nullptr);
         break;
		case OBJECT_BUSINESSSERVICE:
      case OBJECT_BUSINESSSERVICEPROTO:
			g_idxBusinessServicesById.remove(object.getId());
         break;
		case OBJECT_ASSET:
			g_idxAssetById.remove(object.getId());
         break;
      case OBJECT_CIRCUIT:
         g_idxCircuitById.remove(object.getId());
         break;
      case OBJECT_CLUSTER:
         g_idxClusterById.remove(object.getId());
         break;
      case OBJECT_COLLECTOR:
         g_idxCollectorById.remove(object.getId());
         break;
      case OBJECT_FACILITY:
         g_idxFacilityById.remove(object.getId());
         break;
      case OBJECT_POWERDOMAIN:
         g_idxPowerDomainById.remove(object.getId());
         break;
      case OBJECT_COOLINGZONE:
         g_idxCoolingZoneById.remove(object.getId());
         break;
      case OBJECT_ROOM:
         g_idxRoomById.remove(object.getId());
         break;
      case OBJECT_RACK:
         g_idxRackById.remove(object.getId());
         break;
      case OBJECT_MOBILEDEVICE:
			g_idxMobileDeviceById.remove(object.getId());
         break;
		case OBJECT_ACCESSPOINT:
			g_idxAccessPointById.remove(object.getId());
         MacDbRemoveAccessPoint(static_cast<const AccessPoint&>(object));
         RemoveAccessPointFromAddressIndex(static_cast<const AccessPoint&>(object).getIpAddress(), object.getId());
         break;
		case OBJECT_CHASSIS:
         g_idxChassisById.remove(object.getId());
         break;
      case OBJECT_SUBNET:
         g_idxSubnetById.remove(object.getId());
         if (static_cast<const Subnet&>(object).getIpAddress().isValidUnicast())
         {
				if (IsZoningEnabled())
				{
					shared_ptr<Zone> zone = FindZoneByUIN(static_cast<const Subnet&>(object).getZoneUIN());
					if (zone != nullptr)
					{
						zone->removeFromIndex(static_cast<const Subnet&>(object));
					}
					else
					{
					   nxlog_write(NXLOG_WARNING, _T("Cannot find zone object with UIN %u for subnet object %s [%u]"),
					            static_cast<const Subnet&>(object).getZoneUIN(), object.getName(), object.getId());
					}
				}
				else
				{
					g_idxSubnetByAddr.remove(static_cast<const Subnet&>(object).getIpAddress());
				}
         }
         break;
      case OBJECT_INTERFACE:
			if (IsZoningEnabled())
			{
				shared_ptr<Zone> zone = FindZoneByUIN(static_cast<const Interface&>(object).getZoneUIN());
				if (zone != nullptr)
				{
					zone->removeFromIndex(static_cast<const Interface&>(object));
				}
				else
				{
					nxlog_write(NXLOG_WARNING, _T("Cannot find zone object with UIN %u for interface object %s [%u]"),
					         static_cast<const Interface&>(object).getZoneUIN(), object.getName(), object.getId());
				}
			}
			else
			{
            InetAddressList addrList = static_cast<const Interface&>(object).getIpAddressList();
            for(int i = 0; i < addrList.size(); i++)
            {
               InetAddress addr = addrList.get(i);
               if (addr.isValidUnicast())
               {
				      shared_ptr<NetObj> o = g_idxInterfaceByAddr.get(addr);
				      if ((o != nullptr) && (o->getId() == object.getId()))
				      {
					      g_idxInterfaceByAddr.remove(addr);
				      }
               }
            }
			}
         MacDbRemoveInterface(static_cast<const Interface&>(object));
         break;
      case OBJECT_ZONE:
         s_zoneUinSelectorLock.lock();
         s_zoneUinSelectorHistory.put(static_cast<const Zone&>(object).getUIN());
         s_zoneUinSelectorLock.unlock();
         ThreadPoolExecute(g_mainThreadPool, SaveZoneSelectorHistory);
			g_idxZoneByUIN.remove(static_cast<const Zone&>(object).getUIN());
         break;
      case OBJECT_CONDITION:
			g_idxConditionById.remove(object.getId());
         break;
		case OBJECT_NETWORKMAP:
			g_idxNetMapById.remove(object.getId());
         break;
		case OBJECT_SENSOR:
			g_idxSensorById.remove(object.getId());
         break;
      case OBJECT_CLOUDDOMAIN:
         g_idxCloudDomainById.remove(object.getId());
         break;
      case OBJECT_RESOURCE:
         g_idxResourceById.remove(object.getId());
         break;
      case OBJECT_TRAFFICOBSERVER:
         g_idxTrafficObserverById.remove(object.getId());
         break;
      case OBJECT_OBSERVATIONPOINT:
         g_idxObservationPointById.remove(object.getId());
         break;
      default:
			{
				bool processed = false;
				ENUMERATE_MODULES(pfNetObjDelete)
				{
               if (CURRENT_MODULE.pfNetObjDelete(object))
                  processed = true;
				}
				if (!processed)
               nxlog_write(NXLOG_ERROR, _T("Internal error: invalid object class %d"), object.getObjectClass());
			}
         break;
   }
}

/**
 * Find access point by MAC address
 */
shared_ptr<AccessPoint> NXCORE_EXPORTABLE FindAccessPointByMAC(const MacAddress& macAddr)
{
   return static_pointer_cast<AccessPoint>(MacDbFind(macAddr, OBJECT_ACCESSPOINT));
}

/**
 * Key in access point address index
 */
struct AccessPointAddressKey
{
   BYTE value[18];

   AccessPointAddressKey(const InetAddress& addr)
   {
      addr.buildHashKey(value);
   }

   bool operator<(const AccessPointAddressKey& other) const
   {
      return memcmp(value, other.value, sizeof(value)) < 0;
   }
};

/**
 * Access points by IP address. Zone is not part of the key because zone of an access point is derived from
 * its wireless domain or controller and can change without access point object being updated; it is checked on lookup.
 */
static std::multimap<AccessPointAddressKey, shared_ptr<AccessPoint>> s_accessPointsByAddr;
static RWLock s_accessPointsByAddrLock;

/**
 * Add access point to address index
 */
static void AddAccessPointToAddressIndex(const InetAddress& ipAddr, const shared_ptr<AccessPoint>& ap)
{
   if (!ipAddr.isValidUnicast())
      return;

   AccessPointAddressKey key(ipAddr);
   s_accessPointsByAddrLock.writeLock();
   bool found = false;
   auto range = s_accessPointsByAddr.equal_range(key);
   for(auto it = range.first; it != range.second; ++it)
   {
      if (it->second->getId() == ap->getId())
      {
         found = true;
         break;
      }
   }
   if (!found)
      s_accessPointsByAddr.insert(std::make_pair(key, ap));
   s_accessPointsByAddrLock.unlock();
}

/**
 * Remove access point from address index
 */
static void RemoveAccessPointFromAddressIndex(const InetAddress& ipAddr, uint32_t id)
{
   if (!ipAddr.isValidUnicast())
      return;

   AccessPointAddressKey key(ipAddr);
   s_accessPointsByAddrLock.writeLock();
   auto range = s_accessPointsByAddr.equal_range(key);
   for(auto it = range.first; it != range.second; ++it)
   {
      if (it->second->getId() == id)
      {
         s_accessPointsByAddr.erase(it);
         break;
      }
   }
   s_accessPointsByAddrLock.unlock();
}

/**
 * Update access point address index after change of access point's IP address
 */
void UpdateAccessPointIndex(const InetAddress& oldIpAddr, const InetAddress& newIpAddr, const shared_ptr<AccessPoint>& ap)
{
   RemoveAccessPointFromAddressIndex(oldIpAddr, ap->getId());
   AddAccessPointToAddressIndex(newIpAddr, ap);
}

/**
 * Find access point by IP address. Zone UIN is ignored if zoning is disabled or ALL_ZONES is given.
 */
shared_ptr<AccessPoint> NXCORE_EXPORTABLE FindAccessPointByIP(int32_t zoneUIN, const InetAddress& ipAddr)
{
   if (!ipAddr.isValidUnicast())
      return shared_ptr<AccessPoint>();

   // Collect candidates first: zone lookup takes other locks
   AccessPointAddressKey key(ipAddr);
   std::vector<shared_ptr<AccessPoint>> candidates;
   s_accessPointsByAddrLock.readLock();
   auto range = s_accessPointsByAddr.equal_range(key);
   for(auto it = range.first; it != range.second; ++it)
      candidates.push_back(it->second);
   s_accessPointsByAddrLock.unlock();

   bool checkZone = IsZoningEnabled() && (zoneUIN != ALL_ZONES);
   for(const shared_ptr<AccessPoint>& ap : candidates)
   {
      if (!ap->isDeleted() && (!checkZone || (ap->getZoneUIN() == zoneUIN)))
         return ap;
   }
   return shared_ptr<AccessPoint>();
}

/**
 * Mobile device id comparator
 */
static bool DeviceIdComparator(NetObj *object, void *deviceId)
{
	return ((object->getObjectClass() == OBJECT_MOBILEDEVICE) && !object->isDeleted() &&
		     !_tcscmp((const TCHAR *)deviceId, ((MobileDevice *)object)->getDeviceId()));
}

/**
 * Find mobile device by device ID
 */
shared_ptr<MobileDevice> NXCORE_EXPORTABLE FindMobileDeviceByDeviceID(const TCHAR *deviceId)
{
	if ((deviceId == nullptr) || (*deviceId == 0))
		return shared_ptr<MobileDevice>();

	return static_pointer_cast<MobileDevice>(g_idxMobileDeviceById.find(DeviceIdComparator, (void *)deviceId));
}

/**
 * Mobile device agent token comparator
 */
static bool DeviceTokenComparator(NetObj *object, void *hash)
{
   return (object->getObjectClass() == OBJECT_MOBILEDEVICE) && !object->isDeleted() &&
          static_cast<MobileDevice*>(object)->isTokenHashEqual(static_cast<const BYTE*>(hash));
}

/**
 * Find mobile device by agent token
 */
shared_ptr<MobileDevice> NXCORE_EXPORTABLE FindMobileDeviceByToken(const UserAuthenticationToken& token)
{
   if (token.isNull())
      return shared_ptr<MobileDevice>();

   UserAuthenticationTokenHash hash;
   CalculateSHA256Hash(token.value(), USER_AUTHENTICATION_TOKEN_LENGTH, hash);
   return static_pointer_cast<MobileDevice>(g_idxMobileDeviceById.find(DeviceTokenComparator, hash));
}

/**
 * Find node by IP address - internal implementation
 */
static shared_ptr<Node> FindNodeByIPInternal(int32_t zoneUIN, const InetAddress& ipAddr)
{
   shared_ptr<Zone> zone = IsZoningEnabled() ? FindZoneByUIN(zoneUIN) : shared_ptr<Zone>();

   shared_ptr<Node> node;
   if (IsZoningEnabled())
   {
      if (zone != nullptr)
      {
         node = zone->getNodeByAddr(ipAddr);
      }
   }
   else
   {
      node = static_pointer_cast<Node>(g_idxNodeByAddr.get(ipAddr));
   }
   if (node != nullptr)
      return node;

   shared_ptr<Interface> iface;
   if (IsZoningEnabled())
   {
      if (zone != nullptr)
      {
         iface = zone->getInterfaceByAddr(ipAddr);
      }
   }
   else
   {
      iface = static_pointer_cast<Interface>(g_idxInterfaceByAddr.get(ipAddr));
   }
   return (iface != nullptr) ? iface->getParentNode() : shared_ptr<Node>();
}

/**
 * Data for node find callback
 */
struct NodeFindCBData
{
   InetAddress addr;
   shared_ptr<Node> node;

   NodeFindCBData(const InetAddress& _addr) : addr(_addr) { }
};

/**
 * Callback for finding node in all zones
 */
static bool NodeFindCB(NetObj *zone, NodeFindCBData *data)
{
   shared_ptr<Node> node = static_cast<Zone*>(zone)->getNodeByAddr(data->addr);
   if (node == nullptr)
   {
      shared_ptr<Interface> iface = static_cast<Zone*>(zone)->getInterfaceByAddr(data->addr);
      if (iface != nullptr)
         node = iface->getParentNode();
   }

   if (node == nullptr)
      return false;

   data->node = node;
   return true;
}

/**
 * Find node by IP address
 */
shared_ptr<Node> NXCORE_EXPORTABLE FindNodeByIP(int32_t zoneUIN, const InetAddress& ipAddr)
{
   if (!ipAddr.isValidUnicast())
      return shared_ptr<Node>();

   if ((zoneUIN == ALL_ZONES) && IsZoningEnabled())
   {
      NodeFindCBData data(ipAddr);
      g_idxZoneByUIN.find(NodeFindCB, &data);
      return data.node;
   }
   else
   {
      return FindNodeByIPInternal(zoneUIN, ipAddr);
   }
}

/**
 * Find node by IP address
 */
shared_ptr<Node> NXCORE_EXPORTABLE FindNodeByIP(int32_t zoneUIN, bool allZones, const InetAddress& ipAddr)
{
   if (!ipAddr.isValidUnicast())
      return shared_ptr<Node>();

   shared_ptr<Node> node = FindNodeByIPInternal(zoneUIN, ipAddr);
   if (node != nullptr)
      return node;
   return allZones ? FindNodeByIP(ALL_ZONES, ipAddr) : shared_ptr<Node>();
}

/**
 * Find node by IP address using first match from IP address list
 */
shared_ptr<Node> NXCORE_EXPORTABLE FindNodeByIP(int32_t zoneUIN, const InetAddressList *ipAddrList)
{
   for(int i = 0; i < ipAddrList->size(); i++)
   {
      shared_ptr<Node> node = FindNodeByIP(zoneUIN, ipAddrList->get(i));
      if (node != nullptr)
         return node;
   }
   return shared_ptr<Node>();
}

/**
 * Find interface by IP address
 */
shared_ptr<Interface> NXCORE_EXPORTABLE FindInterfaceByIP(int32_t zoneUIN, const InetAddress& ipAddr)
{
   if (!ipAddr.isValidUnicast())
      return shared_ptr<Interface>();

   shared_ptr<Interface> iface;
	if (IsZoningEnabled())
	{
	   shared_ptr<Zone> zone = FindZoneByUIN(zoneUIN);
		if (zone != nullptr)
		{
			iface = zone->getInterfaceByAddr(ipAddr);
		}
	}
	else
	{
		iface = static_pointer_cast<Interface>(g_idxInterfaceByAddr.get(ipAddr));
	}
	return iface;
}

/**
 * Find node by MAC address
 */
shared_ptr<Node> NXCORE_EXPORTABLE FindNodeByMAC(const BYTE *macAddr)
{
	shared_ptr<Interface> iface = FindInterfaceByMAC(macAddr);
	return (iface != nullptr) ? iface->getParentNode() : shared_ptr<Node>();
}

/**
 * Find node by MAC address
 */
shared_ptr<Node> NXCORE_EXPORTABLE FindNodeByMAC(const MacAddress& macAddr)
{
   shared_ptr<Interface> iface = FindInterfaceByMAC(macAddr);
   return (iface != nullptr) ? iface->getParentNode() : shared_ptr<Node>();
}

/**
 * Find interface by MAC address
 */
shared_ptr<Interface> NXCORE_EXPORTABLE FindInterfaceByMAC(const BYTE *macAddr)
{
   return static_pointer_cast<Interface>(MacDbFind(MacAddress(macAddr, MAC_ADDR_LENGTH), OBJECT_INTERFACE));
}

/**
 * Find interface by MAC address
 */
shared_ptr<Interface> NXCORE_EXPORTABLE FindInterfaceByMAC(const MacAddress& macAddr)
{
   return static_pointer_cast<Interface>(MacDbFind(macAddr, OBJECT_INTERFACE));
}

/**
 * Search data for node search by hostname
 */
struct NodeFindHostnameData
{
   int32_t zoneUIN;
   TCHAR hostname[MAX_DNS_NAME];
};

/**
 * Interface description comparator
 */
static bool HostnameComparator(NetObj *object, NodeFindHostnameData *data)
{
   if ((object->getObjectClass() != OBJECT_NODE) || object->isDeleted())
      return false;

   TCHAR primaryName[MAX_DNS_NAME];
   _tcslcpy(primaryName, static_cast<Node*>(object)->getPrimaryHostName(), MAX_DNS_NAME);
   _tcsupr(primaryName);
   return (_tcsstr(primaryName, data->hostname) != nullptr) && (!IsZoningEnabled() || (static_cast<Node*>(object)->getZoneUIN() == data->zoneUIN));
}

/**
 * Find a list of nodes that contain the hostname
 */
unique_ptr<SharedObjectArray<NetObj>> NXCORE_EXPORTABLE FindNodesByHostname(int32_t zoneUIN, const TCHAR *hostname)
{
   NodeFindHostnameData data;
   data.zoneUIN = zoneUIN;
   _tcslcpy(data.hostname, hostname, MAX_DNS_NAME);
   _tcsupr(data.hostname);
   return g_idxNodeById.findAll(HostnameComparator, &data);
}

/**
 * Interface description comparator
 */
static bool DescriptionComparator(NetObj *object, void *description)
{
	return ((object->getObjectClass() == OBJECT_INTERFACE) && !object->isDeleted() &&
	        !_tcscmp((const TCHAR *)description, ((Interface *)object)->getDescription()));
}

/**
 * Find interface by description
 */
shared_ptr<Interface> NXCORE_EXPORTABLE FindInterfaceByDescription(const TCHAR *description, bool updateRefCount)
{
	return static_pointer_cast<Interface>(g_idxObjectById.find(DescriptionComparator, (void *)description));
}

/**
 * LLDP ID comparator
 */
static bool LldpIdComparator(NetObj *object, const TCHAR *lldpId)
{
	const TCHAR *id = static_cast<Node*>(object)->getLLDPNodeId();
	return (id != nullptr) && !_tcscmp(id, lldpId);
}

/**
 * Find node by LLDP ID
 */
shared_ptr<Node> NXCORE_EXPORTABLE FindNodeByLLDPId(const TCHAR *lldpId)
{
	return static_pointer_cast<Node>(g_idxNodeById.find(LldpIdComparator, lldpId));
}

/**
 * SNMP sysName comparator
 */
static bool SysNameComparator(NetObj *object, const TCHAR *sysName)
{
   const TCHAR *n = static_cast<Node*>(object)->getSysName();
   return (n != nullptr) && !_tcscmp(n, sysName);
}

/**
 * Find node by SNMP sysName
 */
shared_ptr<Node> NXCORE_EXPORTABLE FindNodeBySysName(const TCHAR *sysName)
{
   if ((sysName == nullptr) || (sysName[0] == 0))
      return shared_ptr<Node>();

   // return nullptr if multiple nodes with same sysName found
   unique_ptr<SharedObjectArray<NetObj>> objects = g_idxNodeById.findAll(SysNameComparator, sysName);
   shared_ptr<Node> node = (objects->size() == 1) ? static_pointer_cast<Node>(objects->getShared(0)) : shared_ptr<Node>();
   return node;
}

/**
 * Bridge ID comparator
 */
static bool BridgeIdComparator(NetObj *object, const BYTE *bridgeId)
{
	return static_cast<Node*>(object)->isBridge() && static_cast<Node*>(object)->getBridgeId().equals(bridgeId);
}

/**
 * Find node by bridge ID (bridge base address)
 */
shared_ptr<Node> NXCORE_EXPORTABLE FindNodeByBridgeId(const BYTE *bridgeId)
{
	return static_pointer_cast<Node>(g_idxNodeById.find(BridgeIdComparator, bridgeId));
}

/**
 * Agent ID comparator
 */
static bool AgentIdComparator(NetObj *object, const uuid *agentId)
{
   return static_cast<Node*>(object)->getAgentId().equals(*agentId);
}

/**
 * Find node by agent ID
 */
shared_ptr<Node> NXCORE_EXPORTABLE FindNodeByAgentId(const uuid& agentId)
{
   if (agentId.isNull())
      return shared_ptr<Node>();
   return static_pointer_cast<Node>(g_idxNodeById.find(AgentIdComparator, &agentId));
}

/**
 * Hardware ID comparator
 */
static bool HardwareIdComparator(NetObj *object, const NodeHardwareId *hardwareId)
{
   return static_cast<Node*>(object)->getHardwareId().equals(*hardwareId);
}

/**
 * Find node by hardware ID
 */
shared_ptr<Node> NXCORE_EXPORTABLE FindNodeByHardwareId(const NodeHardwareId& hardwareId)
{
   if (hardwareId.isNull())
      return shared_ptr<Node>();
   return static_pointer_cast<Node>(g_idxNodeById.find(HardwareIdComparator, &hardwareId));
}

/**
 * Find subnet by IP address
 */
shared_ptr<Subnet> NXCORE_EXPORTABLE FindSubnetByIP(int32_t zoneUIN, const InetAddress& ipAddr)
{
   if (!ipAddr.isValidUnicast())
      return shared_ptr<Subnet>();

   shared_ptr<Subnet> subnet;
	if (IsZoningEnabled())
	{
		shared_ptr<Zone> zone = FindZoneByUIN(zoneUIN);
		if (zone != nullptr)
		{
			subnet = zone->getSubnetByAddr(ipAddr);
		}
	}
	else
	{
		subnet = static_pointer_cast<Subnet>(g_idxSubnetByAddr.get(ipAddr));
	}
	return subnet;
}

/**
 * Subnet matching data
 */
struct SubnetMatchingData
{
   InetAddress ipAddr; // IP address to find subnet for
   int maskLen;        // Current match mask length
   shared_ptr<Subnet> subnet;     // search result

   SubnetMatchingData(const InetAddress& _ipAddr) : ipAddr(_ipAddr)
   {
      maskLen = -1;
   }
};

/**
 * Subnet matching callback
 */
static void SubnetMatchCallback(const InetAddress& addr, NetObj *object, void *context)
{
   SubnetMatchingData *data = static_cast<SubnetMatchingData*>(context);
   if (static_cast<Subnet*>(object)->getIpAddress().contains(data->ipAddr))
   {
      int maskLen = static_cast<Subnet*>(object)->getIpAddress().getMaskBits();
      if (maskLen > data->maskLen)
      {
         data->maskLen = maskLen;
         data->subnet = static_cast<Subnet*>(object)->self();
      }
   }
}

/**
 * Find subnet for given IP address
 */
shared_ptr<Subnet> NXCORE_EXPORTABLE FindSubnetForNode(int32_t zoneUIN, const InetAddress& nodeAddr)
{
   if (!nodeAddr.isValidUnicast())
      return shared_ptr<Subnet>();

   SubnetMatchingData matchData(nodeAddr);
   if (IsZoningEnabled())
   {
      shared_ptr<Zone> zone = FindZoneByUIN(zoneUIN);
      if (zone != nullptr)
      {
         zone->forEachSubnet(SubnetMatchCallback, &matchData);
      }
   }
   else
   {
      g_idxSubnetByAddr.forEach(SubnetMatchCallback, &matchData);
   }
   return matchData.subnet;
}

/**
 * Adjust base address for new subnet to avoid overlapping with existing subnet objects.
 * Returns false if new subnet cannot be created.
 */
bool AdjustSubnetBaseAddress(InetAddress& baseAddr, int32_t zoneUIN)
{
   InetAddress addr = baseAddr.getSubnetAddress();
   while((baseAddr.getHostBits() > 0) && (FindSubnetByIP(zoneUIN, addr) != nullptr))
   {
      baseAddr.setMaskBits(baseAddr.getMaskBits() + 1);
      addr = baseAddr.getSubnetAddress();
   }

   // Do not create subnet if there are no address space for it
   return baseAddr.getHostBits() > 0;
}

/**
 * Select appropriate object index based on object class
 *
 * @param objectClassHint Object class to get index for
 * @return Pointer to the appropriate index
 */
static ObjectIndex* GetObjectIndexByClass(int objectClassHint)
{
   switch(objectClassHint)
   {
      case OBJECT_ACCESSPOINT:
         return &g_idxAccessPointById;
      case OBJECT_ASSET:
         return &g_idxAssetById;
      case OBJECT_BUSINESSSERVICE:
      case OBJECT_BUSINESSSERVICEPROTO:
         return &g_idxBusinessServicesById;
      case OBJECT_CIRCUIT:
         return &g_idxCircuitById;
      case OBJECT_CLUSTER:
         return &g_idxClusterById;
      case OBJECT_COLLECTOR:
         return &g_idxCollectorById;
      case OBJECT_FACILITY:
         return &g_idxFacilityById;
      case OBJECT_POWERDOMAIN:
         return &g_idxPowerDomainById;
      case OBJECT_COOLINGZONE:
         return &g_idxCoolingZoneById;
      case OBJECT_ROOM:
         return &g_idxRoomById;
      case OBJECT_RACK:
         return &g_idxRackById;
      case OBJECT_MOBILEDEVICE:
         return &g_idxMobileDeviceById;
      case OBJECT_NODE:
         return &g_idxNodeById;
      case OBJECT_SENSOR:
         return &g_idxSensorById;
      case OBJECT_CLOUDDOMAIN:
         return &g_idxCloudDomainById;
      case OBJECT_RESOURCE:
         return &g_idxResourceById;
      case OBJECT_TRAFFICOBSERVER:
         return &g_idxTrafficObserverById;
      case OBJECT_OBSERVATIONPOINT:
         return &g_idxObservationPointById;
      case OBJECT_SUBNET:
         return &g_idxSubnetById;
      case OBJECT_ZONE:
         return &g_idxZoneByUIN;
      default:
         return &g_idxObjectById;
   }
}

/**
 * Find object by ID
 */
shared_ptr<NetObj> NXCORE_EXPORTABLE FindObjectById(uint32_t id, int objectClassHint)
{
   ObjectIndex *index = GetObjectIndexByClass(objectClassHint);
   shared_ptr<NetObj> object = index->get(id);
	if ((object == nullptr) || (objectClassHint == -1))
		return object;
	return (objectClassHint == object->getObjectClass()) ? object : shared_ptr<NetObj>();
}

/**
 * Find object by ID
 */
shared_ptr<NetObj> NXCORE_EXPORTABLE FindObjectById(uint32_t id, std::initializer_list<int> objectClassHints)
{
   shared_ptr<NetObj> object = g_idxObjectById.get(id);
   if (object == nullptr)
      return object;
   for(int objectClassHint : objectClassHints)
      if (objectClassHint == object->getObjectClass())
         return object;
   return shared_ptr<NetObj>();
}

/**
 * Filter for matching object name by regex and its class
 *
 * @param object
 * @param userData
 * @return
 */
static bool ObjectNameRegexAndClassFilter(NetObj *object, std::pair<int, PCRE*> *context)
{
   int ovector[30];
   return !object->isDeleted() &&
          (object->getObjectClass() == context->first) &&
          (_pcre_exec_t(context->second, nullptr, reinterpret_cast<const PCRE_TCHAR*>(object->getName()), static_cast<int>(_tcslen(object->getName())), 0, 0, ovector, 30) >= 0);
}

/**
 * Find objects whose name matches the regex
 * (refCounter is increased for each object)
 *
 * @param regex for matching object name
 * @param objClass
 * @return
 */
unique_ptr<SharedObjectArray<NetObj>> NXCORE_EXPORTABLE FindObjectsByRegex(const TCHAR *regex, int objectClassHint)
{
   const char *eptr;
   int eoffset;
   PCRE *preg = _pcre_compile_t(reinterpret_cast<const PCRE_TCHAR*>(regex), PCRE_COMMON_FLAGS | PCRE_CASELESS, &eptr, &eoffset, nullptr);
   if (preg == nullptr)
      return unique_ptr<SharedObjectArray<NetObj>>();

   ObjectIndex *index = GetObjectIndexByClass(objectClassHint);
   std::pair<int, PCRE*> context(objectClassHint, preg);
   unique_ptr<SharedObjectArray<NetObj>> result = index->getObjects(ObjectNameRegexAndClassFilter, &context);
   _pcre_free_t(preg);
   return result;
}

/**
 * Get object name by ID
 */
const wchar_t NXCORE_EXPORTABLE *GetObjectName(uint32_t id, const wchar_t *defaultName)
{
	shared_ptr<NetObj> object = g_idxObjectById.get(id);
   return (object != nullptr) ? object->getName() : defaultName;
}

/**
 * Generic object search function
 */
shared_ptr<NetObj> NXCORE_EXPORTABLE FindObject(bool (*comparator)(NetObj*, void*), void *context, int objectClassHint)
{
   ObjectIndex *index = GetObjectIndexByClass(objectClassHint);
   shared_ptr<NetObj> object = index->find(comparator, context);
   return ((object == nullptr) || (objectClassHint == -1)) ? object : ((object->getObjectClass() == objectClassHint) ? object : shared_ptr<NetObj>());
}

/**
 * Generic object search function
 */
shared_ptr<NetObj> NXCORE_EXPORTABLE FindObject(std::function<bool (NetObj*)> comparator, int objectClassHint)
{
   ObjectIndex *index = GetObjectIndexByClass(objectClassHint);
   shared_ptr<NetObj> object = index->find(comparator);
   return ((object == nullptr) || (objectClassHint == -1)) ? object : ((object->getObjectClass() == objectClassHint) ? object : shared_ptr<NetObj>());
}

/**
 * Find object by name
 */
shared_ptr<NetObj> NXCORE_EXPORTABLE FindObjectByName(const wchar_t *name, int objectClassHint)
{
	return FindObject(
	   [name, objectClassHint] (NetObj *object) -> bool
	   {
         return ((objectClassHint == -1) || (objectClassHint == object->getObjectClass())) && !object->isDeleted() && !wcsicmp(object->getName(), name);
	   }, objectClassHint);
}

/**
 * Find object by name using fuzzy search (case insensitive)
 */
shared_ptr<NetObj> NXCORE_EXPORTABLE FindObjectByFuzzyName(const wchar_t *name, int objectClassHint)
{
   double similarity = 0.79999;  // minimum similarity threshold
   shared_ptr<NetObj> bestMatch = nullptr;
   ObjectIndex *index = GetObjectIndexByClass(objectClassHint);
   index->forEach(
      [name, objectClassHint, &similarity, &bestMatch] (NetObj *object) -> EnumerationCallbackResult
      {
         if (object->isDeleted())
            return _CONTINUE;
         if (objectClassHint != -1 && objectClassHint != object->getObjectClass())
            return _CONTINUE;
         double s = CalculateStringSimilarity(name, object->getName(), true);
         if (s > similarity)
         {
            similarity = s;
            bestMatch = object->self();
         }
         return s < 1.0 ? _CONTINUE : _STOP;
      });
   return bestMatch;
}

/**
 * Find object by GUID
 */
shared_ptr<NetObj> NXCORE_EXPORTABLE FindObjectByGUID(const uuid& guid, int objectClassHint)
{
   shared_ptr<NetObj> object = g_idxObjectByGUID.get(guid);
   return ((object == nullptr) || (objectClassHint == -1)) ? object : ((object->getObjectClass() == objectClassHint) ? object : shared_ptr<NetObj>());
}

/**
 * Find template object by name
 */
shared_ptr<Template> NXCORE_EXPORTABLE FindTemplateByName(const TCHAR *name)
{
	return static_pointer_cast<Template>(g_idxObjectById.find(
	   [name] (NetObj *object) -> bool
	   {
	      return (object->getObjectClass() == OBJECT_TEMPLATE) && !object->isDeleted() && !_tcsicmp(object->getName(), name);
	   }));
}

/**
 * Find data collection target object by name
 */
shared_ptr<DataCollectionTarget> NXCORE_EXPORTABLE FindDataCollectionTargetByName(const TCHAR *name)
{
   return static_pointer_cast<DataCollectionTarget>(g_idxObjectById.find(
      [name] (NetObj *object) -> bool
      {
         return object->isDataCollectionTarget() && !object->isDeleted() && !_tcsicmp(object->getName(), name);
      }));
}

/**
 * Check if given IP address is used by cluster (it's either
 * resource IP or located on one of sync subnets).
 * Optionally can return ID of cluster object and flag indicating
 * if given IP address is resource IP.
 */
bool NXCORE_EXPORTABLE IsClusterIP(int32_t zoneUIN, const InetAddress& ipAddr, uint32_t *clusterId, bool *isResource)
{
	return g_idxClusterById.find(
	   [zoneUIN, ipAddr, clusterId, isResource] (NetObj *object) -> bool
	   {
         if (object->isDeleted() || (static_cast<Cluster*>(object)->getZoneUIN() != zoneUIN))
	         return false;
         if (static_cast<Cluster*>(object)->isVirtualAddr(ipAddr))
         {
            if (clusterId != nullptr)
               *clusterId = object->getId();
            if (isResource != nullptr)
               *isResource = true;
            return true;
         }
         if (static_cast<Cluster*>(object)->isSyncAddr(ipAddr))
         {
            if (clusterId != nullptr)
               *clusterId = object->getId();
            if (isResource != nullptr)
               *isResource = false;
            return true;
         }
         return false;
	   }) != nullptr;
}

/**
 * Find zone object by UIN (unique identification number)
 */
shared_ptr<Zone> NXCORE_EXPORTABLE FindZoneByUIN(int32_t uin)
{
	return static_pointer_cast<Zone>(g_idxZoneByUIN.get(uin));
}

/**
 * Serializes zone changes so that two concurrent changes cannot both pass the address conflict check
 */
static Mutex s_zoneChangeLock(MutexType::FAST);

/**
 * Check if node's primary IP address can be used in given zone
 */
static bool IsNodeAddressAvailableInZone(const Node& node, int32_t zoneUIN)
{
   if (node.getFlags() & NF_EXTERNAL_GATEWAY)
      return true;
   const InetAddress& addr = node.getIpAddress();
   return (FindNodeByIP(zoneUIN, addr) == nullptr) && (FindSubnetByIP(zoneUIN, addr) == nullptr) && (FindAccessPointByIP(zoneUIN, addr) == nullptr);
}

/**
 * Move node or cluster (together with its member nodes) to another zone. Nodes that are cluster
 * members can only be moved together with their cluster. Request to move object into the zone
 * it is already in succeeds without changes. Returns RCC_SUCCESS, RCC_INCOMPATIBLE_OPERATION,
 * RCC_INVALID_ZONE_ID, RCC_ZONE_CHANGE_FORBIDDEN, or RCC_ADDRESS_IN_USE.
 */
uint32_t NXCORE_EXPORTABLE ChangeObjectZone(const shared_ptr<NetObj>& object, int32_t zoneUIN)
{
   int objectClass = object->getObjectClass();
   if ((objectClass != OBJECT_NODE) && (objectClass != OBJECT_CLUSTER))
      return RCC_INCOMPATIBLE_OPERATION;

   if (FindZoneByUIN(zoneUIN) == nullptr)
      return RCC_INVALID_ZONE_ID;

   LockGuard lockGuard(s_zoneChangeLock);

   if (object->getZoneUIN() == zoneUIN)
      return RCC_SUCCESS;

   if (objectClass == OBJECT_NODE)
   {
      Node& node = static_cast<Node&>(*object);
      if (node.getCluster() != nullptr)
         return RCC_ZONE_CHANGE_FORBIDDEN;
      if (!IsNodeAddressAvailableInZone(node, zoneUIN))
         return RCC_ADDRESS_IN_USE;
      node.changeZone(zoneUIN);
   }
   else
   {
      unique_ptr<SharedObjectArray<NetObj>> members = object->getChildren(OBJECT_NODE);
      for(int i = 0; i < members->size(); i++)
      {
         if (!IsNodeAddressAvailableInZone(static_cast<Node&>(*members->get(i)), zoneUIN))
            return RCC_ADDRESS_IN_USE;
      }
      static_cast<Cluster&>(*object).changeZone(zoneUIN);
   }

   nxlog_debug_tag(DEBUG_TAG_OBJECT_RELATIONS, 4, L"ChangeObjectZone: %s %s [%u] moved to zone %d",
      object->getObjectClassName(), object->getName(), object->getId(), zoneUIN);
   return RCC_SUCCESS;
}

/**
 * Find zone object by proxy node ID. Can be used to determine if given node is a proxy for any zone.
 */
shared_ptr<Zone> NXCORE_EXPORTABLE FindZoneByProxyId(uint32_t proxyId)
{
   return static_pointer_cast<Zone>(g_idxZoneByUIN.find(
      [proxyId] (NetObj *object) -> bool
      {
         return static_cast<Zone*>(object)->isProxyNode(proxyId);
      }));
}

/**
 * Find local management node ID
 */
uint32_t FindLocalMgmtNode()
{
	shared_ptr<NetObj> object = g_idxNodeById.find([](NetObj *object, void *context) -> bool { return static_cast<Node*>(object)->isLocalManagement(); }, nullptr);
	return (object != nullptr) ? object->getId() : 0;
}

/**
 * Interval between object load progress messages (milliseconds)
 */
#define OBJECT_LOAD_PROGRESS_INTERVAL  30000

/**
 * Time of last object load progress message
 */
static int64_t s_lastLoadProgressReport = 0;

/**
 * Template function for loading objects from database
 *
 * @param className    object class name
 * @param hdb          database handle
 * @param query        sets table and WHERE condition, if needed
 * @param index        clearing startup mode for specific object index
 * @param beforeInsert function called before object insertion in indexes
 * @param afterInsert  function called after object insertion in indexes
 */
template<typename T> static void LoadObjectsFromTable(const TCHAR *className, DB_HANDLE hdb, DB_STATEMENT *preparedStatements,
   const TCHAR *query, void (*beforeInsert)(const shared_ptr<T>& obj) = nullptr, void (*afterInsert)(const shared_ptr<T>& obj) = nullptr)
{
   TCHAR pluralName[64];
   _tcslcpy(pluralName, className, 64);
   size_t nameLength = _tcslen(pluralName);
   if (pluralName[nameLength - 1] == 'y')
      _tcscpy(&pluralName[nameLength - 1], _T("ies"));
   else if (_tcscmp(className, _T("chassis")))
      _tcscat(pluralName, _T("s"));
   nxlog_debug_tag(DEBUG_TAG_OBJECT_INIT, 2, _T("Loading %s..."), pluralName);
   DB_RESULT hResult = DBSelectFormatted(hdb, _T("SELECT id FROM %s"), query);
   if (hResult != nullptr)
   {
      int count = DBGetNumRows(hResult);
      for (int i = 0; i < count; i++)
      {
         int64_t now = GetMonotonicClockTime();
         if (now - s_lastLoadProgressReport >= OBJECT_LOAD_PROGRESS_INTERVAL)
         {
            nxlog_write_tag(NXLOG_INFO, DEBUG_TAG_OBJECT_INIT, _T("Loading %s (%d of %d done)"), pluralName, i, count);
            s_lastLoadProgressReport = now;
         }

         uint32_t id = DBGetFieldULong(hResult, i, 0);
         auto object = make_shared<T>();
         if (object->loadFromDatabase(hdb, id, preparedStatements))
         {
            // In case we need some logic before inserting object to indexes
            if (beforeInsert != nullptr)
            {
               beforeInsert(object);
            }

            // Insert into indexes
            NetObjInsert(object, false, false);

            // In case we need some logic after inserting object to indexes
            if (afterInsert != nullptr)
            {
               afterInsert(object);
            }
         }
         else     // Object load failed
         {
            object->destroy();
            nxlog_write_tag(NXLOG_ERROR, DEBUG_TAG_OBJECT_INIT, _T("Failed to load %s object with ID %u from database"), className, id);
         }
      }
      DBFreeResult(hResult);
   }
}

/**
 * Scheduled task for comments macros expansion
 */
void ExpandCommentMacrosTask(const shared_ptr<ScheduledTaskParameters> &parameters)
{
   nxlog_debug_tag(_T("obj.comments"), 2, _T("Updating all objects comments macros"));
   g_idxObjectById.forEach(
      [] (NetObj *object) -> EnumerationCallbackResult
      {
         object->expandCommentMacros();
         return _CONTINUE;
      });
   nxlog_debug_tag(_T("obj.comments"), 5, _T("Objects comments macros update complete"));
}

/**
 * Names of all existing database tables in lower case. Set only while LoadObjects() is running,
 * and can be nullptr even then if list of tables cannot be retrieved.
 */
static StringSet *s_startupTableNames = nullptr;

/**
 * Check for table existence. Table name must be in lower case. Uses list of tables read at the start of
 * object load if available, otherwise queries main database (caller's handle may point to cache database
 * during object load, so separate connection is used).
 */
bool IsDatabaseTableExist(const wchar_t *tableName)
{
   if (s_startupTableNames != nullptr)
      return s_startupTableNames->contains(tableName);
   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
   bool exists = (DBIsTableExist(hdb, tableName) == DBIsTableExist_Found);
   DBConnectionPoolReleaseConnection(hdb);
   return exists;
}

/**
 * Load objects from database at stratup
 */
bool LoadObjects()
{
   // Prevent objects to change it's modification flag
   g_modificationsLocked = true;

   // Load zone selector history
   wchar_t *uinHistory = ConfigReadCLOB(L"Objects.Zones.UINHistory", L"");
   StringList uinList = String::split(uinHistory, wcslen(uinHistory), L",");
   for(int i = 0; i < uinList.size(); i++)
   {
      wchar_t *eptr;
      int32_t uin = wcstol(uinList.get(i), &eptr, 10);
      if ((uin != 0) && (*eptr == 0))
         s_zoneUinSelectorHistory.put(uin);
   }
   MemFree(uinHistory);

   DB_HANDLE mainDB = DBConnectionPoolAcquireConnection();
   DB_HANDLE hdb = mainDB;
   DB_HANDLE cachedb = (g_flags & AF_CACHE_DB_ON_STARTUP) ? DBOpenInMemoryDatabase() : nullptr;
   if (cachedb != nullptr)
   {
      static const TCHAR *intColumns[] = { _T("condition_id"), _T("sequence_number"), _T("dci_id"), _T("node_id"), _T("dci_func"), _T("num_pols"),
                                           _T("dashboard_id"), _T("element_id"), _T("element_type"), _T("threshold_id"), _T("item_id"),
                                           _T("check_function"), _T("check_operation"), _T("sample_count"), _T("event_code"), _T("rearm_event_code"),
                                           _T("repeat_interval"), _T("current_state"), _T("current_severity"),
                                           _T("last_event_timestamp"), _T("table_id"), _T("flags"), _T("id"), _T("activation_event"),
                                           _T("deactivation_event"), _T("group_id"), _T("iface_id"), _T("vlan_id"), _T("object_id"),
                                           _T("asset_id"), _T("owner_id"), _T("radio_index"), _T("resource_id"), nullptr };

      nxlog_debug_tag(DEBUG_TAG_OBJECT_INIT, 1, _T("Caching object configuration tables"));
      bool success =
               DBCacheTable(cachedb, mainDB, _T("object_properties"), _T("object_id"), _T("*")) &&
               DBCacheTable(cachedb, mainDB, _T("object_custom_attributes"), _T("object_id,attr_name"), _T("*")) &&
               DBCacheTable(cachedb, mainDB, _T("object_urls"), _T("object_id,url_id"), _T("*")) &&
               DBCacheTable(cachedb, mainDB, _T("port_stop_list"), _T("object_id,id"), _T("*"), intColumns) &&
               DBCacheTable(cachedb, mainDB, _T("responsible_users"), _T("object_id,user_id"), _T("*")) &&
               DBCacheTable(cachedb, mainDB, _T("nodes"), _T("id"), _T("*")) &&
               DBCacheTable(cachedb, mainDB, _T("zones"), _T("id"), _T("*")) &&
               DBCacheTable(cachedb, mainDB, _T("zone_proxies"), _T("object_id,proxy_node"), _T("*")) &&
               DBCacheTable(cachedb, mainDB, _T("conditions"), _T("id"), _T("*")) &&
               DBCacheTable(cachedb, mainDB, _T("cond_dci_map"), _T("condition_id,sequence_number"), _T("*"), intColumns) &&
               DBCacheTable(cachedb, mainDB, _T("subnets"), _T("id"), _T("*")) &&
               DBCacheTable(cachedb, mainDB, _T("nsmap"), _T("subnet_id,node_id"), _T("*")) &&
               DBCacheTable(cachedb, mainDB, _T("racks"), _T("id"), _T("*")) &&
               DBCacheTable(cachedb, mainDB, _T("rack_passive_elements"), _T("id"), _T("*")) &&
               DBCacheTable(cachedb, mainDB, _T("physical_links"), _T("id"), _T("*")) &&
               DBCacheTable(cachedb, mainDB, _T("chassis"), _T("id"), _T("*")) &&
               DBCacheTable(cachedb, mainDB, _T("mobile_devices"), _T("id"), _T("*")) &&
               DBCacheTable(cachedb, mainDB, _T("sensors"), _T("id"), _T("*")) &&
               DBCacheTable(cachedb, mainDB, _T("facilities"), _T("id"), _T("*")) &&
               DBCacheTable(cachedb, mainDB, _T("power_domains"), _T("id"), _T("*")) &&
               DBCacheTable(cachedb, mainDB, _T("cooling_zones"), _T("id"), _T("*")) &&
               DBCacheTable(cachedb, mainDB, _T("rooms"), _T("id"), _T("*")) &&
               DBCacheTable(cachedb, mainDB, _T("room_passive_elements"), _T("id"), _T("*")) &&
               DBCacheTable(cachedb, mainDB, _T("access_points"), _T("id"), _T("*")) &&
               DBCacheTable(cachedb, mainDB, _T("radios"), _T("owner_id,radio_index,bssid"), _T("*"), intColumns) &&
               DBCacheTable(cachedb, mainDB, _T("interfaces"), _T("id"), _T("*"), intColumns) &&
               DBCacheTable(cachedb, mainDB, _T("interface_address_list"), _T("iface_id,ip_addr"), _T("*"), intColumns) &&
               DBCacheTable(cachedb, mainDB, _T("interface_vlan_list"), _T("iface_id,vlan_id"), _T("*"), intColumns) &&
               DBCacheTable(cachedb, mainDB, _T("network_services"), _T("id"), _T("*")) &&
               DBCacheTable(cachedb, mainDB, _T("vpn_connectors"), _T("id"), _T("*")) &&
               DBCacheTable(cachedb, mainDB, _T("vpn_connector_networks"), _T("vpn_id,ip_addr"), _T("*")) &&
               DBCacheTable(cachedb, mainDB, _T("clusters"), _T("id"), _T("*")) &&
               DBCacheTable(cachedb, mainDB, _T("cluster_members"), _T("cluster_id,node_id"), _T("*")) &&
               DBCacheTable(cachedb, mainDB, _T("cluster_sync_subnets"), _T("cluster_id,subnet_addr"), _T("*")) &&
               DBCacheTable(cachedb, mainDB, _T("cluster_resources"), _T("cluster_id,resource_id"), _T("*")) &&
               DBCacheTable(cachedb, mainDB, _T("templates"), _T("id"), _T("*")) &&
               DBCacheTable(cachedb, mainDB, _T("items"), _T("item_id"), _T("*")) &&
               DBCacheTable(cachedb, mainDB, _T("thresholds"), _T("threshold_id"), _T("*"), intColumns) &&
               DBCacheTable(cachedb, mainDB, _T("raw_dci_values"), _T("item_id"), _T("*")) &&
               DBCacheTable(cachedb, mainDB, _T("dc_tables"), _T("item_id"), _T("*")) &&
               DBCacheTable(cachedb, mainDB, _T("dc_table_columns"), _T("table_id,column_name"), _T("*"), intColumns) &&
               DBCacheTable(cachedb, mainDB, _T("dc_targets"), _T("id"), _T("*"), intColumns) &&
               DBCacheTable(cachedb, mainDB, _T("dct_thresholds"), _T("id"), _T("*"), intColumns) &&
               DBCacheTable(cachedb, mainDB, _T("dct_threshold_conditions"), _T("threshold_id,group_id,sequence_number"), _T("*")) &&
               DBCacheTable(cachedb, mainDB, _T("dct_threshold_instances"), _T("threshold_id,instance_id"), _T("*")) &&
               DBCacheTable(cachedb, mainDB, _T("dct_node_map"), _T("template_id,node_id"), _T("*"), intColumns) &&
               DBCacheTable(cachedb, mainDB, _T("dci_delete_list"), _T("node_id,dci_id"), _T("*")) &&
               DBCacheTable(cachedb, mainDB, _T("dci_schedules"), _T("item_id,schedule_id"), _T("*")) &&
               DBCacheTable(cachedb, mainDB, _T("dci_access"), _T("dci_id,user_id"), _T("*")) &&
               DBCacheTable(cachedb, mainDB, _T("ap_common"), _T("guid"), _T("*")) &&
               DBCacheTable(cachedb, mainDB, _T("network_maps"), _T("id"), _T("*")) &&
               DBCacheTable(cachedb, mainDB, _T("network_map_deleted_nodes"), _T("map_id,object_id"), _T("*")) &&
               DBCacheTable(cachedb, mainDB, _T("network_map_elements"), _T("map_id,element_id"), _T("*")) &&
               DBCacheTable(cachedb, mainDB, _T("network_map_links"), _T("map_id,link_id"), _T("*")) &&
               DBCacheTable(cachedb, mainDB, _T("network_map_seed_nodes"), _T("map_id,seed_node_id"), _T("*")) &&
               DBCacheTable(cachedb, mainDB, _T("node_components"), _T("node_id,component_index"), _T("*")) &&
               DBCacheTable(cachedb, mainDB, _T("node_snmp_agents"), _T("node_id,name"), _T("*"), intColumns) &&
               DBCacheTable(cachedb, mainDB, _T("object_containers"), _T("id"), _T("*"), intColumns) &&
               DBCacheTable(cachedb, mainDB, _T("ospf_areas"), _T("node_id,area_id"), _T("*"), intColumns) &&
               DBCacheTable(cachedb, mainDB, _T("ospf_neighbors"), _T("node_id,router_id,if_index,ip_address"), _T("*"), intColumns) &&
               DBCacheTable(cachedb, mainDB, L"link_layer_observations", L"node_id,sequence_number", L"*", intColumns) &&
               DBCacheTable(cachedb, mainDB, L"link_layer_neighbors", L"node_id,local_if_index", L"*", intColumns) &&
               DBCacheTable(cachedb, mainDB, _T("container_members"), _T("container_id,object_id"), _T("*"), intColumns) &&
               DBCacheTable(cachedb, mainDB, _T("dashboards"), _T("id"), _T("*"), intColumns) &&
               DBCacheTable(cachedb, mainDB, _T("dashboard_elements"), _T("dashboard_id,element_id"), _T("*"), intColumns) &&
               DBCacheTable(cachedb, mainDB, _T("dashboard_templates"), _T("id"), _T("*")) &&
               DBCacheTable(cachedb, mainDB, _T("dashboard_template_instances"), _T("dashboard_template_id,instance_object_id"), _T("*")) &&
               DBCacheTable(cachedb, mainDB, _T("dashboard_associations"), _T("object_id,dashboard_id"), _T("*"), intColumns) &&
               DBCacheTable(cachedb, mainDB, _T("business_service_checks"), _T("id"), _T("*"), intColumns) &&
               DBCacheTable(cachedb, mainDB, _T("business_services"), _T("id"), _T("*"), intColumns) &&
               DBCacheTable(cachedb, mainDB, _T("business_service_prototypes"), _T("id"), _T("*"), intColumns) &&
               DBCacheTable(cachedb, mainDB, _T("acl"), _T("object_id,user_id"), _T("*"), intColumns) &&
               DBCacheTable(cachedb, mainDB, _T("trusted_objects"), _T("object_id,trusted_object_id"), _T("*")) &&
               DBCacheTable(cachedb, mainDB, _T("auto_bind_target"), _T("object_id"), _T("*"), intColumns) &&
               DBCacheTable(cachedb, mainDB, _T("icmp_statistics"), _T("object_id,poll_target"), _T("*"), intColumns) &&
               DBCacheTable(cachedb, mainDB, _T("icmp_target_address_list"), _T("node_id,ip_addr"), _T("*"), intColumns) &&
               DBCacheTable(cachedb, mainDB, _T("software_inventory"), _T("node_id,package_id"), _T("*"), intColumns) &&
               DBCacheTable(cachedb, mainDB, _T("hardware_inventory"), _T("node_id,category,component_index"), _T("*"), intColumns) &&
               DBCacheTable(cachedb, mainDB, L"object_firmware", L"object_id,sequence_number", L"*", intColumns) &&
               DBCacheTable(cachedb, mainDB, _T("versionable_object"), _T("object_id"), _T("*"), intColumns) &&
               DBCacheTable(cachedb, mainDB, _T("pollable_objects"), _T("id"), _T("*"), intColumns) &&
               DBCacheTable(cachedb, mainDB, _T("cloud_domains"), _T("id"), _T("*"), intColumns) &&
               DBCacheTable(cachedb, mainDB, L"wireless_domains", L"id", L"*", intColumns) &&
               DBCacheTable(cachedb, mainDB, _T("resources"), _T("id"), _T("*"), intColumns) &&
               DBCacheTable(cachedb, mainDB, _T("traffic_observers"), _T("id"), _T("*"), intColumns) &&
               DBCacheTable(cachedb, mainDB, _T("observation_points"), _T("id"), _T("*"), intColumns) &&
               DBCacheTable(cachedb, mainDB, _T("resource_tags"), _T("resource_id,tag_key"), _T("*"), intColumns) &&
               DBCacheTable(cachedb, mainDB, _T("assets"), _T("id"), _T("*"), intColumns) &&
               DBCacheTable(cachedb, mainDB, _T("asset_properties"), _T("asset_id,attr_name"), _T("*"), intColumns);

      if (success)
      {
         hdb = cachedb;

         // create additional indexes
         DBQuery(cachedb, _T("CREATE INDEX idx_items_node_id ON items(node_id)"));
         DBQuery(cachedb, _T("CREATE INDEX idx_thresholds_item_id ON thresholds(item_id)"));
         DBQuery(cachedb, _T("CREATE INDEX idx_dc_tables_node_id ON dc_tables(node_id)"));
         DBQuery(cachedb, _T("CREATE INDEX idx_dct_thresholds_table_id ON dct_thresholds(table_id)"));
      }
   }

   // Read list of tables once, so that data collection targets do not have to query database for each performance data table
   StringList *tables = DBGetTableList(mainDB);
   if (tables != nullptr)
   {
      s_startupTableNames = new StringSet();
      s_startupTableNames->addAll(tables);
      delete tables;
   }
   else
   {
      nxlog_write_tag(NXLOG_WARNING, DEBUG_TAG_OBJECT_INIT, _T("Cannot get list of database tables, existence of performance data tables will be checked for each object"));
   }

   s_lastLoadProgressReport = GetMonotonicClockTime();

   DB_STATEMENT preparedStatements[LSI_MAX_VALUE];
   memset(preparedStatements, 0, sizeof(preparedStatements));

   // Load built-in object properties
   nxlog_debug_tag(DEBUG_TAG_OBJECT_INIT, 2, _T("Loading built-in object properties..."));
   g_entireNetwork->loadFromDatabase(hdb, preparedStatements);
   g_infrastructureServiceRoot->loadFromDatabase(hdb, preparedStatements);
   g_templateRoot->loadFromDatabase(hdb, preparedStatements);
	g_mapRoot->loadFromDatabase(hdb, preparedStatements);
	g_dashboardRoot->loadFromDatabase(hdb, preparedStatements);
   g_assetRoot->loadFromDatabase(hdb, preparedStatements);
	g_businessServiceRoot->loadFromDatabase(hdb, preparedStatements);

	// Switch indexes to startup mode
	g_idxObjectById.setStartupMode(true);
   g_idxSubnetById.setStartupMode(true);
	g_idxZoneByUIN.setStartupMode(true);
	g_idxNodeById.setStartupMode(true);
   g_idxAssetById.setStartupMode(true);
   g_idxCircuitById.setStartupMode(true);
	g_idxClusterById.setStartupMode(true);
   g_idxCollectorById.setStartupMode(true);
   g_idxFacilityById.setStartupMode(true);
   g_idxPowerDomainById.setStartupMode(true);
   g_idxCoolingZoneById.setStartupMode(true);
   g_idxRoomById.setStartupMode(true);
   g_idxRackById.setStartupMode(true);
	g_idxMobileDeviceById.setStartupMode(true);
	g_idxAccessPointById.setStartupMode(true);
	g_idxConditionById.setStartupMode(true);
	g_idxBusinessServicesById.setStartupMode(true);
	g_idxNetMapById.setStartupMode(true);
	g_idxChassisById.setStartupMode(true);
	g_idxSensorById.setStartupMode(true);

   // Load zones
   if (g_flags & AF_ENABLE_ZONING)
   {
      // Load (or create) default zone
      auto zone = make_shared<Zone>();
      zone->generateGuid();
      zone->loadFromDatabase(hdb, BUILTIN_OID_ZONE0, preparedStatements);
      NetObjInsert(zone, false, false);
      NetObj::linkObjects(g_entireNetwork, zone);

      // Load zones from database
      LoadObjectsFromTable<Zone>(_T("zone"), hdb, preparedStatements, _T("zones WHERE id<>4"), nullptr,
         [] (const shared_ptr<Zone>& zone)
         {
            if (!zone->isDeleted())
               NetObj::linkObjects(g_entireNetwork, zone);
         });
   }
   g_idxZoneByUIN.setStartupMode(false);

   // We should load conditions before nodes because
   // DCI cache size calculation uses information from condition objects
   LoadObjectsFromTable<ConditionObject>(_T("condition"), hdb, preparedStatements, _T("conditions"));
   g_idxConditionById.setStartupMode(false);

   if (IsZoningEnabled())
   {
      LoadObjectsFromTable<Subnet>(_T("subnet"), hdb, preparedStatements, _T("subnets"),
         [] (const shared_ptr<Subnet>& subnet)
         {
            if (!subnet->isDeleted())
            {
               shared_ptr<Zone> zone = FindZoneByUIN(subnet->getZoneUIN());
               if (zone != nullptr)
               {
                  NetObj::linkObjects(zone, subnet);
               }
            }
         });
   }
   else
   {
      LoadObjectsFromTable<Subnet>(_T("subnet"), hdb, preparedStatements, _T("subnets"),
         [] (const shared_ptr<Subnet>& subnet)
         {
            if (!subnet->isDeleted())
            {
               NetObj::linkObjects(g_entireNetwork, subnet);
            }
         });
   }
   g_idxSubnetById.setStartupMode(false);

   LoadObjectsFromTable<Rack>(_T("rack"), hdb, preparedStatements, _T("racks"));
   g_idxRackById.setStartupMode(false);
   LoadObjectsFromTable<Chassis>(_T("chassis"), hdb, preparedStatements, _T("chassis"));
   g_idxChassisById.setStartupMode(false);
   LoadObjectsFromTable<MobileDevice>(_T("mobile device"), hdb, preparedStatements, _T("mobile_devices"));
   g_idxMobileDeviceById.setStartupMode(false);
   LoadObjectsFromTable<Sensor>(_T("sensor"), hdb, preparedStatements, _T("sensors"));
   g_idxSensorById.setStartupMode(false);
   LoadObjectsFromTable<CloudDomain>(_T("cloud domain"), hdb, preparedStatements, _T("cloud_domains"));
   g_idxCloudDomainById.setStartupMode(false);
   LoadObjectsFromTable<Resource>(_T("resource"), hdb, preparedStatements, _T("resources"));
   g_idxResourceById.setStartupMode(false);
   LoadObjectsFromTable<TrafficObserver>(_T("traffic observer"), hdb, preparedStatements, _T("traffic_observers"));
   g_idxTrafficObserverById.setStartupMode(false);
   LoadObjectsFromTable<ObservationPoint>(_T("observation point"), hdb, preparedStatements, _T("observation_points"));
   g_idxObservationPointById.setStartupMode(false);

   LoadObjectsFromTable<Node>(_T("node"), hdb, preparedStatements, _T("nodes"), nullptr,
      IsZoningEnabled() ?
         [] (const shared_ptr<Node>& node)
         {
            shared_ptr<Zone> zone = FindZoneByProxyId(node->getId());
            if (zone != nullptr)
            {
               zone->updateProxyStatus(node, false);
            }
         }
      : static_cast<void (*)(const std::shared_ptr<Node>&)>(nullptr));
   g_idxNodeById.setStartupMode(false);

   LoadObjectsFromTable<WirelessDomain>(_T("wireless domain"), hdb, preparedStatements, _T("object_containers WHERE object_class=") AS_STRING(OBJECT_WIRELESSDOMAIN));
   LoadObjectsFromTable<AccessPoint>(_T("access point"), hdb, preparedStatements, _T("access_points"));
   g_idxAccessPointById.setStartupMode(false);
   LoadObjectsFromTable<Interface>(_T("interface"), hdb, preparedStatements, _T("interfaces"));
   LoadObjectsFromTable<NetworkService>(_T("network service"), hdb, preparedStatements, _T("network_services"));
   LoadObjectsFromTable<VPNConnector>(_T("VPN connector"), hdb, preparedStatements, _T("vpn_connectors"));
   LoadObjectsFromTable<Cluster>(_T("cluster"), hdb, preparedStatements, _T("clusters"));
   g_idxClusterById.setStartupMode(false);
   LoadObjectsFromTable<Collector>(_T("collector"), hdb, preparedStatements, _T("object_containers WHERE object_class=") AS_STRING(OBJECT_COLLECTOR));
   g_idxCollectorById.setStartupMode(false);
   LoadObjectsFromTable<Facility>(_T("facility"), hdb, preparedStatements, _T("facilities"));
   g_idxFacilityById.setStartupMode(false);
   LoadObjectsFromTable<PowerDomain>(_T("power domain"), hdb, preparedStatements, _T("power_domains"));
   g_idxPowerDomainById.setStartupMode(false);
   LoadObjectsFromTable<CoolingZone>(_T("cooling zone"), hdb, preparedStatements, _T("cooling_zones"));
   g_idxCoolingZoneById.setStartupMode(false);
   LoadObjectsFromTable<Room>(_T("room"), hdb, preparedStatements, _T("rooms"));
   g_idxRoomById.setStartupMode(false);
   LoadObjectsFromTable<Circuit>(_T("circuit"), hdb, preparedStatements, _T("object_containers WHERE object_class=") AS_STRING(OBJECT_CIRCUIT));
   g_idxCircuitById.setStartupMode(false);

   LoadObjectsFromTable<Asset>(_T("asset"), hdb, preparedStatements, _T("assets"));
   g_idxAssetById.setStartupMode(false);
   LoadObjectsFromTable<AssetGroup>(_T("asset group"), hdb, preparedStatements, _T("object_containers WHERE object_class=") AS_STRING(OBJECT_ASSETGROUP));

   LoadObjectsFromTable<Template>(_T("template"), hdb, preparedStatements, _T("templates"), nullptr, [](const shared_ptr<Template>& t) { t->calculateCompoundStatus(); });
   LoadObjectsFromTable<NetworkMap>(_T("network map"), hdb, preparedStatements, _T("network_maps"));
   g_idxNetMapById.setStartupMode(false);
   LoadObjectsFromTable<Container>(_T("container"), hdb, preparedStatements, _T("object_containers WHERE object_class=") AS_STRING(OBJECT_CONTAINER));
   LoadObjectsFromTable<TemplateGroup>(_T("template group"), hdb, preparedStatements, _T("object_containers WHERE object_class=") AS_STRING(OBJECT_TEMPLATEGROUP));
   LoadObjectsFromTable<NetworkMapGroup>(_T("map group"), hdb, preparedStatements, _T("object_containers WHERE object_class=") AS_STRING(OBJECT_NETWORKMAPGROUP));
   LoadObjectsFromTable<Dashboard>(_T("dashboard"), hdb, preparedStatements, _T("dashboards"));
   LoadObjectsFromTable<DashboardTemplate>(_T("dashboard templates"), hdb, preparedStatements, _T("dashboard_templates"));
   LoadObjectsFromTable<DashboardGroup>(_T("dashboard group"), hdb, preparedStatements, _T("object_containers WHERE object_class=") AS_STRING(OBJECT_DASHBOARDGROUP));
   LoadObjectsFromTable<BusinessService>(_T("business service"), hdb, preparedStatements, _T("object_containers WHERE object_class=") AS_STRING(OBJECT_BUSINESSSERVICE));
   LoadObjectsFromTable<BusinessServicePrototype>(_T("business service prototype"), hdb, preparedStatements, _T("object_containers WHERE object_class=") AS_STRING(OBJECT_BUSINESSSERVICEPROTO));

   g_idxBusinessServicesById.setStartupMode(false);
   g_idxObjectById.setStartupMode(false);

   // Free prepared statements used during object load
   for(int i = 0; i < LSI_MAX_VALUE; i++)
      DBFreeStatement(preparedStatements[i]);

	// Load custom object classes provided by modules
   CALL_ALL_MODULES(pfLoadObjects, ());

   delete_and_null(s_startupTableNames);

   // Execute post-load hooks on objects
   nxlog_debug_tag(DEBUG_TAG_OBJECT_INIT, 2, _T("Executing post-load object hooks..."));
	g_idxObjectById.forEach(
	   [] (NetObj *object) -> EnumerationCallbackResult
	   {
	      object->postLoad();
	      return _CONTINUE;
	   });

	// Link custom object classes provided by modules
   CALL_ALL_MODULES(pfLinkObjects, ());

   DBConnectionPoolReleaseConnection(mainDB);

   if (cachedb != nullptr)
      DBCloseInMemoryDatabase(cachedb);

   // Recalculate status for built-in objects
   g_entireNetwork->calculateCompoundStatus();
   g_infrastructureServiceRoot->calculateCompoundStatus();
   g_templateRoot->calculateCompoundStatus();
   g_mapRoot->calculateCompoundStatus();
   g_businessServiceRoot->calculateCompoundStatus();

   // Recalculate status for zone objects
   if (g_flags & AF_ENABLE_ZONING)
   {
		g_idxZoneByUIN.forEach(
		   [] (NetObj *object) -> EnumerationCallbackResult
		   {
		      object->calculateCompoundStatus();
		      return _CONTINUE;
		   });
   }

   return true;
}

/**
 * Activate object store (phase 2 of startup): everything beyond the read-only
 * object load - maintenance threads, DCI value caching and conditional fix-up
 * writes. In cluster mode LoadObjects() runs during passive bring-up while
 * this function runs at activation; in standalone mode they run back-to-back.
 */
void ActivateObjectStore()
{
   // Allow objects to change their modification flag
   g_modificationsLocked = false;

   // Prune custom attributes if required
   if (MetaDataReadInt32(_T("PruneCustomAttributes"), 0) > 0)
   {
      g_idxObjectById.forEach(
         [] (NetObj *object) -> EnumerationCallbackResult
         {
            object->pruneCustomAttributes();
            return _CONTINUE;
         });
      DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
      DBQuery(hdb, _T("DELETE FROM metadata WHERE var_name='PruneCustomAttributes'"));
      DBConnectionPoolReleaseConnection(hdb);
   }

   // Start DCI value cache loading thread
   ThreadCreate(CacheLoadingThread);

   // Start template update applying thread
   s_applyTemplateThread = ThreadCreateEx(ApplyTemplateThread);

   // Expand comments macros
   nxlog_debug_tag(_T("obj.comments"), 2, _T("Updating all objects comments macros"));
   g_idxObjectById.forEach(
      [] (NetObj *object) -> EnumerationCallbackResult
      {
         object->expandCommentMacros();
         return _CONTINUE;
      });

   // check links between assets and other objects
   g_idxAssetById.forEach(
      [] (NetObj *object) -> EnumerationCallbackResult
      {
         Asset *asset = static_cast<Asset*>(object);
         if (asset->getLinkedObjectId() != 0)
         {
             shared_ptr<NetObj> linkedObject = g_idxNodeById.get(asset->getLinkedObjectId());
             if (linkedObject == nullptr)
             {
                nxlog_debug_tag(DEBUG_TAG_OBJECT_INIT, 2, _T("Link between asset \"%s\" [%u] and non-existing object [%u] deleted"),
                   asset->getName(), asset->getId(), asset->getLinkedObjectId());
                asset->setLinkedObject(0, nullptr);
             }
             else if (!asset->isComponent() && (asset->getId() != linkedObject->getAssetId()))
             {
                nxlog_debug_tag(DEBUG_TAG_OBJECT_INIT, 2, _T("Invalid link between asset \"%s\" [%u] and object \"%s\" [%u] deleted (asset ID mismatch: [%u], expected [%u])"),
                   asset->getName(), asset->getId(), linkedObject->getName(), linkedObject->getId(), linkedObject->getAssetId(), asset->getId());
                asset->setLinkedObject(0, nullptr);
             }
             else if (asset->isComponent() && (linkedObject->getObjectClass() != OBJECT_NODE))
             {
                nxlog_debug_tag(DEBUG_TAG_OBJECT_INIT, 2, _T("Invalid link between asset \"%s\" [%u] and component of object \"%s\" [%u] deleted (object is not a node)"),
                   asset->getName(), asset->getId(), linkedObject->getName(), linkedObject->getId());
                asset->setLinkedObject(0, nullptr);
             }
          }
         return _CONTINUE;
       });
   g_idxObjectById.forEach(
      [] (NetObj *object) -> EnumerationCallbackResult
      {
         if (object->getAssetId() != 0)
         {
            shared_ptr<Asset> asset = static_pointer_cast<Asset>(g_idxAssetById.get(object->getAssetId()));
            if (asset == nullptr)
            {
               nxlog_debug_tag(DEBUG_TAG_OBJECT_INIT, 2, _T("Link between object \"%s\" [%u] and non-existing asset [%u] deleted"), object->getName(), object->getId(), object->getAssetId());
               object->setAssetId(0);
            }
            else if (asset->getLinkedObjectId() != object->getId())
            {
               nxlog_debug_tag(DEBUG_TAG_OBJECT_INIT, 2, _T("Invalid link between object \"%s\" [%u] and asset \"%s\" [%u] deleted (linked object ID mismatch: [%u], expected [%u])"),
                  object->getName(), object->getId(), asset->getName(), asset->getId(), asset->getLinkedObjectId(), object->getId());
               object->setAssetId(0);
            }
         }
         return _CONTINUE;
      });
}

/**
 * Cleanup objects before shutdown (only needed to eliminate false positives by leak detector)
 */
void CleanupObjects()
{
   g_idxObjectById.forEach(
      [] (NetObj *object) -> EnumerationCallbackResult
      {
         object->cleanup();
         return _CONTINUE;
      });
}

/**
 * Stop object maintenance threads
 */
void StopObjectMaintenanceThreads()
{
   g_templateUpdateQueue.put(INVALID_POINTER_VALUE);
   ThreadJoin(s_applyTemplateThread);
}

/**
 * Delete user or group from all objects' ACLs and responsible user lists
 */
void DeleteUserFromAllObjects(uint32_t userId)
{
	g_idxObjectById.forEach(
	   [userId] (NetObj *object) -> EnumerationCallbackResult
	   {
	      object->dropUserAccess(userId);
	      object->deleteResponsibleUser(userId, nullptr);
	      return _CONTINUE;
	   });
}

/**
 * Print object information
 */
static void PrintObjectInfo(ServerConsole *console, uint32_t objectId, const TCHAR *prefix)
{
   if (objectId == 0)
      return;

   shared_ptr<NetObj> object = FindObjectById(objectId);
   ConsolePrintf(console, _T("%s %s [%u]\n"), prefix, (object != nullptr) ? object->getName() : _T("<unknown>"), objectId);
}

/**
 * Print ICMP statistic for node's child object
 */
static void PrintInterfaceIcmpStatistic(ServerConsole *console, const Interface& iface)
{
   auto parentNode = iface.getParentNode();
   if (parentNode == nullptr)
      return;

   wchar_t target[MAX_OBJECT_NAME + 2];
   _sntprintf(target, MAX_OBJECT_NAME + 2, _T("N:%s"), iface.getName());
   uint32_t last, min, max, avg, loss, jitter;
   if (parentNode->getIcmpStatistics(target, &last, &min, &max, &avg, &loss, &jitter))
   {
      ConsolePrintf(console, _T("   ICMP statistics:\n"));
      ConsolePrintf(console, _T("      RTT last.........: %u ms\n"), last);
      ConsolePrintf(console, _T("      RTT min..........: %u ms\n"), min);
      ConsolePrintf(console, _T("      RTT max..........: %u ms\n"), max);
      ConsolePrintf(console, _T("      RTT average......: %u ms\n"), avg);
      ConsolePrintf(console, _T("      Jitter...........: %u ms\n"), jitter);
      ConsolePrintf(console, _T("      Packet loss......: %u\n"), loss);
   }
}

/**
 * Dump object information to console
 */
static void DumpObject(ServerConsole *console, const NetObj& object)
{
   ConsolePrintf(console, _T("\x1b[1mObject ID %d \"%s\"\x1b[0m\n")
                       _T("   Class=%s  Status=%s  IsModified=%d  IsDeleted=%d\n"),
                 object.getId(), object.getName(), object.getObjectClassName(),
                 GetStatusAsText(object.getStatus(), true),
                 object.isModified(), object.isDeleted());
   ConsolePrintf(console, _T("   Parents: <%s>\n   Children: <%s>\n"),
                 object.dbgGetParentList().cstr(), object.dbgGetChildList().cstr());

   TCHAR buffer[256];
   ConsolePrintf(console, _T("   Last change.........: %s\n"), FormatTimestamp(object.getTimeStamp(), buffer));

   if (object.isDataCollectionTarget())
   {
      ConsolePrintf(console, _T("   State flags.........: 0x%08x\n"), static_cast<const DataCollectionTarget&>(object).getState());
   }
   switch(object.getObjectClass())
   {
      case OBJECT_NODE:
         if (static_cast<const Node&>(object).isDecommissioned())
         {
            ConsolePrintf(console, _T("   Decommissioned......: YES\n"));
            ConsolePrintf(console, _T("   Decommissioned on...: %s\n"),
                     FormatTimestamp(static_cast<const Node&>(object).getDecommissionTime(), buffer));
         }
         ConsolePrintf(console, _T("   Primary IP..........: %s\n   Primary hostname....: %s\n   Capabilities........: ") UINT64X_FMT(_T("012")) _T(" (isSNMP=%d isAgent=%d isEIP=%d isBridge=%d isRouter=%d isMgmt=%d)\n   SNMP ObjectId.......: %s\n"),
                       static_cast<const Node&>(object).getIpAddress().toString(buffer),
                       static_cast<const Node&>(object).getPrimaryHostName().cstr(),
                       static_cast<const Node&>(object).getCapabilities(),
                       static_cast<const Node&>(object).isSNMPSupported(),
                       static_cast<const Node&>(object).isNativeAgent(),
                       static_cast<const Node&>(object).isEthernetIPSupported(),
                       static_cast<const Node&>(object).isBridge(),
                       static_cast<const Node&>(object).isRouter(),
                       static_cast<const Node&>(object).isLocalManagement(),
                       static_cast<const Node&>(object).getSNMPObjectId().toString().cstr());
         PrintObjectInfo(console, object.getAssignedZoneProxyId(false), _T("   Primary zone proxy..:"));
         PrintObjectInfo(console, object.getAssignedZoneProxyId(true), _T("   Backup zone proxy...:"));
         ConsolePrintf(console, _T("   ICMP polling........: %s\n"),
                  static_cast<const Node&>(object).isIcmpStatCollectionEnabled() ? _T("ON") : _T("OFF"));
         if (static_cast<const Node&>(object).isIcmpStatCollectionEnabled())
         {
            StringList *collectors = static_cast<const Node&>(object).getIcmpStatCollectors();
            for(int i = 0; i < collectors->size(); i++)
            {
               uint32_t last, min, max, avg, loss, jitter;
               if (static_cast<const Node&>(object).getIcmpStatistics(collectors->get(i), &last, &min, &max, &avg, &loss, &jitter))
               {
                  ConsolePrintf(console, _T("   ICMP statistics (%s):\n"), collectors->get(i));
                  ConsolePrintf(console, _T("      RTT last.........: %u ms\n"), last);
                  ConsolePrintf(console, _T("      RTT min..........: %u ms\n"), min);
                  ConsolePrintf(console, _T("      RTT max..........: %u ms\n"), max);
                  ConsolePrintf(console, _T("      RTT average......: %u ms\n"), avg);
                  ConsolePrintf(console, _T("      Jitter...........: %u ms\n"), jitter);
                  ConsolePrintf(console, _T("      Packet loss......: %u\n"), loss);
               }
            }
            delete collectors;
         }
         {
            shared_ptr<NetworkPath> path = static_cast<const Node&>(object).getLastKnownNetworkPath();
            if (path != nullptr)
            {
               console->print(_T("   Last known network path:\n"));
               path->print(console, 6);
            }
         }
         break;
      case OBJECT_SUBNET:
         ConsolePrintf(console, _T("   IP address..........: %s/%d\n"),
                  static_cast<const Subnet&>(object).getIpAddress().toString(buffer),
                  static_cast<const Subnet&>(object).getIpAddress().getMaskBits());
         break;
      case OBJECT_ACCESSPOINT:
         ConsolePrintf(console, _T("   MAC address.........: %s\n"), static_cast<const AccessPoint&>(object).getMacAddress().toString(buffer));
         ConsolePrintf(console, _T("   IP address..........: %s\n"), static_cast<const AccessPoint&>(object).getIpAddress().toString(buffer));
         break;
      case OBJECT_INTERFACE:
      {
         ConsolePrintf(console, _T("   MAC address.........: %s\n"), static_cast<const Interface&>(object).getMacAddress().toString(buffer));
         InetAddressList addrList = static_cast<const Interface&>(object).getIpAddressList();
         for(int n = 0; n < addrList.size(); n++)
         {
            InetAddress a = addrList.get(n);
            ConsolePrintf(console, _T("   IP address..........: %s/%d\n"), a.toString(buffer), a.getMaskBits());
         }
         ConsolePrintf(console, _T("   Interface index.....: %u\n"), static_cast<const Interface&>(object).getIfIndex());
         ConsolePrintf(console, _T("   Physical port.......: %s\n"), BooleanToString(static_cast<const Interface&>(object).isPhysicalPort()));
         if (static_cast<const Interface&>(object).isPhysicalPort())
         {
            ConsolePrintf(console, _T("   Physical location...: %s\n"),
                     static_cast<const Interface&>(object).getPhysicalLocation().toString(buffer, 256));
         }
         PrintInterfaceIcmpStatistic(console, static_cast<const Interface&>(object));
         break;
      }
      case OBJECT_TEMPLATE:
         ConsolePrintf(console, _T("   Version.............: %d\n"), static_cast<const Template&>(object).getVersion());
         break;
      case OBJECT_ZONE:
         ConsolePrintf(console, _T("   UIN.................: %d\n"),
                  static_cast<const Zone&>(object).getUIN());
         static_cast<const Zone&>(object).dumpState(console);
         break;
      case OBJECT_ASSET:
         ConsolePrintf(console, _T("   Linked object.......: %u\n"),
                  static_cast<const Asset&>(object).getLinkedObjectId());
         static_cast<const Asset&>(object).dumpProperties(console);
         break;
      case OBJECT_NETWORKMAP:
         ConsolePrintf(console, _T("   Map type............: %d\n"), static_cast<const NetworkMap&>(object).getMapType());
         ConsolePrintf(console, _T("   Update failed.......: %s\n"), BooleanToString(static_cast<const NetworkMap&>(object).isUpdateFailed()));
         break;
   }
}

/**
 * Dump objects to debug console
 */
void DumpObjects(ServerConsole *console, const TCHAR *filter)
{
   bool findById = false;
   if (filter != nullptr)
   {
      uuid guid = uuid::parse(filter);
      if (!guid.isNull())
      {
         findById = true;
         shared_ptr<NetObj> object = FindObjectByGUID(guid);
         if (object != nullptr)
         {
            DumpObject(console, *object);
         }
         else
         {
            console->printf(_T("Object with GUID %s not found\n"), filter);
         }
      }

      TCHAR *eptr;
      uint32_t id = _tcstol(filter, &eptr, 0);
      if ((id != 0) && (*eptr == 0))
      {
         findById = true;
         shared_ptr<NetObj> object = FindObjectById(id);
         if (object != nullptr)
         {
            DumpObject(console, *object);
         }
         else
         {
            console->printf(_T("Object with ID %u not found\n"), id);
         }
      }
   }

   if (!findById)
   {
      g_idxObjectById.forEach(
         [console, filter] (NetObj *object) -> EnumerationCallbackResult
         {
            if ((filter == nullptr) || MatchString(filter, object->getName(), false))
               DumpObject(console, *object);
            return _CONTINUE;
         });
   }
}

/**
 * Node of parent tree built by DumpObjectParentTree
 */
struct ParentTreeNode
{
   shared_ptr<NetObj> object;
   ObjectArray<ParentTreeNode> children;

   ParentTreeNode(const shared_ptr<NetObj>& o) : object(o), children(0, 8, Ownership::True) { }

   ParentTreeNode *findOrAddChild(const shared_ptr<NetObj>& o)
   {
      for(int i = 0; i < children.size(); i++)
         if (children.get(i)->object->getId() == o->getId())
            return children.get(i);
      auto child = new ParentTreeNode(o);
      children.add(child);
      return child;
   }
};

/**
 * Walk from given object up to top level objects and merge each discovered path (top level object first) into tree
 */
static void CollectParentPaths(const shared_ptr<NetObj>& object, SharedObjectArray<NetObj>& path, ParentTreeNode *root)
{
   // Protection against cyclic references
   for(int i = 0; i < path.size(); i++)
      if (path.get(i)->getId() == object->getId())
         return;

   path.add(object);
   unique_ptr<SharedObjectArray<NetObj>> parents = object->getParents();
   if (parents->isEmpty())
   {
      ParentTreeNode *node = root;
      for(int i = path.size() - 1; i >= 0; i--)
         node = node->findOrAddChild(path.getShared(i));
   }
   else
   {
      for(int i = 0; i < parents->size(); i++)
         CollectParentPaths(parents->getShared(i), path, root);
   }
   path.remove(path.size() - 1);
}

/**
 * Print parent tree to debug console. Top level objects (children of virtual root node)
 * are printed without tree markers; nested levels use same layout as configuration dump.
 */
static void PrintParentTree(ServerConsole *console, const ParentTreeNode *node, const String& prefix)
{
   for(int i = 0; i < node->children.size(); i++)
   {
      const ParentTreeNode *child = node->children.get(i);
      if (node->object == nullptr)
      {
         console->printf(_T("%s [%u]\n"), child->object->getName(), child->object->getId());
         PrintParentTree(console, child, prefix);
      }
      else
      {
         console->printf(_T("%s +- %s [%u]\n"), prefix.cstr(), child->object->getName(), child->object->getId());
         StringBuffer childPrefix(prefix);
         childPrefix.append((i == node->children.size() - 1) ? _T("    ") : _T(" |  "));
         PrintParentTree(console, child, childPrefix);
      }
   }
}

/**
 * Dump parent tree of given object (identified by ID or name) to debug console.
 * Tree is drawn from top level objects down to given object, so object appears
 * once for each path leading to it.
 */
void DumpObjectParentTree(ServerConsole *console, const TCHAR *objectSpec)
{
   shared_ptr<NetObj> object;
   TCHAR *eptr;
   uint32_t id = _tcstoul(objectSpec, &eptr, 0);
   if ((id != 0) && (*eptr == 0))
   {
      object = FindObjectById(id);
      if (object == nullptr)
      {
         console->printf(_T("Object with ID %u not found\n"), id);
         return;
      }
   }
   else
   {
      object = FindObjectByName(objectSpec);
      if (object == nullptr)
      {
         console->printf(_T("Object with name \"%s\" not found\n"), objectSpec);
         return;
      }
   }

   ParentTreeNode root{shared_ptr<NetObj>()};
   SharedObjectArray<NetObj> path(16, 16);
   CollectParentPaths(object, path, &root);
   PrintParentTree(console, &root, String());
   console->print(_T("\n"));
}

/**
 * Check is given object class is a valid parent class for other object
 * This function is used to check manually created bindings, so it won't
 * return TRUE for node -- subnet for example
 */
bool IsValidParentClass(int childClass, int parentClass)
{
   switch(parentClass)
   {
		case OBJECT_NETWORK:
			if ((childClass == OBJECT_ZONE) && (g_flags & AF_ENABLE_ZONING))
				return true;
         if ((childClass == OBJECT_SUBNET) && !(g_flags & AF_ENABLE_ZONING))
            return true;
			break;
      case OBJECT_SERVICEROOT:
      case OBJECT_CONTAINER:
      case OBJECT_COLLECTOR:
         if ((childClass == OBJECT_ACCESSPOINT) ||
             (childClass == OBJECT_CHASSIS) ||
             (childClass == OBJECT_CIRCUIT) ||
             (childClass == OBJECT_CLUSTER) ||
             (childClass == OBJECT_COLLECTOR) ||
             (childClass == OBJECT_CONDITION) ||
             (childClass == OBJECT_CONTAINER) ||
             (childClass == OBJECT_FACILITY) ||
             (childClass == OBJECT_MOBILEDEVICE) ||
             (childClass == OBJECT_NODE) ||
             (childClass == OBJECT_RACK) ||
             (childClass == OBJECT_ROOM) ||
             (childClass == OBJECT_SENSOR) ||
             (childClass == OBJECT_SUBNET) ||
             (childClass == OBJECT_WIRELESSDOMAIN) ||
             (childClass == OBJECT_CLOUDDOMAIN) ||
             (childClass == OBJECT_RESOURCE) ||
             (childClass == OBJECT_TRAFFICOBSERVER))
            return true;
         break;
      case OBJECT_CIRCUIT:
         if (childClass == OBJECT_INTERFACE)
            return true;
         break;
      case OBJECT_FACILITY:
         if ((childClass == OBJECT_CHASSIS) ||
             (childClass == OBJECT_CLUSTER) ||
             (childClass == OBJECT_CONTAINER) ||
             (childClass == OBJECT_COOLINGZONE) ||
             (childClass == OBJECT_NODE) ||
             (childClass == OBJECT_POWERDOMAIN) ||
             (childClass == OBJECT_RACK) ||
             (childClass == OBJECT_ROOM) ||
             (childClass == OBJECT_SENSOR))
            return true;
         break;
      case OBJECT_POWERDOMAIN:
         if ((childClass == OBJECT_CHASSIS) ||
             (childClass == OBJECT_CLUSTER) ||
             (childClass == OBJECT_NODE) ||
             (childClass == OBJECT_POWERDOMAIN) ||
             (childClass == OBJECT_RACK) ||
             (childClass == OBJECT_SENSOR))
            return true;
         break;
      case OBJECT_COOLINGZONE:
         if ((childClass == OBJECT_CHASSIS) ||
             (childClass == OBJECT_CLUSTER) ||
             (childClass == OBJECT_COOLINGZONE) ||
             (childClass == OBJECT_NODE) ||
             (childClass == OBJECT_RACK) ||
             (childClass == OBJECT_SENSOR))
            return true;
         break;
      case OBJECT_ROOM:
         if ((childClass == OBJECT_CHASSIS) ||
             (childClass == OBJECT_NODE) ||
             (childClass == OBJECT_RACK) ||
             (childClass == OBJECT_SENSOR))
            return true;
         break;
      case OBJECT_CHASSIS:
         if (childClass == OBJECT_NODE)
            return true;
         break;
      case OBJECT_RACK:
         if ((childClass == OBJECT_CHASSIS) ||
             (childClass == OBJECT_NODE))
            return true;
         break;
      case OBJECT_TEMPLATEROOT:
      case OBJECT_TEMPLATEGROUP:
         if ((childClass == OBJECT_TEMPLATEGROUP) || (childClass == OBJECT_TEMPLATE))
            return true;
         break;
      case OBJECT_TEMPLATE:
         if ((childClass == OBJECT_ACCESSPOINT) ||
             (childClass == OBJECT_CHASSIS) ||
             (childClass == OBJECT_CIRCUIT) ||
             (childClass == OBJECT_CLUSTER) ||
             (childClass == OBJECT_COLLECTOR) ||
             (childClass == OBJECT_COOLINGZONE) ||
             (childClass == OBJECT_FACILITY) ||
             (childClass == OBJECT_POWERDOMAIN) ||
             (childClass == OBJECT_NODE) ||
             (childClass == OBJECT_MOBILEDEVICE) ||
             (childClass == OBJECT_RACK) ||
             (childClass == OBJECT_ROOM) ||
             (childClass == OBJECT_SENSOR) ||
             (childClass == OBJECT_CLOUDDOMAIN) ||
             (childClass == OBJECT_RESOURCE) ||
             (childClass == OBJECT_TRAFFICOBSERVER) ||
             (childClass == OBJECT_OBSERVATIONPOINT))
            return true;
         break;
      case OBJECT_NETWORKMAPROOT:
      case OBJECT_NETWORKMAPGROUP:
         if ((childClass == OBJECT_NETWORKMAPGROUP) || (childClass == OBJECT_NETWORKMAP))
            return true;
         break;
      case OBJECT_DASHBOARDROOT:
      case OBJECT_DASHBOARDGROUP:
         if ((childClass == OBJECT_DASHBOARDGROUP) || (childClass == OBJECT_DASHBOARD) || (childClass == OBJECT_DASHBOARDTEMPLATE))
            return true;
         break;
      case OBJECT_DASHBOARD:
         if ((childClass == OBJECT_DASHBOARDGROUP) || (childClass == OBJECT_DASHBOARD))
            return true;
         break;
      case OBJECT_NODE:
         if ((childClass == OBJECT_INTERFACE) ||
             (childClass == OBJECT_NETWORKSERVICE) ||
             (childClass == OBJECT_VPNCONNECTOR))
            return true;
         break;
      case OBJECT_CLUSTER:
         if (childClass == OBJECT_NODE)
            return true;
         break;
      case OBJECT_ASSETROOT:
      case OBJECT_ASSETGROUP:
         if ((childClass == OBJECT_ASSETGROUP) || (childClass == OBJECT_ASSET))
            return true;
         break;
		case OBJECT_BUSINESSSERVICEROOT:
      case OBJECT_BUSINESSSERVICE:
			if ((childClass == OBJECT_BUSINESSSERVICE) || (childClass == OBJECT_BUSINESSSERVICEPROTO))
            return true;
         break;
      case OBJECT_WIRELESSDOMAIN:
         if ((childClass == OBJECT_ACCESSPOINT) || (childClass == OBJECT_NODE))
            return true;
         break;
      case OBJECT_CLOUDDOMAIN:
         if (childClass == OBJECT_RESOURCE)
            return true;
         break;
      case OBJECT_RESOURCE:
         if (childClass == OBJECT_RESOURCE)
            return true;
         break;
      case OBJECT_TRAFFICOBSERVER:
         if (childClass == OBJECT_OBSERVATIONPOINT)
            return true;
         break;
      case OBJECT_ZONE:
         if ((childClass == OBJECT_SUBNET) && (g_flags & AF_ENABLE_ZONING))
            return true;
         break;
      case -1:    // Creating object without parent
         if (childClass == OBJECT_NODE)
            return true;   // OK only for nodes, because parent subnet will be created automatically
         break;
   }

   // Additional check by loaded modules
   ENUMERATE_MODULES(pfIsValidParentClass)
	{
      if (CURRENT_MODULE.pfIsValidParentClass(childClass, parentClass))
         return true;	// accepted by module
	}

   return false;
}

/**
 * Validate binding of existing child object to parent object: class compatibility
 * (IsValidParentClass), loop check (parent must not be the child itself or one of its descendants),
 * then object-specific hierarchy rules (NetObj::validateParent). If replacedParent is not null,
 * binding is part of object move and hierarchy rules treat replacedParent as already removed.
 * Returns RCC_SUCCESS if binding is allowed, RCC_INCOMPATIBLE_OPERATION for class mismatch,
 * RCC_OBJECT_LOOP if binding would create a loop, or RCC_OBJECT_HIERARCHY_VIOLATION when
 * object-specific rules reject it.
 */
uint32_t NXCORE_EXPORTABLE ValidateObjectBinding(const NetObj& child, const NetObj& parent, const NetObj *replacedParent)
{
   if (!IsValidParentClass(child.getObjectClass(), parent.getObjectClass()))
      return RCC_INCOMPATIBLE_OPERATION;
   if ((child.getId() == parent.getId()) || child.isChild(parent.getId()))
      return RCC_OBJECT_LOOP;
   return child.validateParent(parent, replacedParent);
}

/**
 * Check if zone is referenced by objects that are not zone members (wireless domains, traffic observers, observation points)
 */
static bool IsZoneReferenced(int32_t zoneUIN)
{
   shared_ptr<NetObj> object = g_idxObjectById.find(
      [zoneUIN] (NetObj *object) -> bool
      {
         int objectClass = object->getObjectClass();
         return ((objectClass == OBJECT_WIRELESSDOMAIN) || (objectClass == OBJECT_TRAFFICOBSERVER) || (objectClass == OBJECT_OBSERVATIONPOINT)) &&
                !object->isDeleted() && (object->getZoneUIN() == zoneUIN);
      });
   if (object == nullptr)
      return false;
   nxlog_debug_tag(DEBUG_TAG_OBJECT_LIFECYCLE, 5, L"IsZoneReferenced: zone %d is referenced by %s %s [%u]",
      zoneUIN, object->getObjectClassName(), object->getName(), object->getId());
   return true;
}

/**
 * Validate that object can be deleted. Access rights are not checked - caller is responsible for that.
 * Returns RCC_SUCCESS if deletion is allowed, RCC_ACCESS_DENIED for built-in objects (like "Entire Network"),
 * RCC_ZONE_NOT_EMPTY for non-empty zone, RCC_ZONE_IN_USE for zone referenced by wireless domain, traffic observer,
 * or observation point, or RCC_ASSET_IS_LINKED for linked asset when Objects.Assets.AllowDeleteIfLinked is not set.
 */
uint32_t NXCORE_EXPORTABLE ValidateObjectDeletion(const NetObj& object)
{
   uint32_t rcc;
   if (object.getId() < 10)
      rcc = RCC_ACCESS_DENIED;
   else if ((object.getObjectClass() == OBJECT_ZONE) && !object.isEmpty())
      rcc = RCC_ZONE_NOT_EMPTY;
   else if ((object.getObjectClass() == OBJECT_ZONE) && IsZoneReferenced(static_cast<const Zone&>(object).getUIN()))
      rcc = RCC_ZONE_IN_USE;
   else if ((object.getObjectClass() == OBJECT_ASSET) && !ConfigReadBoolean(L"Objects.Assets.AllowDeleteIfLinked", false) &&
            (static_cast<const Asset&>(object).getLinkedObjectId() != 0))
      rcc = RCC_ASSET_IS_LINKED;
   else
      return RCC_SUCCESS;

   nxlog_debug_tag(DEBUG_TAG_OBJECT_LIFECYCLE, 5, L"ValidateObjectDeletion: deletion of %s %s [%u] rejected (RCC=%u)",
      object.getObjectClassName(), object.getName(), object.getId(), rcc);
   return rcc;
}

/**
 * Check if given class is a valid taget for asset link
 */
bool NXCORE_EXPORTABLE IsValidAssetLinkTargetClass(int objectClass)
{
   return (objectClass == OBJECT_ACCESSPOINT) ||
          (objectClass == OBJECT_CHASSIS) ||
          (objectClass == OBJECT_MOBILEDEVICE) ||
          (objectClass == OBJECT_NODE) ||
          (objectClass == OBJECT_RACK) ||
          (objectClass == OBJECT_SENSOR);
}

/**
 * Update interface index when IP address changes
 */
void UpdateInterfaceIndex(const InetAddress& oldIpAddr, const InetAddress& newIpAddr, const shared_ptr<Interface>& iface)
{
	if (IsZoningEnabled())
	{
		shared_ptr<Zone> zone = FindZoneByUIN(iface->getZoneUIN());
		if (zone != nullptr)
		{
			zone->updateInterfaceIndex(oldIpAddr, newIpAddr, iface);
		}
		else
		{
			nxlog_debug(1, _T("UpdateInterfaceIndex: Cannot find zone object for interface %s [%u] (zone UIN %u)"),
			         iface->getName(), iface->getId(), iface->getZoneUIN());
		}
	}
	else
	{
      g_idxInterfaceByAddr.remove(oldIpAddr);
      g_idxInterfaceByAddr.put(newIpAddr, iface);
	}
}

/**
 * Update node index when IP address changes
 */
void UpdateNodeIndex(const InetAddress& oldIpAddr, const InetAddress& newIpAddr, const shared_ptr<Node>& node)
{
   if (IsZoningEnabled())
   {
      shared_ptr<Zone> zone = FindZoneByUIN(node->getZoneUIN());
      if (zone != nullptr)
      {
         zone->updateNodeIndex(oldIpAddr, newIpAddr, node);
      }
      else
      {
         nxlog_debug(1, _T("UpdateNodeIndex: Cannot find zone object for node %s [%u] (zone UIN %u)"),
                  node->getName(), node->getId(), node->getZoneUIN());
      }
   }
   else
   {
      g_idxNodeByAddr.remove(oldIpAddr);
      g_idxNodeByAddr.put(newIpAddr, node);
   }
}

/**
 * Calculate propagated status for object using default algorithm
 */
int DefaultPropagatedStatus(int iObjectStatus)
{
   int iStatus;

   switch(m_iStatusPropAlg)
   {
      case SA_PROPAGATE_UNCHANGED:
         iStatus = iObjectStatus;
         break;
      case SA_PROPAGATE_FIXED:
         iStatus = ((iObjectStatus > STATUS_NORMAL) && (iObjectStatus < STATUS_UNKNOWN)) ? m_iFixedStatus : iObjectStatus;
         break;
      case SA_PROPAGATE_RELATIVE:
         if ((iObjectStatus > STATUS_NORMAL) && (iObjectStatus < STATUS_UNKNOWN))
         {
            iStatus = iObjectStatus + m_iStatusShift;
            if (iStatus < 0)
               iStatus = 0;
            if (iStatus > STATUS_CRITICAL)
               iStatus = STATUS_CRITICAL;
         }
         else
         {
            iStatus = iObjectStatus;
         }
         break;
      case SA_PROPAGATE_TRANSLATED:
         if ((iObjectStatus > STATUS_NORMAL) && (iObjectStatus < STATUS_UNKNOWN))
         {
            iStatus = m_iStatusTranslation[iObjectStatus - 1];
         }
         else
         {
            iStatus = iObjectStatus;
         }
         break;
      default:
         iStatus = STATUS_UNKNOWN;
         break;
   }
   return iStatus;
}

/**
 * Get default data for status calculation
 */
int GetDefaultStatusCalculation(int *pnSingleThreshold, int **ppnThresholds)
{
   *pnSingleThreshold = m_iStatusSingleThreshold;
   *ppnThresholds = m_iStatusThresholds;
   return m_iStatusCalcAlg;
}

/**
 * Returns true if object of given class can be event source. This is a broader test than virtual method
 * NetObj::isEventSource() - it also covers classes that never generate events on their own but still can
 * own rows in event log and alarm table (like containers, that can be used as event source by scripts).
 */
bool NXCORE_EXPORTABLE IsEventSource(int objectClass)
{
   return (objectClass == OBJECT_NODE) ||
          (objectClass == OBJECT_ACCESSPOINT) ||
          (objectClass == OBJECT_BUSINESSSERVICE) ||
          (objectClass == OBJECT_CHASSIS) ||
          (objectClass == OBJECT_CIRCUIT) ||
          (objectClass == OBJECT_CLOUDDOMAIN) ||
          (objectClass == OBJECT_CLUSTER) ||
          (objectClass == OBJECT_COLLECTOR) ||
          (objectClass == OBJECT_CONTAINER) ||
          (objectClass == OBJECT_COOLINGZONE) ||
          (objectClass == OBJECT_FACILITY) ||
          (objectClass == OBJECT_POWERDOMAIN) ||
          (objectClass == OBJECT_ROOM) ||
          (objectClass == OBJECT_MOBILEDEVICE) ||
          (objectClass == OBJECT_OBSERVATIONPOINT) ||
          (objectClass == OBJECT_RACK) ||
          (objectClass == OBJECT_RESOURCE) ||
          (objectClass == OBJECT_SENSOR) ||
          (objectClass == OBJECT_TRAFFICOBSERVER);
}

/**
 * Check if object1 is parent of object2 (also indirect parent)
 */
bool NXCORE_EXPORTABLE IsParentObject(uint32_t object1, uint32_t object2)
{
   shared_ptr<NetObj> p = FindObjectById(object2);
   return (p != nullptr) ? p->isParent(object1) : false;
}

/**
 * Callback data for CreateObjectAccessSnapshot
 */
struct CreateObjectAccessSnapshot_CallbackData
{
   uint32_t userId;
   StructArray<ACL_ELEMENT> *accessList;
};

/**
 * Callback for CreateObjectAccessSnapshot
 */
static EnumerationCallbackResult CreateObjectAccessSnapshot_Callback(NetObj *object, void *arg)
{
   CreateObjectAccessSnapshot_CallbackData *data = (CreateObjectAccessSnapshot_CallbackData *)arg;
   uint64_t accessRights = object->getUserRights(data->userId);
   if (accessRights != 0)
   {
      ACL_ELEMENT e;
      e.userId = object->getId();
      e.accessRights = accessRights;
      data->accessList->add(&e);
   }
   return _CONTINUE;
}

/**
 * Create access snapshot for given user and object class
 */
bool NXCORE_EXPORTABLE CreateObjectAccessSnapshot(uint32_t userId, int objClass)
{
   ObjectIndex *index = GetObjectIndexByClass(objClass);

   StructArray<ACL_ELEMENT> accessList;
   CreateObjectAccessSnapshot_CallbackData data;
   data.userId = userId;
   data.accessList = &accessList;
   index->forEach(CreateObjectAccessSnapshot_Callback, &data);

   bool success = false;
   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
   if (DBBegin(hdb))
   {
      success = ExecuteQueryOnObject(hdb, userId, _T("DELETE FROM object_access_snapshot WHERE user_id=?"));
      if (success && (accessList.size() > 0))
      {
         DB_STATEMENT hStmt = DBPrepare(hdb, _T("INSERT INTO object_access_snapshot (user_id,object_id,access_rights) VALUES (?,?,?)"), accessList.size() > 1);
         if (hStmt != nullptr)
         {
            DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, userId);
            for(int i = 0; (i < accessList.size()) && success; i++)
            {
               auto e = accessList.get(i);
               DBBind(hStmt, 2, DB_SQLTYPE_INTEGER, e->userId);
               DBBind(hStmt, 3, DB_SQLTYPE_BIGINT, static_cast<int64_t>(e->accessRights));
               success = DBExecute(hStmt);
            }
            DBFreeStatement(hStmt);
         }
         else
         {
            success = false;
         }
      }
      if (success)
         DBCommit(hdb);
      else
         DBRollback(hdb);
   }
   DBConnectionPoolReleaseConnection(hdb);
   return success;
}

/**
 * Node dependency check data
 */
struct NodeDependencyCheckData
{
   uint32_t nodeId;
   StructArray<DependentNode> *dependencies;
};

/**
 * Node dependency check callback
 */
static EnumerationCallbackResult NodeDependencyCheckCallback(NetObj *object, void *context)
{
   NodeDependencyCheckData *d = static_cast<NodeDependencyCheckData*>(context);
   Node *node = static_cast<Node*>(object);

   uint32_t type = 0;
   if (node->getEffectiveAgentProxy() == d->nodeId)
      type |= NODE_DEP_AGENT_PROXY;
   if (node->getEffectiveSnmpProxy() == d->nodeId)
      type |= NODE_DEP_SNMP_PROXY;
   if (node->getEffectiveIcmpProxy() == d->nodeId)
      type |= NODE_DEP_ICMP_PROXY;
   if (node->isDataCollectionSource(d->nodeId))
      type |= NODE_DEP_DC_SOURCE;

   if (type != 0)
   {
      DependentNode dn;
      dn.nodeId = node->getId();
      dn.dependencyType = type;
      d->dependencies->add(&dn);
   }

   return _CONTINUE;
}

/**
 * Get dependent nodes
 */
unique_ptr<StructArray<DependentNode>> GetNodeDependencies(uint32_t nodeId)
{
   NodeDependencyCheckData data;
   data.nodeId = nodeId;
   data.dependencies = new StructArray<DependentNode>();
   g_idxNodeById.forEach(NodeDependencyCheckCallback, &data);
   return unique_ptr<StructArray<DependentNode>>(data.dependencies);
}

/**
 * Callback for cleaning expired DCI data on node
 */
static EnumerationCallbackResult ResetPollTimers(NetObj *object, void *data)
{
   if (object->isPollable())
      object->getAsPollable()->resetPollTimers();
   return _CONTINUE;
}

/**
 * Reset poll timers for all nodes
 */
void ResetObjectPollTimers(const shared_ptr<ScheduledTaskParameters>& parameters)
{
   nxlog_debug_tag(_T("poll.system"), 2, _T("Resetting object poll timers"));
   g_idxObjectById.forEach(ResetPollTimers, nullptr);
}

#if WITH_PRIVATE_EXTENSIONS || (defined(_WIN32) && !defined(WIN32_UNRESTRICTED_BUILD))

/**
 * Default managed node limit for builds without a valid node-count license
 */
#define DEFAULT_NODE_LIMIT 250

/**
 * Minimum interval (in seconds) between two license re-reads from the database.
 * License keys can be added at runtime, so the limit is re-evaluated on demand
 * (when node creation is about to be blocked) in addition to startup, housekeeping
 * and the hourly enforcement task. This throttle keeps a burst of blocked node
 * creations (e.g. during network discovery) from re-decoding all license keys on
 * every attempt, while still letting a newly added license take effect quickly.
 */
#define LICENSE_RECHECK_INTERVAL 60

/**
 * Cached effective managed node limit (0x7fffffff means unlimited). Read lock-free
 * by GetMaxAllowedNodeCount(); updated only by CheckNodeCountRestrictions() under
 * s_licenseCheckLock.
 */
static int s_maxNodeCount = DEFAULT_NODE_LIMIT;
static bool s_licenseChecked = false;
static time_t s_lastLicenseCheck = 0;
static Mutex s_licenseCheckLock(MutexType::FAST);

/**
 * Unmanage nodes that exceed node limit
 */
static void UnmanageExtraNodes()
{
   // Re-read license keys so a license added at runtime lifts the limit within the hour
   CheckNodeCountRestrictions();

   int maxNodes = GetMaxAllowedNodeCount();
   if (g_idxNodeById.size() > static_cast<uint32_t>(maxNodes))
   {
      int count = 0;
      g_idxNodeById.forEach(
         [&count, maxNodes](NetObj *node) -> EnumerationCallbackResult
         {
            if (node->getStatus() != STATUS_UNMANAGED)
            {
               count++;
               if (count > maxNodes)
               {
                  node->setMgmtStatus(false);
                  nxlog_write_tag(NXLOG_WARNING, _T("licensing"), _T("Node \"%s\" [%u] set to unmanaged state because limit of number of managed nodes is exceeded"), node->getName(), node->getId());
               }
            }
            return _CONTINUE;
         });
   }

   // Schedule next run in 1 hour
   ThreadPoolScheduleRelative(g_mainThreadPool, 3600000, UnmanageExtraNodes);
}

#endif

/**
 * Check restrictions on node count. Re-reads license keys from the database and
 * updates the cached limit and AF_UNLIMITED_NODES flag, so that license keys added
 * at runtime take effect without a server restart. Safe to call repeatedly; database
 * reads are throttled to at most once per LICENSE_RECHECK_INTERVAL seconds. Licensing
 * is only relaxed at runtime, never tightened - AF_UNLIMITED_NODES is set but never
 * cleared, and nodes already unmanaged because of a previous limit stay unmanaged.
 */
void CheckNodeCountRestrictions()
{
#if WITH_PRIVATE_EXTENSIONS || (defined(_WIN32) && !defined(WIN32_UNRESTRICTED_BUILD))
   LockGuard lockGuard(s_licenseCheckLock);

   time_t now = time(nullptr);
   if (s_licenseChecked && (now - s_lastLicenseCheck < LICENSE_RECHECK_INTERVAL))
      return;
   s_lastLicenseCheck = now;

   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
   int enterpriseEditionCount = CountLicensesForProduct(hdb, "NXEE");
#if defined(_WIN32) && !WITH_PRIVATE_EXTENSIONS
   bool unrestrictedWindowsBuild = (CountLicensesForProduct(hdb, "WINEXT") > 0);
#endif
   DBConnectionPoolReleaseConnection(hdb);

   int maxNodes;
   if (enterpriseEditionCount > 0)
   {
      maxNodes = enterpriseEditionCount;
   }
#if defined(_WIN32) && !WITH_PRIVATE_EXTENSIONS
   else if (unrestrictedWindowsBuild)
   {
      maxNodes = 0x7fffffff;
   }
#endif
   else
   {
      maxNodes = DEFAULT_NODE_LIMIT;
   }

   bool changed = !s_licenseChecked || (maxNodes != s_maxNodeCount);
   if (maxNodes == 0x7fffffff)
      InterlockedOr64(&g_flags, AF_UNLIMITED_NODES);
   s_maxNodeCount = maxNodes;

   if (changed)
   {
      if (maxNodes == 0x7fffffff)
         nxlog_write_tag(NXLOG_INFO, _T("licensing"), _T("Number of managed nodes is not restricted"));
      else
         nxlog_write_tag(NXLOG_INFO, _T("licensing"), _T("Number of managed nodes restricted to %d"), maxNodes);
   }

   // Start enforcement task on first (startup) check whenever a finite limit is in effect,
   // including enterprise installations with a finite node-count license. The task unmanages
   // extra nodes and then re-schedules itself to run every hour, re-reading the license each
   // time and lifting the restriction if a license is added later. It is dispatched to the
   // thread pool rather than called inline to avoid re-entering s_licenseCheckLock.
   if (!s_licenseChecked && (maxNodes != 0x7fffffff))
      ThreadPoolExecute(g_mainThreadPool, UnmanageExtraNodes);

   s_licenseChecked = true;
#else
   if (!(g_flags & AF_UNLIMITED_NODES))
   {
      nxlog_write_tag(NXLOG_INFO, _T("licensing"), _T("Number of managed nodes is not restricted"));
      InterlockedOr64(&g_flags, AF_UNLIMITED_NODES);
   }
#endif
}

/**
 * Get maximum allowed number of managed nodes
 */
int GetMaxAllowedNodeCount()
{
   if (g_flags & AF_UNLIMITED_NODES)
      return 0x7fffffff;

#if WITH_PRIVATE_EXTENSIONS || (defined(_WIN32) && !defined(WIN32_UNRESTRICTED_BUILD))
   return s_maxNodeCount;
#else
   return 0x7fffffff;
#endif
}

/**
 * Bind or unbind a child object to/from a parent object. Shared implementation
 * used by both the NXCP client session handler and the WebAPI binding endpoints.
 * Validates parent/child class compatibility, handles template exclusion groups
 * and template/cluster specific bind/unbind side effects, performs the actual
 * link/unlink, recalculates compound status, and writes audit log entries on
 * success. The caller is responsible for access control checks. When the result
 * is RCC_TEMPLATE_EXCLUSION_CONFLICT the name of the conflicting template is
 * returned via conflictingTemplateName.
 */
uint32_t NXCORE_EXPORTABLE ChangeObjectBinding(const shared_ptr<NetObj>& parent, const shared_ptr<NetObj>& child, bool bind,
      bool forceApply, bool removeDataCollection, GenericClientSession *session, SharedString *conflictingTemplateName)
{
   // Parent object should be container or service root,
   // or template group/root for templates and template groups
   // For unbind, it can also be template or cluster
   if (bind)
   {
      uint32_t rcc = ValidateObjectBinding(*child, *parent);
      if (rcc != RCC_SUCCESS)
         return rcc;
   }
   else if (!IsValidParentClass(child->getObjectClass(), parent->getObjectClass()))
   {
      return RCC_INCOMPATIBLE_OPERATION;
   }

   uint32_t rcc;
   if (bind)
   {
      bool success = false;
      if (parent->getObjectClass() == OBJECT_TEMPLATE)
      {
         // Check exclusion group
         Template &tmpl = static_cast<Template&>(*parent);
         shared_ptr<Template> conflictingTemplate = tmpl.findExclusionGroupConflict(*child);

         if ((conflictingTemplate != nullptr) && !forceApply)
         {
            if (conflictingTemplateName != nullptr)
               *conflictingTemplateName = conflictingTemplate->getName();
            nxlog_debug_tag(DEBUG_TAG_DC_TEMPLATES, 4, L"Binding of template %s [%u] to %s %s [%u] failed due to exclusion group conflict with template %s [%u]",
                  tmpl.getName(), tmpl.getId(), child->getObjectClassName(), child->getName(), child->getId(),
                  conflictingTemplate->getName(), conflictingTemplate->getId());
            return RCC_TEMPLATE_EXCLUSION_CONFLICT;
         }

         if (conflictingTemplate != nullptr)
         {
            // Force apply - remove conflicting template first
            nxlog_debug_tag(DEBUG_TAG_DC_TEMPLATES, 4, L"Force applying template %s [%u] to %s %s [%u] - removing conflicting template %s [%u]",
                  tmpl.getName(), tmpl.getId(), child->getObjectClassName(), child->getName(), child->getId(),
                  conflictingTemplate->getName(), conflictingTemplate->getId());
            NetObj::unlinkObjects(conflictingTemplate.get(), child.get());
            conflictingTemplate->calculateCompoundStatus();
            conflictingTemplate->queueRemoveFromTarget(child->getId(), true);
         }
         success = tmpl.applyToTarget(static_pointer_cast<DataCollectionTarget>(child));
         if (success)
         {
            static_cast<DataCollectionOwner&>(*child).applyDCIChanges(false);
            rcc = RCC_SUCCESS;
         }
         else
         {
            rcc = RCC_INVALID_OBJECT_ID;
         }
      }
      else
      {
         if (NetObj::linkObjects(parent, child))
         {
            parent->calculateCompoundStatus();
            rcc = RCC_SUCCESS;
            success = true;
         }
         else
         {
            rcc = RCC_INVALID_OBJECT_ID;
         }
      }
      if (success)
      {
         session->writeAuditLog(AUDIT_OBJECTS, true, parent->getId(), _T("%s %s [%u] bound to %s %s [%u] as parent object"),
               parent->getObjectClassName(), parent->getName(), parent->getId(), child->getObjectClassName(), child->getName(), child->getId());
         session->writeAuditLog(AUDIT_OBJECTS, true, child->getId(), _T("%s %s [%u] bound to %s %s [%u] as child object"),
               child->getObjectClassName(), child->getName(), child->getId(), parent->getObjectClassName(), parent->getName(), parent->getId());
      }
   }
   else if (child->isDirectParent(parent->getId()))
   {
      NetObj::unlinkObjects(parent.get(), child.get());
      parent->calculateCompoundStatus();
      if ((parent->getObjectClass() == OBJECT_TEMPLATE) && child->isDataCollectionTarget())
      {
         static_cast<Template&>(*parent).queueRemoveFromTarget(child->getId(), removeDataCollection);
      }
      else if ((parent->getObjectClass() == OBJECT_CLUSTER) && (child->getObjectClass() == OBJECT_NODE))
      {
         static_pointer_cast<Cluster>(parent)->removeNode(static_pointer_cast<Node>(child));
      }
      rcc = RCC_SUCCESS;

      session->writeAuditLog(AUDIT_OBJECTS, true, parent->getId(), _T("%s %s [%u] unbound from %s %s [%u] as parent object"),
            parent->getObjectClassName(), parent->getName(), parent->getId(), child->getObjectClassName(), child->getName(), child->getId());
      session->writeAuditLog(AUDIT_OBJECTS, true, child->getId(), _T("%s %s [%u] unbound from %s %s [%u] as child object"),
            child->getObjectClassName(), child->getName(), child->getId(), parent->getObjectClassName(), parent->getName(), parent->getId());
   }
   else
   {
      rcc = RCC_INVALID_ARGUMENT;
   }
   return rcc;
}

/**
 * Move object from one parent to another in single operation. Shared implementation used by both
 * the NXCP client session handler and the WebAPI. Binding to new parent is validated as if old parent
 * was already removed, so object can be moved where hierarchy rules allow only one parent of given class
 * (for example rack between rooms). Object always keeps the link to old parent if move fails. Template
 * and cluster links are not part of object hierarchy and cannot be moved. Writes audit log entries on
 * success. The caller is responsible for access control checks.
 */
uint32_t NXCORE_EXPORTABLE MoveObject(const shared_ptr<NetObj>& object, const shared_ptr<NetObj>& oldParent, const shared_ptr<NetObj>& newParent,
      GenericClientSession *session)
{
   int oldParentClass = oldParent->getObjectClass();
   int newParentClass = newParent->getObjectClass();
   if ((oldParentClass == OBJECT_TEMPLATE) || (oldParentClass == OBJECT_CLUSTER) || (newParentClass == OBJECT_TEMPLATE) || (newParentClass == OBJECT_CLUSTER) ||
       !IsValidParentClass(object->getObjectClass(), oldParentClass))
      return RCC_INCOMPATIBLE_OPERATION;

   if (!object->isDirectParent(oldParent->getId()))
      return RCC_INVALID_ARGUMENT;

   if (newParent->getId() == oldParent->getId())
      return RCC_SUCCESS;

   uint32_t rcc = ValidateObjectBinding(*object, *newParent, oldParent.get());
   if (rcc != RCC_SUCCESS)
      return rcc;

   if (!NetObj::moveObject(object, oldParent, newParent))
      return RCC_INVALID_OBJECT_ID;

   oldParent->calculateCompoundStatus();
   newParent->calculateCompoundStatus();

   session->writeAuditLog(AUDIT_OBJECTS, true, object->getId(), L"%s %s [%u] moved from %s %s [%u] to %s %s [%u]",
         object->getObjectClassName(), object->getName(), object->getId(), oldParent->getObjectClassName(), oldParent->getName(), oldParent->getId(),
         newParent->getObjectClassName(), newParent->getName(), newParent->getId());
   session->writeAuditLog(AUDIT_OBJECTS, true, oldParent->getId(), L"%s %s [%u] moved out of %s %s [%u] to %s %s [%u]",
         object->getObjectClassName(), object->getName(), object->getId(), oldParent->getObjectClassName(), oldParent->getName(), oldParent->getId(),
         newParent->getObjectClassName(), newParent->getName(), newParent->getId());
   session->writeAuditLog(AUDIT_OBJECTS, true, newParent->getId(), L"%s %s [%u] moved into %s %s [%u] from %s %s [%u]",
         object->getObjectClassName(), object->getName(), object->getId(), newParent->getObjectClassName(), newParent->getName(), newParent->getId(),
         oldParent->getObjectClassName(), oldParent->getName(), oldParent->getId());
   return RCC_SUCCESS;
}

/**
 * Create new object from JSON definition (used by REST API). Mirrors the logic of
 * ClientSession::createObject but reads object definition from a JSON document. On success
 * returns RCC_SUCCESS and stores the new object in *newObject. On subnet overlap the list of
 * conflicting object identifiers is returned via *conflictList (caller must release it).
 *
 * Note: module-provided object classes (pfCreateObject) and the pfValidateObjectCreation hook
 * are not invoked here because both require an NXCPMessage; only built-in classes are supported.
 */
uint32_t CreateObjectFromJSON(json_t *json, GenericClientSession *session, shared_ptr<NetObj> *newObject, json_t **conflictList)
{
   *newObject = shared_ptr<NetObj>();
   if (conflictList != nullptr)
      *conflictList = nullptr;

   if (!json_is_object(json))
      return RCC_INVALID_ARGUMENT;

   int objectClass = NetObj::getObjectClassByName(json_object_get_string(json, "class", L"").cstr());

   wchar_t objectName[MAX_OBJECT_NAME];
   wcslcpy(objectName, json_object_get_string(json, "name", L"").cstr(), MAX_OBJECT_NAME);
   if (objectName[0] == 0)
      return RCC_INVALID_OBJECT_NAME;

   int32_t zoneUIN = json_object_get_int32(json, "zoneUIN");

   // Find parent object
   shared_ptr<NetObj> parent = FindObjectById(json_object_get_uint32(json, "parentId"));

   wchar_t nodePrimaryName[MAX_DNS_NAME] = L"";
   InetAddress ipAddr;
   bool parentAlwaysValid = false;
   if (objectClass == OBJECT_NODE)
   {
      wcslcpy(nodePrimaryName, json_object_get_string(json, "primaryName", L"").cstr(), MAX_DNS_NAME);
      if (nodePrimaryName[0] != 0)
      {
         ipAddr = ResolveHostName(zoneUIN, nodePrimaryName);
      }
      else
      {
         String addressText = json_object_get_string(json, "ipAddress", L"");
         ipAddr = addressText.isEmpty() ? InetAddress::NONE : InetAddress::parse(addressText.cstr());
         if (!ipAddr.isValid())
            return RCC_INVALID_IP_ADDR;
         ipAddr.toString(nodePrimaryName);
         json_object_del(json, "primaryName");   // could be empty string, which would be applied by modifyFromJSON() below
      }
      if ((parent == nullptr) && ipAddr.isValidUnicast())
      {
         parent = FindSubnetForNode(zoneUIN, ipAddr);
         parentAlwaysValid = true;
      }
   }

   uint32_t assetId = json_object_get_uint32(json, "assetId");
   shared_ptr<Asset> asset = static_pointer_cast<Asset>(FindObjectById(assetId, OBJECT_ASSET));

   // Object to link the new asset to (create + link + autofill in one request); if component serial number is given,
   // new asset will be linked to that component of the object instead of the object itself
   uint32_t linkedObjectId = (objectClass == OBJECT_ASSET) ? json_object_get_uint32(json, "linkedObjectId") : 0;
   shared_ptr<NetObj> linkedObject = FindObjectById(linkedObjectId);
   wchar_t componentSerial[64] = L"";
   if (linkedObject != nullptr)
   {
      wchar_t *value = json_object_get_string_w(json, "componentSerial", L"");
      wcslcpy(componentSerial, value, 64);
      MemFree(value);
   }

   if (((parent == nullptr) && (objectClass != OBJECT_NODE)) || ((assetId != 0) && (asset == nullptr)) ||
       ((linkedObjectId != 0) && (linkedObject == nullptr)))
      return RCC_INVALID_OBJECT_ID;

   // User should have create access to parent object
   uint32_t userId = session->getUserId();
   bool hasAccess = (parent != nullptr) ?
            parent->checkAccessRights(userId, OBJECT_ACCESS_CREATE) :
            g_entireNetwork->checkAccessRights(userId, OBJECT_ACCESS_CREATE);
   if (!hasAccess)
   {
      session->writeAuditLog(AUDIT_OBJECTS, false, (parent != nullptr) ? parent->getId() : 0, L"Access denied on new object creation");
      return RCC_ACCESS_DENIED;
   }

   // Parent object should be of valid type; if asset ID is set then class should be valid target for linking asset
   if ((!parentAlwaysValid && !IsValidParentClass(objectClass, (parent != nullptr) ? parent->getObjectClass() : -1)) ||
       ((assetId != 0) && !IsValidAssetLinkTargetClass(objectClass)))
      return RCC_INCOMPATIBLE_OPERATION;

   // Object to be linked to the new asset should be of valid class and user should have modify access to it
   // (as well as to the asset currently linked to that object, because it will be unlinked)
   if (linkedObject != nullptr)
   {
      if (componentSerial[0] != 0)
      {
         // Component link: object must be a node with given component in inventory; node's own asset link is not affected
         if (linkedObject->getObjectClass() != OBJECT_NODE)
            return RCC_INCOMPATIBLE_OPERATION;
         if (!static_cast<Node&>(*linkedObject).hasComponent(componentSerial))
         {
            nxlog_debug_tag(DEBUG_TAG_OBJECT_DATA, 4, L"CreateObjectFromJSON: component with serial number %s not found on node %s [%u]", componentSerial, linkedObject->getName(), linkedObject->getId());
            return RCC_INVALID_ARGUMENT;
         }
         if (!linkedObject->checkAccessRights(userId, OBJECT_ACCESS_MODIFY))
         {
            session->writeAuditLog(AUDIT_OBJECTS, false, linkedObject->getId(), L"Access denied on linking component %s of this object to new asset \"%s\"", componentSerial, objectName);
            return RCC_ACCESS_DENIED;
         }
      }
      else
      {
         if (!IsValidAssetLinkTargetClass(linkedObject->getObjectClass()))
            return RCC_INCOMPATIBLE_OPERATION;
         shared_ptr<NetObj> oldAsset = FindObjectById(linkedObject->getAssetId(), OBJECT_ASSET);
         if (!linkedObject->checkAccessRights(userId, OBJECT_ACCESS_MODIFY) ||
             ((oldAsset != nullptr) && !oldAsset->checkAccessRights(userId, OBJECT_ACCESS_MODIFY)))
         {
            session->writeAuditLog(AUDIT_OBJECTS, false, linkedObject->getId(), L"Access denied on linking this object to new asset \"%s\"", objectName);
            return RCC_ACCESS_DENIED;
         }
      }
   }

   // Existing asset to be linked to the new object will be moved from object it is currently linked to,
   // so user should have modify access to both asset and that object
   if (asset != nullptr)
   {
      shared_ptr<NetObj> oldTarget = FindObjectById(asset->getLinkedObjectId());
      if (!asset->checkAccessRights(userId, OBJECT_ACCESS_MODIFY) ||
          ((oldTarget != nullptr) && !oldTarget->checkAccessRights(userId, OBJECT_ACCESS_MODIFY)))
      {
         session->writeAuditLog(AUDIT_OBJECTS, false, asset->getId(), L"Access denied on linking this asset to new object \"%s\"", objectName);
         return RCC_ACCESS_DENIED;
      }
   }

   // User should have read access to chassis controller node
   if (objectClass == OBJECT_CHASSIS)
   {
      uint32_t controllerId = json_object_get_uint32(json, "controllerId");
      if (controllerId != 0)
      {
         uint32_t rcc = CheckSourceNodeAccess(controllerId, userId);
         if (rcc == RCC_ACCESS_DENIED)
            session->writeAuditLog(AUDIT_OBJECTS, false, controllerId, L"Access denied on using this node as controller for new chassis \"%s\"", objectName);
         if (rcc != RCC_SUCCESS)
            return rcc;
      }
   }

   // Check zone (-1 on a traffic observer means "match hosts in all zones")
   if (IsZoningEnabled() && (zoneUIN != 0) && (objectClass != OBJECT_ZONE) &&
       !((objectClass == OBJECT_TRAFFICOBSERVER) && (zoneUIN == -1)) && (FindZoneByUIN(zoneUIN) == nullptr))
      return RCC_INVALID_ZONE_ID;

   // Check if all mandatory asset properties are set and are valid
   StringMap assetProperties;
   if (objectClass == OBJECT_ASSET)
   {
      json_t *ap = json_object_get(json, "assetProperties");
      if (json_is_object(ap))
      {
         const char *key;
         json_t *value;
         json_object_foreach(ap, key, value)
         {
            if (json_is_string(value))
               assetProperties.setPreallocated(WideStringFromUTF8String(key), WideStringFromUTF8String(json_string_value(value)));
         }
      }
      unique_ptr<StringSet> mandatoryAttributes = GetAssetAttributeNames(true);
      for(const wchar_t *a : *mandatoryAttributes)
      {
         if (!assetProperties.contains(a))
            return RCC_MANDATORY_ATTRIBUTE_MISSING;
      }
      for (KeyValuePair<const wchar_t> *entry : assetProperties)
      {
         std::pair<uint32_t, String> result = ValidateAssetPropertyValue(entry->key, entry->value);
         if (result.first != RCC_SUCCESS)
            return result.first;
      }
   }

#if WITH_PRIVATE_EXTENSIONS || (defined(_WIN32) && !defined(WIN32_UNRESTRICTED_BUILD))
   if ((objectClass == OBJECT_NODE) && !(g_flags & AF_UNLIMITED_NODES) && (g_idxNodeById.size() >= GetMaxAllowedNodeCount()))
   {
      // Re-read license keys from the database in case a new license was added at runtime
      CheckNodeCountRestrictions();

      int maxNodes = GetMaxAllowedNodeCount();
      int count = 0;
      g_idxNodeById.forEach(
         [&count](NetObj *node) -> EnumerationCallbackResult
         {
            if (node->getStatus() != STATUS_UNMANAGED)
               count++;
            return _CONTINUE;
         });
      if (count >= maxNodes)
         return RCC_LICENSE_VIOLATION;
   }
#endif

   if (((objectClass == OBJECT_FACILITY) && !Facility::validateAttributes(json)) ||
       ((objectClass == OBJECT_POWERDOMAIN) && !PowerDomain::validateAttributes(json)) ||
       ((objectClass == OBJECT_COOLINGZONE) && !CoolingZone::validateAttributes(json)) ||
       ((objectClass == OBJECT_NETWORKSERVICE) && !NetworkService::validateAttributes(json)))
      return RCC_INVALID_ARGUMENT;

   // Create new object
   shared_ptr<NetObj> object;
   uint32_t nodeCreateRCC = RCC_OBJECT_CREATION_FAILED;
   switch(objectClass)
   {
      case OBJECT_ASSET:
         object = make_shared<Asset>(objectName, assetProperties);
         NetObjInsert(object, true, false);
         object->calculateCompoundStatus();  // Force status change to NORMAL
         break;
      case OBJECT_ASSETGROUP:
         object = make_shared<AssetGroup>(objectName);
         NetObjInsert(object, true, false);
         object->calculateCompoundStatus();  // Force status change to NORMAL
         break;
      case OBJECT_BUSINESSSERVICEPROTO:
         object = make_shared<BusinessServicePrototype>(objectName, json_object_get_uint32(json, "instanceDiscoveryMethod"));
         NetObjInsert(object, true, false);
         break;
      case OBJECT_BUSINESSSERVICE:
         object = make_shared<BusinessService>(objectName);
         NetObjInsert(object, true, false);
         break;
      case OBJECT_CHASSIS:
         object = make_shared<Chassis>(objectName, json_object_get_uint32(json, "controllerId"));
         NetObjInsert(object, true, false);
         break;
      case OBJECT_CIRCUIT:
         object = make_shared<Circuit>(objectName);
         NetObjInsert(object, true, false);
         break;
      case OBJECT_CLUSTER:
         object = make_shared<Cluster>(objectName, zoneUIN);
         NetObjInsert(object, true, false);
         break;
      case OBJECT_COLLECTOR:
         object = make_shared<Collector>(objectName);
         NetObjInsert(object, true, false);
         object->calculateCompoundStatus();  // Force status change to NORMAL
         break;
      case OBJECT_CONDITION:
         object = make_shared<ConditionObject>(true);
         object->setName(objectName);
         NetObjInsert(object, true, false);
         break;
      case OBJECT_CONTAINER:
         object = make_shared<Container>(objectName);
         NetObjInsert(object, true, false);
         object->calculateCompoundStatus();  // Force status change to NORMAL
         break;
      case OBJECT_COOLINGZONE:
         object = make_shared<CoolingZone>(objectName, json);
         NetObjInsert(object, true, false);
         object->calculateCompoundStatus();  // Force status change to NORMAL
         break;
      case OBJECT_DASHBOARD:
         object = make_shared<Dashboard>(objectName);
         NetObjInsert(object, true, false);
         break;
      case OBJECT_DASHBOARDTEMPLATE:
         object = make_shared<DashboardTemplate>(objectName);
         NetObjInsert(object, true, false);
         break;
      case OBJECT_DASHBOARDGROUP:
         object = make_shared<DashboardGroup>(objectName);
         NetObjInsert(object, true, false);
         object->calculateCompoundStatus();
         break;
      case OBJECT_FACILITY:
         object = make_shared<Facility>(objectName, json);
         NetObjInsert(object, true, false);
         object->calculateCompoundStatus();  // Force status change to NORMAL
         break;
      case OBJECT_INTERFACE:
         {
            InterfaceInfo ifInfo(json_object_get_uint32(json, "ifIndex"));
            wcslcpy(ifInfo.name, objectName, MAX_DB_STRING);
            InetAddress addr = InetAddress::parse(json_object_get_string(json, "ipAddress", L"").cstr());
            if (addr.isValidUnicast())
               ifInfo.ipAddrList.add(addr);
            ifInfo.type = json_object_get_uint32(json, "ifType", 1);
            MacAddress mac = MacAddress::parse(json_object_get_string(json, "macAddress", L"").cstr());
            if (mac.length() == MAC_ADDR_LENGTH)
               memcpy(ifInfo.macAddr, mac.value(), MAC_ADDR_LENGTH);
            if (json_object_get_boolean(json, "physicalPort"))
            {
               // Lane is optional and should be within 0..127 range; port is considered not split otherwise
               int32_t lane = json_object_get_int32(json, "lane", INTERFACE_LANE_NONE);
               ifInfo.setPhysicalLocation(json_object_get_uint32(json, "chassis"), json_object_get_uint32(json, "module"),
                  json_object_get_uint32(json, "pic"), json_object_get_uint32(json, "port"),
                  ((lane >= 0) && (lane <= 127)) ? static_cast<int8_t>(lane) : INTERFACE_LANE_NONE);
            }
            object = static_cast<Node&>(*parent).createNewInterface(&ifInfo, true, false);
         }
         break;
      case OBJECT_MOBILEDEVICE:
         {
            String deviceId = json_object_get_string(json, "deviceId", L"");
            object = make_shared<MobileDevice>(objectName, deviceId.cstr());
            NetObjInsert(object, true, false);
         }
         break;
      case OBJECT_SENSOR:
         object = make_shared<Sensor>(objectName, json);
         NetObjInsert(object, true, false);
         break;
      case OBJECT_CLOUDDOMAIN:
         object = make_shared<CloudDomain>(objectName, json);
         NetObjInsert(object, true, false);
         break;
      case OBJECT_TRAFFICOBSERVER:
         object = make_shared<TrafficObserver>(objectName, json);
         NetObjInsert(object, true, false);
         break;
      case OBJECT_NETWORKMAP:
         {
            IntegerArray<uint32_t> seeds;
            json_t *seedArray = json_object_get(json, "seedObjects");
            if (json_is_array(seedArray))
            {
               size_t i;
               json_t *v;
               json_array_foreach(seedArray, i, v)
                  seeds.add(static_cast<uint32_t>(json_integer_value_ex(v, 0)));
            }
            auto netmap = make_shared<NetworkMap>(json_object_get_int32(json, "mapType"), seeds);
            netmap->setName(objectName);
            if (json_object_get(json, "mapCanvasType") != nullptr)
               netmap->setCanvasType(static_cast<MapCanvasType>(json_object_get_int32(json, "mapCanvasType")));
            object = netmap;
            NetObjInsert(object, true, false);
         }
         break;
      case OBJECT_NETWORKMAPGROUP:
         object = make_shared<NetworkMapGroup>(objectName);
         NetObjInsert(object, true, false);
         object->calculateCompoundStatus();  // Force status change to NORMAL
         break;
      case OBJECT_NETWORKSERVICE:
         object = make_shared<NetworkService>(json_object_get_int32(json, "serviceType"),
                                     static_cast<uint16_t>(json_object_get_uint32(json, "ipProtocol", 6)),
                                     static_cast<uint16_t>(json_object_get_uint32(json, "ipPort", 80)),
                                     json_object_get_string_t(json, "request", L""),
                                     json_object_get_string_t(json, "response", L""),
                                     static_pointer_cast<Node>(parent));
         object->setName(objectName);
         NetObjInsert(object, true, false);
         break;
      case OBJECT_NODE:
         {
            NewNodeData newNodeData(json, ipAddr);
            if ((parent != nullptr) && (parent->getObjectClass() == OBJECT_CLUSTER))
               newNodeData.cluster = static_pointer_cast<Cluster>(parent);
            object = PollNewNode(&newNodeData, &nodeCreateRCC);
            if (object != nullptr)
               static_cast<Node&>(*object).setPrimaryHostName(nodePrimaryName);
         }
         break;
      case OBJECT_POWERDOMAIN:
         object = make_shared<PowerDomain>(objectName, json);
         NetObjInsert(object, true, false);
         object->calculateCompoundStatus();  // Force status change to NORMAL
         break;
      case OBJECT_ROOM:
         object = make_shared<Room>(objectName, json);
         NetObjInsert(object, true, false);
         object->calculateCompoundStatus();  // Force status change to NORMAL
         break;
      case OBJECT_RACK:
         object = make_shared<Rack>(objectName, json_object_get_int32(json, "height"), json_object_get_int32(json, "width"), json_object_get_int32(json, "depth"));
         NetObjInsert(object, true, false);
         break;
      case OBJECT_SUBNET:
         {
            InetAddress subnetAddr = InetAddress::parse(json_object_get_string(json, "ipAddress", L"").cstr());
            IntegerArray<uint32_t> conflicts = CheckSubnetOverlap(subnetAddr, zoneUIN);
            if (conflicts.size() > 0)
            {
               if (conflictList != nullptr)
               {
                  *conflictList = json_array();
                  for(int i = 0; i < conflicts.size(); i++)
                     json_array_append_new(*conflictList, json_integer(conflicts.get(i)));
               }
            }
            else
            {
               object = make_shared<Subnet>(objectName, subnetAddr, zoneUIN);
               NetObjInsert(object, true, false);
            }
         }
         break;
      case OBJECT_TEMPLATE:
         object = make_shared<Template>(objectName);
         NetObjInsert(object, true, false);
         object->calculateCompoundStatus();  // Force status change to NORMAL
         break;
      case OBJECT_TEMPLATEGROUP:
         object = make_shared<TemplateGroup>(objectName);
         NetObjInsert(object, true, false);
         object->calculateCompoundStatus();  // Force status change to NORMAL
         break;
      case OBJECT_VPNCONNECTOR:
         object = make_shared<VPNConnector>(true);
         object->setName(objectName);
         NetObjInsert(object, true, false);
         break;
      case OBJECT_WIRELESSDOMAIN:
         object = make_shared<WirelessDomain>(objectName);
         NetObjInsert(object, true, false);
         break;
      case OBJECT_ZONE:
         if (zoneUIN == 0)
            zoneUIN = FindUnusedZoneUIN();
         if ((zoneUIN > 0) && (zoneUIN != ALL_ZONES) && (FindZoneByUIN(zoneUIN) == nullptr))
         {
            object = make_shared<Zone>(zoneUIN, objectName);
            NetObjInsert(object, true, false);
         }
         break;
      default:
         return RCC_INVALID_ARGUMENT;
   }

   if (object == nullptr)
   {
      if (objectClass == OBJECT_NODE)
         return nodeCreateRCC;
      if (objectClass == OBJECT_ZONE)
         return RCC_ZONE_ID_ALREADY_IN_USE;
      if (objectClass == OBJECT_SUBNET)
         return RCC_SUBNET_OVERLAP;
      return RCC_OBJECT_CREATION_FAILED;
   }

   // Bind to parent and apply class-specific post-creation actions
   if ((parent != nullptr) &&             // parent can be nullptr for nodes
       (objectClass != OBJECT_INTERFACE)) // interface already linked by Node::createNewInterface
   {
      if (!NetObj::linkObjects(parent, object))
      {
         object->deleteObject();
         return RCC_INVALID_OBJECT_ID;
      }
      parent->calculateCompoundStatus();
      if (parent->getObjectClass() == OBJECT_CLUSTER)
      {
         static_cast<Cluster&>(*parent).applyToTarget(static_pointer_cast<DataCollectionTarget>(object));
      }
      else if ((object->getObjectClass() == OBJECT_NETWORKSERVICE) && json_object_get_boolean(json, "createStatusDci"))
      {
         wchar_t dciName[MAX_DB_STRING], dciDescription[MAX_DB_STRING];
         nx_swprintf(dciName, MAX_DB_STRING, L"ChildStatus(%d)", object->getId());
         nx_swprintf(dciDescription, MAX_DB_STRING, L"Status of network service %s", object->getName());
         static_cast<Node&>(*parent).addDCObject(new DCItem(CreateUniqueId(IDG_ITEM), dciName, DS_INTERNAL, DCI_DT_INT,
               DC_POLLING_SCHEDULE_DEFAULT, nullptr, DC_RETENTION_POLICY, nullptr, static_pointer_cast<Node>(parent), dciDescription));
      }
      else if (object->getObjectClass() == OBJECT_ASSET)
      {
         for (KeyValuePair<const wchar_t> *pair : assetProperties)
            WriteAssetChangeLog(object->getId(), pair->key, AssetOperation::Create, nullptr, pair->value, userId, 0);
      }
   }

   // Apply remaining editable properties (comments, alias, flags, etc.) from the same document.
   // On failure roll back the freshly created object so creation is all-or-nothing.
   uint32_t rcc = object->modifyFromJSON(json, session);
   if (rcc != RCC_SUCCESS)
   {
      object->deleteObject();
      return rcc;
   }

   json_t *objData = object->toJson(OBJECT_JSON_SERVER_SIDE_ATTRIBUTES);
   session->writeAuditLogWithValues(AUDIT_OBJECTS, true, object->getId(), static_cast<json_t*>(nullptr), objData,
         L"Object %s created (class %s)", object->getName(), object->getObjectClassName());
   json_decref(objData);

   if (asset != nullptr)
      LinkAsset(asset.get(), object.get(), nullptr, session);

   if (linkedObject != nullptr)
   {
      shared_ptr<Asset> newAsset = static_pointer_cast<Asset>(object);
      std::pair<uint32_t, String> result = UpdateAssetIdentification(newAsset.get(), linkedObject.get(), componentSerial, userId);
      if (result.first != RCC_SUCCESS)
      {
         // Not a fatal error - asset is already created from validated properties, so link it anyway
         nxlog_debug_tag(DEBUG_TAG_OBJECT_DATA, 4, L"CreateObjectFromJSON: cannot update identification of new asset \"%s\" [%u] from object %s [%u] (%s)",
               newAsset->getName(), newAsset->getId(), linkedObject->getName(), linkedObject->getId(), result.second.cstr());
      }
      LinkAsset(newAsset.get(), linkedObject.get(), componentSerial, session);
      newAsset->autoFillProperties();
   }

   object->publish();
   *newObject = object;
   return RCC_SUCCESS;
}
