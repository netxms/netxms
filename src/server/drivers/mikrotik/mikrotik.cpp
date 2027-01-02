/* 
** NetXMS - Network Management System
** Driver for Mikrotik routers
** Copyright (C) 2003-2026 Victor Kirhenshtein
**
** This program is free software; you can redistribute it and/or modify
** it under the terms of the GNU Lesser General Public License as published by
** the Free Software Foundation; either version 3 of the License, or
** (at your option) any later version.
**
** This program is distributed in the hope that it will be useful,
** but WITHOUT ANY WARRANTY; without even the implied warranty of
** MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
** GNU General Public License for more details.
**
** You should have received a copy of the GNU Lesser General Public License
** along with this program; if not, write to the Free Software
** Foundation, Inc., 675 Mass Ave, Cambridge, MA 02139, USA.
**
** File: mikrotik.cpp
**/

#include "mikrotik.h"
#include <netxms-version.h>

/**
 * Get driver name
 */
const wchar_t *MikrotikDriver::getName()
{
   return L"MIKROTIK";
}

/**
 * Get driver version
 */
const wchar_t *MikrotikDriver::getVersion()
{
   return NETXMS_VERSION_STRING;
}

/**
 * Check if given device can be potentially supported by driver
 *
 * @param oid Device OID
 */
int MikrotikDriver::isPotentialDevice(const SNMP_ObjectId& oid)
{
    return oid.equals({ 1, 3, 6, 1, 4, 1, 14988, 1 }) ? 254 : 0;
}

/**
 * Check if given device is supported by driver
 *
 * @param context device context
 * @param oid Device OID
 */
bool MikrotikDriver::isDeviceSupported(DeviceContext *context, const SNMP_ObjectId& oid)
{
    return true;
}

/**
 * Do additional checks on the device required by driver.
 * Driver can set device's custom attributes and driver's data from within this method.
 * If driver's data was set on previous call, same pointer will be passed on all subsequent calls.
 * It is driver's responsibility to destroy existing object if it is to be replaced . One data
 * object should not be used for multiple nodes. Data object may be destroyed by framework when no longer needed.
 *
 * @param context device context
 * @param oid Device OID
 * @param node Node
 * @param driverData pointer to pointer to driver-specific data
 */
void MikrotikDriver::analyzeDevice(DeviceContext *context, const SNMP_ObjectId& oid, NObject *node, DriverData **driverData)
{
   SNMP_Transport *snmp = context->getSNMPTransport();
   if (*driverData == nullptr)
   {
      *driverData = new MikrotikDriverData();
      nxlog_debug_tag(DEBUG_TAG, 8, _T("MikrotikDriver::analyzeDevice: new driver data object created."));
   }
   static_cast<MikrotikDriverData*>(*driverData)->updateDeviceInfo(snmp);
   node->setCustomAttribute(_T(".mikrotik.fdbUsesIfIndex"),
      (SnmpWalkCount(snmp, _T(".1.3.6.1.2.1.17.1.4.1.2")) == 0) ? _T("true") : _T("false"), StateChange::IGNORE);
}

/**
 * Returns true if FDB uses ifIndex instead of bridge port number for referencing interfaces.
 *
 * @return true if FDB uses ifIndex instead of bridge port number for referencing interfaces
 */
bool MikrotikDriver::isFdbUsingIfIndex(const NObject *node, DriverData *driverData)
{
   return node->getCustomAttributeAsBoolean(_T(".mikrotik.fdbUsesIfIndex"), false);
}

/**
 * Get switch forwarding database. RouterOS uses VLAN ID as filtering database ID in dot1qTpFdbTable
 * (0 for entries without VLAN) and implements neither dot1qVlanCurrentTable nor dot1qVlanStaticTable,
 * so server core has nothing to find VLAN ID from and it is set here.
 *
 * @param context device context
 * @param node Node
 * @param driverData driver-specific data previously created in analyzeDevice
 * @return switch forwarding database or NULL on failure
 */
