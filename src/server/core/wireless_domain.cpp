/*
** NetXMS - Network Management System
** Copyright (C) 2024 Victor Kirhenshtein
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
** File: wireless_domain.cpp
**
**/

#include "nxcore.h"

/**
 * Poll cancellation checkpoint
 */
#define POLL_CANCELLATION_CHECKPOINT() \
         do { if (g_flags & AF_SHUTDOWN) { pollerUnlock(); return; } } while(0)

/**
 * Get wireless controller bridge interface by name
 */
static WirelessControllerBridge *GetBridgeInterface(const TCHAR *name)
{
   ENUMERATE_MODULES(pfGetWLCBridgeInterface)
   {
      WirelessControllerBridge *bridge = CURRENT_MODULE.pfGetWLCBridgeInterface(name);
      if (bridge != nullptr)
         return bridge;
   }
   return nullptr;
}

/**
 * Create empty wireless domain object
 */
WirelessDomain::WirelessDomain() : super(), Pollable(this, Pollable::STATUS | Pollable::CONFIGURATION)
{
   memset(m_apCount, 0, sizeof(m_apCount));
   m_zoneUIN = -1;      // inherit from controller
}

/**
 * Create new wireless domain object with given name
 */
WirelessDomain::WirelessDomain(const TCHAR *name) : super(name), Pollable(this, Pollable::STATUS | Pollable::CONFIGURATION)
{
   memset(m_apCount, 0, sizeof(m_apCount));
   m_zoneUIN = -1;      // inherit from controller
}

/**
 * Destructor
 */
WirelessDomain::~WirelessDomain()
{
}

/**
 * Load from database
 */
bool WirelessDomain::loadFromDatabase(DB_HANDLE hdb, uint32_t id, DB_STATEMENT *preparedStatements)
{
   if (!super::loadFromDatabase(hdb, id, preparedStatements))
      return false;

   if (Pollable::loadFromDatabase(hdb, m_id))
   {
      if (static_cast<uint32_t>(time(nullptr) - m_configurationPollState.getLastCompleted()) < g_configurationPollingInterval)
         m_runtimeFlags |= ODF_CONFIGURATION_POLL_PASSED;
   }

   DB_STATEMENT hStmt = DBPrepare(hdb, L"SELECT zone_uin FROM wireless_domains WHERE id=?");
   if (hStmt == nullptr)
      return false;

   DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, m_id);
   DB_RESULT hResult = DBSelectPrepared(hStmt);
   if (hResult == nullptr)
   {
      DBFreeStatement(hStmt);
      return false;
   }
   if (DBGetNumRows(hResult) > 0)
      m_zoneUIN = DBGetFieldLong(hResult, 0, 0);
   DBFreeResult(hResult);
   DBFreeStatement(hStmt);

   return true;
}

/**
 * Save to database
 */
bool WirelessDomain::saveToDatabase(DB_HANDLE hdb)
{
   bool success = super::saveToDatabase(hdb);
   if (success && (m_saveFlags & MODIFY_OTHER))
   {
      static const wchar_t *columns[] = { L"zone_uin", nullptr };
      DB_STATEMENT hStmt = DBPrepareMerge(hdb, L"wireless_domains", L"id", m_id, columns);
      if (hStmt != nullptr)
      {
         lockProperties();
         DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, m_zoneUIN);
         DBBind(hStmt, 2, DB_SQLTYPE_INTEGER, m_id);
         unlockProperties();
         success = DBExecute(hStmt);
         DBFreeStatement(hStmt);
      }
      else
      {
         success = false;
      }
   }
   return success;
}

/**
 * Delete from database
 */
bool WirelessDomain::deleteFromDatabase(DB_HANDLE hdb)
{
   bool success = super::deleteFromDatabase(hdb);
   if (success)
      success = executeQueryOnObject(hdb, L"DELETE FROM wireless_domains WHERE id=?");
   return success;
}

/**
 * Fill NXCP message
 */