StructArray<ForwardingDatabaseEntry> *MikrotikDriver::getForwardingDatabase(DeviceContext *context, NObject *node, DriverData *driverData)
{
   StructArray<ForwardingDatabaseEntry> *fdb = NetworkDeviceDriver::getForwardingDatabase(context, node, driverData);
   if (fdb == nullptr)
      return nullptr;

   for(int i = 0; i < fdb->size(); i++)
   {
      ForwardingDatabaseEntry *e = fdb->get(i);
      if ((e->vlanId == 0) && (e->fdbId > 0) && (e->fdbId < 4095))
         e->vlanId = static_cast<uint16_t>(e->fdbId);
   }
   return fdb;
}

/**
 * Get hardware information from device.
 *
 * @param context device context
 * @param node Node
 * @param driverData driver data
 * @param hwInfo pointer to hardware information structure to fill
 * @return true if hardware information is available
 */
bool MikrotikDriver::getHardwareInformation(DeviceContext *context, NObject *node, DriverData *driverData, DeviceHardwareInfo *hwInfo)
{
   SNMP_Transport *snmp = context->getSNMPTransport();
   wcscpy(hwInfo->vendor, L"MikroTik");

   SNMP_PDU request(SNMP_GET_REQUEST, SnmpNewRequestId(), snmp->getSnmpVersion());
   request.bindVariable(new SNMP_Variable(_T(".1.3.6.1.2.1.1.1.0")));
   request.bindVariable(new SNMP_Variable(_T(".1.3.6.1.4.1.14988.1.1.7.8.0")));  // Product name
   request.bindVariable(new SNMP_Variable(_T(".1.3.6.1.4.1.14988.1.1.7.3.0")));  // Serial number

   SNMP_PDU *response;
   if (snmp->doRequest(&request, &response) == SNMP_ERR_SUCCESS)
   {
      wchar_t buffer[256];

      const SNMP_Variable *v = response->getVariable(0);
      if ((v != nullptr) && (v->getType() == ASN_OCTET_STRING))
      {
         v->getValueAsString(buffer, 256);
         wchar_t *p = !_tcsnicmp(buffer, L"RouterOS ", 9) ? &buffer[9] : buffer;
         wcslcpy(hwInfo->productCode, p, 32);
      }

      v = response->getVariable(1);
      if ((v != nullptr) && (v->getType() == ASN_OCTET_STRING))
      {
         wcslcpy(hwInfo->productName, v->getValueAsString(buffer, 256), 128);
      }
      else
      {
         // Use product code as product name if product name OID is not supported
         wcscpy(hwInfo->productName, hwInfo->productCode);
      }

      v = response->getVariable(2);
      if ((v != nullptr) && (v->getType() == ASN_OCTET_STRING))
      {
         wcslcpy(hwInfo->serialNumber, v->getValueAsString(buffer, 256), sizeof(hwInfo->serialNumber) / sizeof(wchar_t));
      }

      delete response;
   }
   return true;
}

/**
 * Get firmware information from device: RouterOS as main firmware and RouterBOOT as bootloader.
 *
 * @param context device context
 * @param node Node
 * @param driverData driver data
 * @param firmware list of firmware to fill
 * @return true if firmware information was read from device
 */
bool MikrotikDriver::getFirmwareInformation(DeviceContext *context, NObject *node, DriverData *driverData, StructArray<FirmwareInfo> *firmware)
{
   SNMP_Transport *snmp = context->getSNMPTransport();

   SNMP_PDU request(SNMP_GET_REQUEST, SnmpNewRequestId(), snmp->getSnmpVersion());
   request.bindVariable(new SNMP_Variable({ 1, 3, 6, 1, 4, 1, 14988, 1, 1, 4, 4, 0 }));  // mtxrLicVersion (RouterOS version)
   request.bindVariable(new SNMP_Variable({ 1, 3, 6, 1, 4, 1, 14988, 1, 1, 7, 4, 0 }));  // mtxrFirmwareVersion (RouterBOOT version)
   request.bindVariable(new SNMP_Variable({ 1, 3, 6, 1, 2, 1, 1, 1, 0 }));               // sysDescr

   SNMP_PDU *response;
   if (snmp->doRequest(&request, &response) != SNMP_ERR_SUCCESS)
      return false;

   wchar_t raw[256], version[64];

   // RouterOS version: dedicated OID, or last word of sysDescr ("RouterOS RB2011UiAS-2HnD 7.22.1 (stable)")
   // if device does not have it
   bool found = false;
   const SNMP_Variable *v = response->getVariable(0);
   if ((v != nullptr) && (v->getType() == ASN_OCTET_STRING))
   {
      v->getValueAsString(raw, 256);
      TrimW(raw);
      found = (raw[0] != 0);
   }
   if (!found)
   {
      v = response->getVariable(2);
      if ((v != nullptr) && (v->getType() == ASN_OCTET_STRING))
      {
         wchar_t sysDescr[256];
         v->getValueAsString(sysDescr, 256);
         TrimW(sysDescr);
         wchar_t *p = wcsrchr(sysDescr, L' ');
         if ((p != nullptr) && (p[1] == L'('))
         {
            // Skip release channel in parentheses, it is handled by normalizer
            *p = 0;
            wchar_t *start = wcsrchr(sysDescr, L' ');
            *p = L' ';
            p = start;
         }
         if (p != nullptr)
         {
            wcslcpy(raw, p + 1, 256);
            found = NormalizeRouterOSFirmwareVersion(raw, version, 64);
         }
      }
   }
   if (found)
   {
      NormalizeRouterOSFirmwareVersion(raw, version, 64);
      AddFirmwareInfo(firmware, FirmwareRole::MAIN, L"RouterOS", L"routeros", version, raw);
   }

   // RouterBOOT version is available only on RouterBOARD devices
   v = response->getVariable(1);
   if ((v != nullptr) && (v->getType() == ASN_OCTET_STRING))
   {
      v->getValueAsString(raw, 256);
      TrimW(raw);
      if (raw[0] != 0)
      {
         NormalizeRouterOSFirmwareVersion(raw, version, 64);
         AddFirmwareInfo(firmware, FirmwareRole::BOOTLOADER, L"RouterBOOT", L"routerboot", version, raw);
      }
   }

   delete response;
   return true;
}

/**
 * Find interface by name
 */
static InterfaceInfo *FindInterfaceByName(InterfaceList *ifList, const wchar_t *name)
{
   for(int i = 0; i < ifList->size(); i++)
   {
      InterfaceInfo *iface = ifList->get(i);
      if (!wcscmp(iface->name, name))
         return iface;
   }
   return nullptr;
}

/**
 * Mark bonding membership of all interfaces as unknown
 */
static void SetBondingMembershipUnknown(InterfaceList *ifList)
{
   for(int i = 0; i < ifList->size(); i++)
      ifList->get(i)->aggregateIndex = AGGREGATE_INDEX_UNKNOWN;
}

/**
 * Read bonding membership. RouterOS does not provide it via SNMP, so it is read via SSH from "slaves" property of bonding interfaces.
 * If it cannot be read, membership is marked as unknown so that information from previous successful read is kept.
 */