void WirelessDomain::fillMessageLocked(NXCPMessage *msg, uint32_t userId)
{
   super::fillMessageLocked(msg, userId);
   msg->setField(VID_ZONE_UIN, m_zoneUIN);
}

/**
 * Check if given zone UIN can be set as zone of wireless domain
 */
static inline bool IsValidDomainZone(int32_t zoneUIN)
{
   return (zoneUIN == -1) || (FindZoneByUIN(zoneUIN) != nullptr);
}

/**
 * Modify object from NXCP message
 */
uint32_t WirelessDomain::modifyFromMessageInternal(const NXCPMessage& msg, ClientSession *session)
{
   if (msg.isFieldExist(VID_ZONE_UIN))
   {
      int32_t zoneUIN = msg.getFieldAsInt32(VID_ZONE_UIN);
      if (!IsValidDomainZone(zoneUIN))
         return RCC_INVALID_ZONE_ID;
      m_zoneUIN = zoneUIN;
   }
   return super::modifyFromMessageInternal(msg, session);
}

/**
 * Modify object from JSON document
 */
uint32_t WirelessDomain::modifyFromJSONInternal(json_t *json, GenericClientSession *session)
{
   json_t *value = json_object_get(json, "zoneUIN");
   if (value != nullptr)
   {
      if (!json_is_integer(value))
         return RCC_INVALID_ARGUMENT;
      int32_t zoneUIN = static_cast<int32_t>(json_integer_value(value));
      if (!IsValidDomainZone(zoneUIN))
         return RCC_INVALID_ZONE_ID;
      m_zoneUIN = zoneUIN;
   }

   if (!updatePollDisableFlagsFromJson(json))
      return RCC_INVALID_ARGUMENT;

   return super::modifyFromJSONInternal(json, session);
}

/**
 * Serialize to JSON
 */
json_t *WirelessDomain::toJson(uint32_t flags)
{
   json_t *root = super::toJson(flags);

   lockProperties();
   json_object_set_new(root, "zoneUIN", json_integer(m_zoneUIN));
   unlockProperties();

   json_object_set_new(root, "effectiveZoneUIN", json_integer(getEffectiveZoneUIN()));
   pollDisableFlagsToJson(root);

   return root;
}

/**
 * Get effective zone UIN: zone set on domain itself or, if domain inherits zone, zone of its controllers.
 * Returns -1 if zone is inherited and domain either has no controller nodes or has controller nodes
 * in different zones (configuration error - zone should be set explicitly on domain in that case).
 */
int32_t WirelessDomain::getEffectiveZoneUIN() const
{
   if (m_zoneUIN != -1)
      return m_zoneUIN;

   int32_t zoneUIN = -1;
   readLockChildList();
   for(int i = 0; i < getChildList().size(); i++)
   {
      NetObj *object = getChildList().get(i);
      if ((object->getObjectClass() == OBJECT_NODE) && static_cast<Node*>(object)->isWirelessController())
      {
         if (zoneUIN == -1)
         {
            zoneUIN = object->getZoneUIN();
         }
         else if (zoneUIN != object->getZoneUIN())
         {
            zoneUIN = -1;
            break;
         }
      }
   }
   unlockChildList();
   return zoneUIN;
}

/**
 * Status poll
 */