static void ReadBondingMembership(DeviceContext *context, NObject *node, InterfaceList *ifList)
{
   if (!context->isSSHCommandChannelAvailable() && !context->isSSHInteractiveChannelAvailable())
   {
      nxlog_debug_tag(DEBUG_TAG, 6, L"ReadBondingMembership(%s [%u]): SSH is not available, bonding membership cannot be read", node->getName(), node->getId());
      SetBondingMembershipUnknown(ifList);
      return;
   }

   unique_ptr<ObjectArray<TerseRecord>> bondings(ExecuteTersePrint(context, "/interface bonding print terse without-paging"));
   if (bondings == nullptr)
   {
      nxlog_debug_tag(DEBUG_TAG, 5, L"ReadBondingMembership(%s [%u]): cannot read list of bonding interfaces", node->getName(), node->getId());
      SetBondingMembershipUnknown(ifList);
      return;
   }

   for(int i = 0; i < bondings->size(); i++)
   {
      TerseRecord *r = bondings->get(i);
      const wchar_t *name = r->get(L"name");
      const wchar_t *slaves = r->get(L"slaves");
      if ((name == nullptr) || (slaves == nullptr))
         continue;

      InterfaceInfo *bonding = FindInterfaceByName(ifList, name);
      if (bonding == nullptr)
      {
         nxlog_debug_tag(DEBUG_TAG, 6, L"ReadBondingMembership(%s [%u]): bonding interface \"%s\" not found in interface list", node->getName(), node->getId(), name);
         continue;
      }

      StringList members(slaves, L",");
      for(int j = 0; j < members.size(); j++)
      {
         InterfaceInfo *member = FindInterfaceByName(ifList, members.get(j));
         if ((member != nullptr) && (member != bonding))
         {
            member->aggregateIndex = bonding->index;
            nxlog_debug_tag(DEBUG_TAG, 7, L"ReadBondingMembership(%s [%u]): interface \"%s\" is member of \"%s\"", node->getName(), node->getId(), member->name, name);
         }
      }
   }
}

/**
 * Get list of interfaces for given node
 *
 * @param context device context
 * @param node Node
 */
InterfaceList *MikrotikDriver::getInterfaces(DeviceContext *context, NObject *node, DriverData *driverData, bool useIfXTable)
{
    // Get interface list from standard MIB
    InterfaceList *ifList = NetworkDeviceDriver::getInterfaces(context, node, driverData, useIfXTable);
    if (ifList == nullptr)
        return nullptr;

   // Use interface index as bridge port number only if device does not provide dot1dBasePortTable. Otherwise server core
   // sets port numbers from that table, and interfaces not listed there are not bridge ports.
   bool useIfIndexAsBridgePort = isFdbUsingIfIndex(node, driverData);

   bool hasBondings = false;
   for(int i = 0; i < ifList->size(); i++)
   {
      InterfaceInfo *iface = ifList->get(i);
      if (iface->type == IFTYPE_ETHERNET_CSMACD)
      {
         iface->setPhysicalLocation(0, 1, 0, iface->index);
         if (useIfIndexAsBridgePort)
            iface->bridgePort = iface->index;
      }
      else if (iface->type == IFTYPE_IEEE8023ADLAG)
      {
         hasBondings = true;
      }
   }

   if (hasBondings)
      ReadBondingMembership(context, node, ifList);

   return ifList;
}

/**
 * Translate LLDP port name (port ID subtype 5) to local interface id.
 *
 * @param context device context
 * @param node Node
 * @param driverData driver's data
 * @param lldpName port name received from LLDP MIB
 * @param id interface ID structure to be filled at success
 * @return true if interface identification provided
 */
bool MikrotikDriver::lldpNameToInterfaceId(DeviceContext *context, NObject *node, DriverData *driverData, const TCHAR *lldpName, InterfaceId *id)
{
   // bridged interfaces can be reported by Mikrotik device as bridge/interface or bridge/bonding/interface
   const TCHAR *s = _tcsrchr(lldpName, _T('/'));
   if (s != nullptr)
   {
      id->type = InterfaceIdType::NAME;
      _tcslcpy(id->value.ifName, s + 1, 192);
      return true;
   }
   return false;
}

/**
 * Check switch for wireless capabilities
 *
 * @param context device context
 * @param attributes Node custom attributes
 * @param driverData optional pointer to user data
 */