void WirelessDomain::statusPoll(PollerInfo *poller, PollOutputWriter *output)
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

   // Create polling list
   SharedObjectArray<AccessPoint> pollList(getChildList().size(), 16);
   readLockChildList();
   int i;
   for(i = 0; i < getChildList().size(); i++)
   {
      shared_ptr<NetObj> object = getChildList().getShared(i);
      if ((object->getStatus() != STATUS_UNMANAGED) && (object->getObjectClass() == OBJECT_ACCESSPOINT))
      {
         pollList.add(static_pointer_cast<AccessPoint>(object));
      }
   }
   unlockChildList();

   poller->setStatus(_T("access points"));
   nxlog_debug_tag(DEBUG_TAG_STATUS_POLL, 5, _T("WirelessDomain::statusPoll(%s [%u]): polling access points"), m_name, m_id);

   SharedString bridgeName = getCustomAttribute(_T("wlcbridge"));
   if (bridgeName.isNull() || bridgeName.isEmpty())
   {
      sendPollerMsg(_T("Reading access points status from controllers"));
      HashMap<uint32_t, SNMP_Transport> snmpTransportCache(Ownership::True);
      for(i = 0; i < pollList.size(); i++)
      {
         AccessPoint *ap = pollList.get(i);
         shared_ptr<Node> controller = ap->getController();
         if (controller != nullptr)
         {
            nxlog_debug_tag(DEBUG_TAG_STATUS_POLL, 5, _T("WirelessDomain::statusPoll(%s [%u]): requesting access point \"%s\" [%u] status from controller \"%s\" [%u]"),
               m_name, m_id, ap->getName(), ap->getId(), controller->getName(), controller->getId());
            SNMP_Transport *snmpTransport = snmpTransportCache.get(controller->getId());
            if (snmpTransport == nullptr)
            {
               snmpTransport = controller->createSnmpTransport();
               if (snmpTransport != nullptr)
                  snmpTransportCache.set(controller->getId(), snmpTransport);
            }
            if (snmpTransport != nullptr)
            {
               ap->statusPollFromController(output, controller.get(), snmpTransport, nullptr);
            }
            else
            {
               nxlog_debug_tag(DEBUG_TAG_STATUS_POLL, 5, _T("WirelessDomain::statusPoll(%s [%u]): cannot create SNMP transport for controller node \"%s\" [%u]"), m_name, m_id, controller->getName(), controller->getId());
               sendPollerMsg(PollOutputLevel::FAILURE, _T("   Controller for access point %s is not accessible"), ap->getName());
            }
         }
         else
         {
            nxlog_debug_tag(DEBUG_TAG_STATUS_POLL, 5, _T("WirelessDomain::statusPoll(%s [%u]): cannot find controller node for access point \"%s\" [%u]"), m_name, m_id, ap->getName(), ap->getId());
            sendPollerMsg(PollOutputLevel::FAILURE, _T("   Cannot find controller for access point %s"), ap->getName());
         }

         POLL_CANCELLATION_CHECKPOINT();
      }
   }
   else
   {
      sendPollerMsg(_T("Reading access points status from bridge interface"));
      WirelessControllerBridge *bridge = GetBridgeInterface(bridgeName);
      if (bridge != nullptr)
      {
         nxlog_debug_tag(DEBUG_TAG_STATUS_POLL, 6, _T("WirelessDomain::statusPoll(%s [%u]): poll started via bridge \"%s\""), m_name, m_id, bridgeName.cstr());
         for(i = 0; i < pollList.size(); i++)
         {
            AccessPoint *ap = pollList.get(i);
            nxlog_debug_tag(DEBUG_TAG_STATUS_POLL, 5, _T("WirelessDomain::statusPoll(%s [%u]): requesting access point \"%s\" [%u] status from bridge \"%s\""),
               m_name, m_id, ap->getName(), ap->getId(), bridgeName.cstr());
            ap->statusPollFromController(output, nullptr, nullptr, bridge);

            POLL_CANCELLATION_CHECKPOINT();
         }
      }
      else
      {
         nxlog_debug_tag(DEBUG_TAG_STATUS_POLL, 6, _T("WirelessDomain::statusPoll(%s [%u]): cannot find bridge \"%s\""), m_name, m_id, bridgeName.cstr());
         sendPollerMsg(PollOutputLevel::FAILURE, _T("   Cannot find wireless controller bridge interface \"%s\""), bridgeName.cstr());
      }
   }

   sendPollerMsg(_T("Status poll finished"));
   nxlog_debug_tag(DEBUG_TAG_STATUS_POLL, 5, _T("WirelessDomain::statusPoll(%s [%u]): poll finished"), m_name, m_id);

   pollerUnlock();
}

/**
 * Configuration poll
 */
void WirelessDomain::configurationPoll(PollerInfo *poller, PollOutputWriter *output)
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

   if ((getZoneUIN() == -1) && (getEffectiveZoneUIN() == -1) && !getControllers()->isEmpty())
   {
      nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 4, L"WirelessDomain::configurationPoll(%s [%u]): wireless controllers are in different zones and zone is not set on domain", m_name, m_id);
      sendPollerMsg(PollOutputLevel::FAILURE, L"   Wireless controllers in this domain are in different zones; zone for access points should be set explicitly on wireless domain");
   }

   poller->setStatus(_T("access points"));
   ObjectArray<AccessPointInfo> accessPoints(0, 128, Ownership::True);

   SharedString bridgeName = getCustomAttribute(_T("wlcbridge"));
   if (bridgeName.isNull() || bridgeName.isEmpty())
   {
      unique_ptr<SharedObjectArray<Node>> controllers = getControllers();

      nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 6, _T("WirelessDomain::configurationPoll(%s [%u]): poll started (%d controllers)"), m_name, m_id, controllers->size());
      sendPollerMsg(PollOutputLevel::INFO, _T("   %d wireless controllers in domain"), controllers->size());
      for(int i = 0; i < controllers->size(); i++)
      {
         Node *controller = controllers->get(i);
         sendPollerMsg(_T("   Reading access point list from wireless controller %s"), controller->getName());
         ObjectArray<AccessPointInfo> *controllerAccessPoints = controller->getAccessPoints();
         if (controllerAccessPoints != nullptr)
         {
            sendPollerMsg(_T("      %d access points reported"), controllerAccessPoints->size());
            accessPoints.addAll(*controllerAccessPoints);
            controllerAccessPoints->setOwner(Ownership::False);
            delete controllerAccessPoints;
         }
         else
         {
            sendPollerMsg(PollOutputLevel::FAILURE, _T("      Cannot retrieve access point list"));
            nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 6, _T("WirelessDomain::configurationPoll(%s [%u]): cannot read access point list from controller \"%s\" [%u]"),
               m_name, m_id, controller->getName(), controller->getId());
         }
         POLL_CANCELLATION_CHECKPOINT();
      }
   }
   else
   {
      WirelessControllerBridge *bridge = GetBridgeInterface(bridgeName);
      if (bridge != nullptr)
      {
         sendPollerMsg(_T("   Reading access point list via bridge interface %s"), bridgeName.cstr());
         nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 6, _T("WirelessDomain::configurationPoll(%s [%u]): poll started via bridge \"%s\""), m_name, m_id, bridgeName.cstr());
         ObjectArray<AccessPointInfo> *bridgeAccessPoints = bridge->getAccessPoints(this);
         if (bridgeAccessPoints != nullptr)
         {
            sendPollerMsg(_T("      %d access points reported"), bridgeAccessPoints->size());
            accessPoints.addAll(*bridgeAccessPoints);
            bridgeAccessPoints->setOwner(Ownership::False);
            delete bridgeAccessPoints;
         }
         else
         {
            sendPollerMsg(PollOutputLevel::FAILURE, _T("      Cannot retrieve access point list"));
            nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 6, _T("WirelessDomain::configurationPoll(%s [%u]): cannot read access point list from bridge \"%s\""),
               m_name, m_id, bridgeName.cstr());
         }
      }
      else
      {
         nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 6, _T("WirelessDomain::configurationPoll(%s [%u]): cannot find bridge \"%s\""), m_name, m_id, bridgeName.cstr());
         sendPollerMsg(PollOutputLevel::FAILURE, _T("   Cannot find wireless controller bridge interface \"%s\""), bridgeName.cstr());
      }
   }

   nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 6, _T("WirelessDomain::configurationPoll(%s [%u]): %d access points"), m_name, m_id, accessPoints.size());
   sendPollerMsg(_T("   %d wireless access points found on all controllers"), accessPoints.size());

   bool deleteDuplicateNodes = ConfigReadBoolean(L"Objects.AccessPoints.DeleteDuplicateNodes", true);
   int apCount[3] = { 0, 0, 0 };
   for(int i = 0; i < accessPoints.size(); i++)
   {
      AccessPointInfo *info = accessPoints.get(i);
      apCount[info->getState()]++;

      bool newAp = false;
      shared_ptr<AccessPoint> ap;
      if (info->getMacAddr().isValid())
      {
         ap = findAccessPointByMAC(info->getMacAddr());
      }
      else
      {
         nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 5, _T("WirelessDomain::configurationPoll(%s [%u]): Invalid MAC address on access point %s"), m_name, m_id, info->getName());
         ap = static_pointer_cast<AccessPoint>(findChildObject(info->getName(), OBJECT_ACCESSPOINT));
      }

      if (ap == nullptr)
      {
         StringBuffer name;
         if (info->getName() != nullptr)
         {
            name = info->getName();
         }
         else
         {
            for(int j = 0; j < info->getRadioInterfaces().size(); j++)
            {
               if (j > 0)
                  name.append(_T("/"));
               name.append(info->getRadioInterfaces().get(j)->name);
            }
         }
         ap = make_shared<AccessPoint>(name.cstr(), info->getIndex(), info->getMacAddr());
         NetObjInsert(ap, true, false);
         nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 5, _T("WirelessDomain::configurationPoll(%s [%u]): created new access point object %s [%u]"), m_name, m_id, ap->getName(), ap->getId());
         sendPollerMsg(PollOutputLevel::INFO, _T("      Created new access point %s"), ap->getName());
         newAp = true;
      }
      else
      {
         if ((info->getName() != nullptr) && (_tcscmp(info->getName(), ap->getName()) != 0))
         {
            ap->setName(info->getName());
         }
      }
      ap->attachToDomain(m_id, info->getControllerId());
      ap->setIpAddress(info->getIpAddr());
      if ((info->getState() == AP_UP) || newAp)
      {
         ap->updateRadioInterfaces(info->getRadioInterfaces());
         ap->updateInfo(info->getVendor(), info->getModel(), info->getSerial());
      }
      ap->publish();
      ap->updateState(info->getState());

      shared_ptr<Node> duplicateNode = ap->resolveDuplicateNode(deleteDuplicateNodes);
      if (duplicateNode != nullptr)
      {
         sendPollerMsg(PollOutputLevel::WARNING, deleteDuplicateNodes ? L"      Node %s deleted as duplicate of access point %s" : L"      Node %s is a duplicate of access point %s",
            duplicateNode->getName(), ap->getName());
      }
      if (ap->getGracePeriodStartTime() != 0)
      {
         nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 5, _T("WirelessDomain::configurationPoll(%s [%u]): access point %s [%u] recovered from disappeared state"), m_name, m_id, ap->getName(), ap->getId());
         ap->unmarkAsDisappeared();
      }
   }

   // Delete access points no longer reported by controllers
   uint32_t retentionTime = ConfigReadULong(_T("Objects.AccessPoints.RetentionTime"), 72) * 3600;
   nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 5, _T("WirelessDomain::configurationPoll(%s [%u]): access point retention time is %u seconds"), m_name, m_id, retentionTime);
   unique_ptr<SharedObjectArray<NetObj>> apList = getChildren(OBJECT_ACCESSPOINT);
   for(int i = 0; i < apList->size(); i++)
   {
      auto ap = static_cast<AccessPoint*>(apList->get(i));
      bool found = false;
      for(int j = 0; j < accessPoints.size(); j++)
      {
         AccessPointInfo *info = accessPoints.get(j);
         if (ap->getMacAddress().equals(info->getMacAddr()) && !_tcscmp(ap->getName(), info->getName()))
         {
            found = true;
            break;
         }
      }
      if (!found)
      {
         if ((retentionTime == 0) || ((ap->getGracePeriodStartTime() != 0) && (ap->getGracePeriodStartTime() + retentionTime < time(nullptr))))
         {
            nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 5, _T("WirelessDomain::configurationPoll(%s [%u]): deleting non-existent access point %s [%u]"), m_name, m_id, ap->getName(), ap->getId());
            sendPollerMsg(PollOutputLevel::WARNING, _T("      Access point %s deleted"), ap->getName());
            ap->deleteObject();
         }
         else if (ap->getGracePeriodStartTime() == 0)
         {
            nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 5, _T("WirelessDomain::configurationPoll(%s [%u]): access point %s [%u] disappeared, starting grace period"), m_name, m_id, ap->getName(), ap->getId());
            sendPollerMsg(PollOutputLevel::WARNING, _T("      Access point %s is no longer reported by controller"), ap->getName());
            ap->markAsDisappeared();
         }
      }
   }

   lockProperties();
   memcpy(m_apCount, apCount, sizeof(apCount));
   unlockProperties();

   poller->setStatus(_T("hook"));
   executeHookScript(_T("ConfigurationPoll"));

   sendPollerMsg(_T("Configuration poll finished"));
   nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 6, _T("WirelessDomain::configurationPoll(%s [%u]): poll finished"), m_name, m_id);

   lockProperties();
   m_runtimeFlags &= ~ODF_CONFIGURATION_POLL_PENDING;
   m_runtimeFlags |= ODF_CONFIGURATION_POLL_PASSED;
   unlockProperties();

   pollerUnlock();
}