bool MikrotikDriver::isWirelessAccessPoint(DeviceContext *context, NObject *node, DriverData *driverData)
{
   SNMP_Transport *snmp = context->getSNMPTransport();
   int count = 0;
   SnmpWalk(snmp, _T(".1.3.6.1.4.1.14988.1.1.1.3.1.4"),
      [&count] (SNMP_Variable *var) -> uint32_t
      {
         count++;
         return SNMP_ERR_SUCCESS;
      });
   return count > 0;
}

/**
 * Handler for access point enumeration - adopted
 */
static uint32_t HandlerRadioList(SNMP_Variable *var, SNMP_Transport *snmp, StructArray<RadioInterfaceInfo> *rifList)
{
   const SNMP_ObjectId& name = var->getName();
   size_t nameLen = name.length();
   uint32_t oid[MAX_OID_LEN];
   memcpy(oid, name.value(), nameLen * sizeof(uint32_t));
   uint32_t rifIndex = oid[nameLen - 1];

   SNMP_PDU request(SNMP_GET_REQUEST, SnmpNewRequestId(), snmp->getSnmpVersion());

   oid[nameLen - 2] = 5;   // mtxrWlApBssid
   request.bindVariable(new SNMP_Variable(oid, nameLen));

   oid[nameLen - 2] = 7;   // mtxrWlApFreq
   request.bindVariable(new SNMP_Variable(oid, nameLen));

   static uint32_t ifDescr[] = { 1, 3, 6, 1, 2, 1, 2, 2, 1, 2 };
   memcpy(oid, ifDescr, 10 * sizeof(uint32_t));
   oid[10] = rifIndex;
   request.bindVariable(new SNMP_Variable(oid, 11));

   oid[9] = 6; // ifPhysAddress
   request.bindVariable(new SNMP_Variable(oid, 11));

   SNMP_PDU *response;
   if (snmp->doRequest(&request, &response) == SNMP_ERR_SUCCESS)
   {
      if (response->getNumVariables() == 4)
      {
         MacAddress bssid = response->getVariable(0)->getValueAsMACAddr();

         // At least some Mikrotik devices returns empty BSSID - use radio interface MAC in that case
         if (!bssid.isValid())
            bssid = response->getVariable(3)->getValueAsMACAddr();

         RadioInterfaceInfo *radio = rifList->addPlaceholder();
         memset(radio, 0, sizeof(RadioInterfaceInfo));
         response->getVariable(2)->getValueAsString(radio->name, 64);
         var->getValueAsString(radio->ssid, MAX_SSID_LENGTH);
         radio->index = rifIndex;
         radio->ifIndex = rifIndex;
         memcpy(radio->bssid, bssid.value(), MAC_ADDR_LENGTH);
         radio->frequency = static_cast<uint16_t>(response->getVariable(1)->getValueAsUInt());
         radio->band = WirelessFrequencyToBand(radio->frequency);
         radio->channel = WirelessFrequencyToChannel(radio->frequency);

         TCHAR bssidText[64];
         nxlog_debug_tag(DEBUG_TAG, 6, _T("Radio: index=%u name=%s ssid=%s bssid=%s"), rifIndex, radio->name, radio->ssid, bssid.toString(bssidText));
      }
      delete response;
   }

   return SNMP_ERR_SUCCESS;
}

/**
 * Get list of radio interfaces for standalone access point. Default implementation always return NULL.
 *
 * @param context device context
 * @param node Node
 * @param driverData driver-specific data previously created in analyzeDevice
 * @return list of radio interfaces for standalone access point
 */
StructArray<RadioInterfaceInfo> *MikrotikDriver::getRadioInterfaces(DeviceContext *context, NObject *node, DriverData *driverData)
{
   SNMP_Transport *snmp = context->getSNMPTransport();
   auto rifList = new StructArray<RadioInterfaceInfo>(0, 4);
   if (SnmpWalk(snmp, _T(".1.3.6.1.4.1.14988.1.1.1.3.1.4"), HandlerRadioList, rifList) != SNMP_ERR_SUCCESS)
   {
      delete rifList;
      return nullptr;
   }
   return rifList;
}

/**
 * Handler for mobile units enumeration
 */
static void AddWirelessStation(SNMP_Variable *var, SNMP_Transport *snmp, ObjectArray<WirelessStationInfo> *wsList)
{
   const SNMP_ObjectId& name = var->getName();
   uint32_t apIndex = name.getElement(name.length() - 1);

   WirelessStationInfo *info = new WirelessStationInfo();
   info->ipAddr = InetAddress();
   info->vlan = 1;
   info->rfIndex = apIndex;
   info->apMatchPolicy = AP_MATCH_BY_RFINDEX;
   info->rssi = var->getValueAsInt();

   size_t base = name.length() - 7;
   for(size_t i = 0; i < 6; i++)
      info->macAddr[i] = name.getElement(i + base);

   uint32_t oid[] = {1, 3, 6, 1, 4, 1, 14988, 1, 1, 1, 3, 1, 4, apIndex};
   if (SnmpGet(snmp->getSnmpVersion(), snmp, nullptr, oid, sizeof(oid) / sizeof(uint32_t), info->ssid, sizeof(info->ssid), SG_STRING_RESULT) != SNMP_ERR_SUCCESS)
   {
      info->ssid[0] = 0;
   }

   wsList->add(info);
}

/**
 * Get registered wireless stations (clients)
 *
 * @param context device context
 * @param attributes Node custom attributes
 * @param driverData optional pointer to user data
 */
ObjectArray<WirelessStationInfo> *MikrotikDriver::getWirelessStations(DeviceContext *context, NObject *node, DriverData *driverData)
{
   SNMP_Transport *snmp = context->getSNMPTransport();
   ObjectArray<WirelessStationInfo> *wsList = new ObjectArray<WirelessStationInfo>(0, 16, Ownership::True);
   if (SnmpWalk(snmp, { 1, 3, 6, 1, 4, 1, 14988, 1, 1, 1, 2, 1, 3 }, // mtxrWlRtabStrength
      [wsList, snmp] (SNMP_Variable *v) -> uint32_t
      {
         AddWirelessStation(v, snmp, wsList);
         return SNMP_ERR_SUCCESS;
      }) != SNMP_ERR_SUCCESS)
   {
      delete wsList;
      wsList = nullptr;
   }
   return wsList;
}

/**
 * Get list of metrics supported by driver
 *
 * @param context device context
 * @param node Node
 * @param driverData driver-specific data previously created in analyzeDevice
 * @return list of metrics supported by driver or NULL on error
 */

ObjectArray<AgentParameterDefinition> *MikrotikDriver::getAvailableMetrics(DeviceContext *context, NObject *node, DriverData *driverData)
{
   ObjectArray<AgentParameterDefinition> *metrics = new ObjectArray<AgentParameterDefinition>(16, 16, Ownership::True);
   registerHostMibMetrics(metrics);
   static_cast<MikrotikDriverData*>(driverData)->registerMetrics(metrics);
   return metrics;
}

/**
 * Get value of given metric
 *
 * @param context device context
 * @param node Node
 * @param driverData driver-specific data previously created in analyzeDevice
 * @param name metric name
 * @param value buffer for metric value (size at least MAX_RESULT_LENGTH)
 * @param size buffer size
 * @return data collection error code
 */