/**
 * Get all controllers in this domain
 */
unique_ptr<SharedObjectArray<Node>> WirelessDomain::getControllers() const
{
   auto list = new SharedObjectArray<Node>(0, 8);
   readLockChildList();
   for(int i = 0; i < getChildList().size(); i++)
   {
      NetObj *object = getChildList().get(i);
      if ((object->getObjectClass() == OBJECT_NODE) && static_cast<Node*>(object)->isWirelessController())
         list->add(static_cast<Node*>(object)->self());
   }
   unlockChildList();
   return unique_ptr<SharedObjectArray<Node>>(list);
}

/**
 * Get all access points in this domain
 */
unique_ptr<SharedObjectArray<AccessPoint>> WirelessDomain::getAccessPoints() const
{
   readLockChildList();
   int count = getChildList().size();
   auto list = new SharedObjectArray<AccessPoint>(count);
   for(int i = 0; i < count; i++)
   {
      NetObj *object = getChildList().get(i);
      if (object->getObjectClass() == OBJECT_ACCESSPOINT)
         list->add(static_cast<AccessPoint*>(object)->self());
   }
   unlockChildList();
   return unique_ptr<SharedObjectArray<AccessPoint>>(list);
}

/**
 * Find attached access point by MAC address
 */
shared_ptr<AccessPoint> WirelessDomain::findAccessPointByMAC(const MacAddress& macAddr) const
{
   shared_ptr<AccessPoint> ap;
   readLockChildList();
   for(int i = 0; i < getChildList().size(); i++)
   {
      NetObj *curr = getChildList().get(i);
      if ((curr->getObjectClass() == OBJECT_ACCESSPOINT) && static_cast<AccessPoint*>(curr)->getMacAddress().equals(macAddr))
      {
         ap = static_pointer_cast<AccessPoint>(getChildList().getShared(i));
         break;
      }
   }
   unlockChildList();
   return ap;
}

/**
 * Find access point by radio ID (radio interface index)
 */
shared_ptr<AccessPoint> WirelessDomain::findAccessPointByRadioId(uint32_t rfIndex) const
{
   shared_ptr<AccessPoint> ap;
   readLockChildList();
   for(int i = 0; i < getChildList().size(); i++)
   {
      NetObj *curr = getChildList().get(i);
      if ((curr->getObjectClass() == OBJECT_ACCESSPOINT) && static_cast<AccessPoint*>(curr)->isMyRadio(rfIndex))
      {
         ap = static_pointer_cast<AccessPoint>(getChildList().getShared(i));
         break;
      }
   }
   unlockChildList();
   return ap;
}

/**
 * Find attached access point by BSSID
 */
shared_ptr<AccessPoint> WirelessDomain::findAccessPointByBSSID(const BYTE *bssid) const
{
   shared_ptr<AccessPoint> ap;
   readLockChildList();
   for(int i = 0; i < getChildList().size(); i++)
   {
      NetObj *curr = getChildList().get(i);
      if ((curr->getObjectClass() == OBJECT_ACCESSPOINT) &&
          (static_cast<AccessPoint*>(curr)->getMacAddress().equals(bssid) || static_cast<AccessPoint*>(curr)->isMyRadio(bssid)))
      {
         ap = static_pointer_cast<AccessPoint>(getChildList().getShared(i));
         break;
      }
   }
   unlockChildList();
   return ap;
}