DataCollectionError MikrotikDriver::getMetric(DeviceContext *context, NObject *node, DriverData *driverData, const TCHAR *name, TCHAR *value, size_t size)
{
   SNMP_Transport *snmp = context->getSNMPTransport();
   if (driverData == nullptr)
      return DCE_COLLECTION_ERROR;

   MikrotikDriverData *d = static_cast<MikrotikDriverData*>(driverData);

   DataCollectionError rc = getHostMibMetric(snmp, d, name, value, size);
   if (rc != DCE_NOT_SUPPORTED)
      return rc;

   TCHAR oid[64];
   if (!d->getMetricOID(name, snmp, oid))
   {
      nxlog_debug_tag(DEBUG_TAG, 7, _T("MikrotikDriver::getMetric(%s [%u]): OID for metric \"%s\" not found"), driverData->getNodeName(), driverData->getNodeId(), name);
      return DCE_NOT_SUPPORTED;
   }

   nxlog_debug_tag(DEBUG_TAG, 7, _T("MikrotikDriver::getMetric(%s [%u]): metric name \"%s\" resolved to OID %s"), driverData->getNodeName(), driverData->getNodeId(), name, oid);
   return (SnmpGetEx(snmp, oid, nullptr, 0, value, size * sizeof(TCHAR), SG_STRING_RESULT) == SNMP_ERR_SUCCESS) ? DCE_SUCCESS : DCE_COMM_ERROR;
}

/**
 * Check if driver can provide additional metrics
 */
bool MikrotikDriver::hasMetrics()
{
   return true;
}

/**
 * Get SSH driver hints for MikroTik RouterOS devices
 */
void MikrotikDriver::getSSHDriverHints(SSHDriverHints *hints) const
{
   // RouterOS prompt patterns:
   // - Root menu: [admin@MikroTik] >
   // - Submenu: [admin@MikroTik] /ip address>
   // - With safe mode: [admin@MikroTik] <SAFE>>
   // Username and hostname can contain letters, numbers, dashes, underscores
   hints->promptPattern = "\\[[\\w.-]+@[\\w.-]+\\]\\s*(<SAFE>)?\\s*(/[\\w/ -]*)?[>]\\s*$";
   hints->enabledPromptPattern = nullptr;  // RouterOS doesn't have enable mode

   // No enable/privilege escalation in RouterOS
   // Permissions are based on user group membership
   hints->enableCommand = nullptr;
   hints->enablePromptPattern = nullptr;

   // RouterOS doesn't paginate SSH output by default
   // But if configured, it may show: -- [Q quit|D dump|down]
   hints->paginationDisableCmd = nullptr;  // Not needed for SSH
   hints->paginationPrompt = "-- \\[Q quit";
   hints->paginationContinue = " ";

   // Exit command
   hints->exitCommand = "/quit";

   // Test command for verifying command mode support
   hints->testCommand = ":put netxms_test";
   hints->testCommandPattern = "netxms_test";

   // RouterOS echoes each character on a separate line
   hints->charByCharEcho = true;

   // Timeouts (RouterOS is generally responsive)
   hints->commandTimeout = 30000;
   hints->connectTimeout = 10000;
}

/**
 * Check if config backup is supported
 */
bool MikrotikDriver::isConfigBackupSupported(DeviceContext *ctx)
{
   return true;
}

/**
 * Get running configuration. Prefers SSH command channel, falls back to interactive.
 */
bool MikrotikDriver::getRunningConfig(DeviceContext *ctx, ByteStream *output)
{
   if (ctx->isSSHCommandChannelAvailable())
      return ctx->executeSSHCommand("/export", output);

   SSHInteractiveChannel *ssh = ctx->getInteractiveSSH();
   if (ssh == nullptr)
      return false;
   return ssh->executeCommand("/export", output);
}

/**
 * Driver entry point
 */
DECLARE_NDD_ENTRY_POINT(MikrotikDriver);

/**
 * DLL entry point
 */
#ifdef _WIN32

BOOL WINAPI DllMain(HINSTANCE hInstance, DWORD dwReason, LPVOID lpReserved)
{
	if (dwReason == DLL_PROCESS_ATTACH)
		DisableThreadLibraryCalls(hInstance);
	return TRUE;
}

#endif