/**
 * Find attached access point by serial number
 */
shared_ptr<AccessPoint> WirelessDomain::findAccessPointBySerial(const TCHAR *serial) const
{
   shared_ptr<AccessPoint> ap;
   readLockChildList();
   for(int i = 0; i < getChildList().size(); i++)
   {
      NetObj *curr = getChildList().get(i);
      if ((curr->getObjectClass() == OBJECT_ACCESSPOINT) && !_tcscmp(serial, static_cast<AccessPoint*>(curr)->getSerialNumber()))
      {
         ap = static_pointer_cast<AccessPoint>(getChildList().getShared(i));
         break;
      }
   }
   unlockChildList();
   return ap;
}

/**
 * Find access point a wireless station is associated with, using station's AP match policy
 */
shared_ptr<AccessPoint> WirelessDomain::findAccessPointForStation(const WirelessStationInfo& ws) const
{
   switch(ws.apMatchPolicy)
   {
      case AP_MATCH_BY_BSSID:
         return findAccessPointByBSSID(ws.bssid);
      case AP_MATCH_BY_RFINDEX:
         return findAccessPointByRadioId(ws.rfIndex);
      case AP_MATCH_BY_SERIAL:
         return findAccessPointBySerial(ws.apSerial);
   }
   return shared_ptr<AccessPoint>();
}

/**
 * Get all wireless stations in this domain - stations reported by controller bridge (if configured)
 * and stations registered on wireless controller nodes. Returned array is owned by caller.
 */
ObjectArray<WirelessStationInfo> *WirelessDomain::getWirelessStations()
{
   ObjectArray<WirelessStationInfo> *stations = nullptr;

   WirelessControllerBridge *bridge = getBridgeInterface();
   if (bridge != nullptr)
   {
      stations = bridge->getWirelessStations(this);
      if (stations != nullptr)
      {
         for(int i = 0; i < stations->size(); i++)
         {
            WirelessStationInfo *ws = stations->get(i);
            shared_ptr<AccessPoint> ap = findAccessPointForStation(*ws);
            if (ap != nullptr)
            {
               ws->apObjectId = ap->getId();
               ap->getRadioName(ws->rfIndex, ws->rfName, MAX_OBJECT_NAME);
            }
            else
            {
               ws->apObjectId = 0;
               ws->rfName[0] = 0;
            }
         }
      }
   }
   if (stations == nullptr)
      stations = new ObjectArray<WirelessStationInfo>(0, 64, Ownership::True);

   unique_ptr<SharedObjectArray<Node>> controllers = getControllers();
   for(int i = 0; i < controllers->size(); i++)
   {
      ObjectArray<WirelessStationInfo> *controllerStations = controllers->get(i)->getWirelessStations();
      if (controllerStations != nullptr)
      {
         for(int j = 0; j < controllerStations->size(); j++)
            stations->add(controllerStations->get(j));
         controllerStations->setOwner(Ownership::False);
         delete controllerStations;
      }
   }

   return stations;
}

/**
 * Create NXSL object for this object
 */
NXSL_Value *WirelessDomain::createNXSLObject(NXSL_VM *vm)
{
   return vm->createValue(vm->createObject(&g_nxslWirelessDomainClass, new shared_ptr<WirelessDomain>(self())));
}

/**
 * Get bridge interface for this domain (intended for use by external classes, primarily AccessPoint)
 */
WirelessControllerBridge *WirelessDomain::getBridgeInterface() const
{
   SharedString bridgeName = getCustomAttribute(_T("wlcbridge"));
   if (bridgeName.isNull() || bridgeName.isEmpty())
      return nullptr;
   return GetBridgeInterface(bridgeName);
}
