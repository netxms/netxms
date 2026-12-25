/*
** nddload - command line tool for network device driver testing
** Copyright (C) 2013-2024 Raden Solutions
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
** File: nddload.cpp
**
**/

#include <nms_util.h>
#include <nxsnmp.h>
#include <nxsrvapi.h>
#include <nddrv.h>
#include <netxms_getopt.h>
#include <netxms-version.h>

NETXMS_EXECUTABLE_HEADER(nddload)

/**
 * Driver data
 */
static DriverData *s_driverData = nullptr;
static NObject s_object;
static TCHAR *s_driverName = nullptr;
static ObjectArray<NetworkDeviceDriver> *s_drivers = nullptr;

/**
 * Options
 */
static bool s_showAccessPoints = false;
static bool s_showInterfaces = false;
static bool s_showMetrics = false;
static bool s_selectDriver = false;
static bool s_jsonOutput = false;
static bool s_checkOnly = false;
static bool s_showRadioInterfaces = false;
static bool s_showVLANs = false;
static bool s_showWirelessStations = false;

/**
 * Access point state to text
 */
static const TCHAR *ApStateToText(AccessPointState state)
{
   switch(state)
   {
      case AP_DOWN:
         return _T("DOWN");
      case AP_UNPROVISIONED:
         return _T("UNPROVISIONED");
      case AP_UP:
         return _T("UP");
      default:
         return _T("UNKNOWN");
   }
}

/**
 * Print access points reported by wireless switch
 */
static void PrintAccessPoints(NetworkDeviceDriver *driver, SNMP_Transport *transport)
{
   SnmpDeviceContext context(transport);
   ObjectArray<AccessPointInfo> *apInfo = driver->getAccessPoints(&context, &s_object, s_driverData);
   if (apInfo == nullptr)
   {
      _tprintf(_T("\nAccess point list is not available\n"));
      return;
   }

   _tprintf(_T("\nAccess points:\n"));
   for (int i = 0; i < apInfo->size(); i++)
   {
      AccessPointInfo *info = apInfo->get(i);

      TCHAR buff[64];
      _tprintf(
         _T("   %s\n")
         _T("      MAC address ... %s\n")
         _T("      State ......... %s\n")
         _T("      Model ......... %s\n")
         _T("      Serial ........ %s\n"),
         info->getName(),
         info->getMacAddr().toString(buff),
         ApStateToText(info->getState()),
         info->getModel(),
         info->getSerial());
      const StructArray<RadioInterfaceInfo>& interfaces = info->getRadioInterfaces();
      _tprintf(_T("      Radio Interfaces:\n"));
      for (int j = 0; j < interfaces.size(); j++)
      {
         RadioInterfaceInfo *rif = interfaces.get(j);
         _tprintf(
            _T("         %s\n")
            _T("            Index ...... %u\n")
            _T("            ifIndex .... %u\n")
            _T("            BSSID ...... %s\n")
            _T("            SSID ....... %s\n")
            _T("            Channel .... %u\n")
            _T("            Power mW ... %d\n")
            _T("            Power dBm .. %d\n"),
            rif->name, rif->index, rif->ifIndex, MACToStr(rif->bssid, buff), rif->ssid, rif->channel, rif->powerMW, rif->powerDBm);
      }
   }
   delete apInfo;
}

/**
 * Print radio interfaces points reported by wireless access point
 */
static void PrintRadioInterfaces(NetworkDeviceDriver *driver, SNMP_Transport *transport)
{
   SnmpDeviceContext context(transport);
   StructArray<RadioInterfaceInfo> *radios = driver->getRadioInterfaces(&context, &s_object, s_driverData);
   if (radios == nullptr)
   {
      _tprintf(_T("\nRadio interface list is not available\n"));
      return;
   }

   _tprintf(_T("Radio Interfaces:\n"));
   for (int i = 0; i < radios->size(); i++)
   {
      RadioInterfaceInfo *rif = radios->get(i);
      TCHAR buff[64];
      _tprintf(
         _T("   %s\n")
         _T("      Index ...... %u\n")
         _T("      ifIndex .... %u\n")
         _T("      BSSID ...... %s\n")
         _T("      SSID ....... %s\n")
         _T("      Channel .... %u\n")
         _T("      Power mW ... %d\n")
         _T("      Power dBm .. %d\n"),
         rif->name, rif->index, rif->ifIndex, MACToStr(rif->bssid, buff), rif->ssid, rif->channel, rif->powerMW, rif->powerDBm);
   }
   delete radios;
}

/**
 * Print wireless stations (clients) reported by wireless switch
 */
static void PrintWirelessStations(NetworkDeviceDriver *driver, SNMP_Transport *transport)
{
   SnmpDeviceContext context(transport);
   ObjectArray<WirelessStationInfo> *wsInfo = driver->getWirelessStations(&context, &s_object, s_driverData);
   if (wsInfo == nullptr)
   {
      _tprintf(_T("\nWireless station list is not available\n"));
      return;
   }

   _tprintf(_T("\nWireless stations:\n"));
   for (int i = 0; i < wsInfo->size(); i++)
   {
      WirelessStationInfo *info = wsInfo->get(i);

      TCHAR macBuff[64];
      TCHAR ipBuff[64];
      _tprintf(_T("   %s - %-15s - vlan %-3d - rf %-2d - %s\n"),
            MACToStr(info->macAddr, macBuff),
            info->ipAddr.toString(ipBuff),
            info->vlan,
            info->rfIndex,
            info->ssid
            );
   }
   delete wsInfo;
}

/**
 * Print network interfaces
 */
static void PrintInterfaces(NetworkDeviceDriver *driver, SNMP_Transport *transport)
{
   SnmpDeviceContext context(transport);
   InterfaceList *ifList = driver->getInterfaces(&context, &s_object, s_driverData, true);
   if (ifList != nullptr)
   {
      if (ifList->size() > 0)
      {
         _tprintf(_T("\nInterfaces:\n"));
         for(int i = 0; i < ifList->size(); i++)
         {
            InterfaceInfo *iface = ifList->get(i);
            TCHAR macAddrText[64];
            _tprintf(_T("   %s\n")
                     _T("      Index ..........: %u\n")
                     _T("      Bridge port ....: %u\n")
                     _T("      Alias ..........: %s\n")
                     _T("      Description ....: %s\n")
                     _T("      Type ...........: %u\n")
                     _T("      Speed ..........: ") UINT64_FMT _T("\n")
                     _T("      MAC address ....: %s\n")
                     _T("      Is physical ....: %s\n"),
                  iface->name, iface->index, iface->bridgePort, iface->alias, iface->description, iface->type, iface->speed,
                  MACToStr(iface->macAddr, macAddrText), iface->isPhysicalPort ? _T("yes") : _T("no"));
            if (iface->isPhysicalPort)
            {
               TCHAR location[64];
               _tprintf(_T("      Location .......: %s\n"), iface->location.toString(location, 64));
            }
            if (!iface->ipAddrList.isEmpty())
            {
               _tprintf(_T("      IP address list:\n"));
               for(int j = 0; j < iface->ipAddrList.size(); j++)
               {
                  const InetAddress& ipAddr = iface->ipAddrList.get(j);
                  _tprintf(_T("         %s/%d\n"), ipAddr.toString().cstr(), ipAddr.getMaskBits());
               }
            }
         }
      }
      else
      {
         _tprintf(_T("\nInterface list is empty\n"));
      }
      delete ifList;
   }
   else
   {
      _tprintf(_T("\nInterface list is not available\n"));
   }
}

/**
 * Print VLANs
 */
static void PrintVLANs(NetworkDeviceDriver *driver, SNMP_Transport *transport)
{
   SnmpDeviceContext context(transport);
   VlanList *vlanList = driver->getVlans(&context, &s_object, s_driverData);
   if (vlanList != nullptr)
   {
      if (vlanList->size() > 0)
      {
         _tprintf(_T("\nVLANs:\n"));
         for(int i = 0; i < vlanList->size(); i++)
         {
            VlanInfo *vlan = vlanList->get(i);

            StringBuffer portList;
            TCHAR locationBuffer[64];
            for(int j = 0; j < vlan->getNumPorts(); j++)
            {
               const VlanPortInfo *port = vlan->getPort(j);
               if (!portList.isEmpty())
                  portList.append(_T(", "));
               switch(vlan->getPortReferenceMode())
               {
                  case VLAN_PRM_IFINDEX:
                  case VLAN_PRM_BPORT:
                     portList.append(port->portId);
                     break;
                  case VLAN_PRM_PHYLOC:
                     portList.append(port->location.toString(locationBuffer, 64));
                     break;
               }
            }

            _tprintf(_T("   %4d \"%s\" (%s)\n"), vlan->getVlanId(), vlan->getName(), portList.cstr());
         }
      }
      else
      {
         _tprintf(_T("\nVLAN list is empty\n"));
      }
      delete vlanList;
   }
   else
   {
      _tprintf(_T("\nVLAN list is not available\n"));
   }
}

/**
 * Print attribute
 */
static EnumerationCallbackResult PrintAttributeCallback(const TCHAR *key, const void *value, void *data)
{
   _tprintf(_T("   %s = %s\n"), key, (const TCHAR *)value);
   return _CONTINUE;
}

/**
 * Get SNMP object ID of the device. Device that does not report it is handled as device with empty object ID.
 */
static bool GetDeviceObjectId(SNMP_Transport *transport, SNMP_ObjectId *oid)
{
   uint32_t rc = SnmpGet(transport->getSnmpVersion(), transport, { 1, 3, 6, 1, 2, 1, 1, 2, 0 }, oid, 0, SG_OBJECT_ID_RESULT);
   if ((rc != SNMP_ERR_SUCCESS) && (rc != SNMP_ERR_NO_OBJECT))
   {
      fprintf(stderr, "Cannot get device OID (%ls)\n", SnmpGetErrorText(rc));
      return false;
   }
   return true;
}

/**
 * Driver candidate
 */
struct Candidate
{
   int priority;
   int index;
   NetworkDeviceDriver *driver;
};

/**
 * Select driver from loaded module the way server does it: candidates are ranked by priority returned by
 * isPotentialDevice() (registration order within same priority) and first one that confirms the device
 * with isDeviceSupported() is selected. If JSON array is given, checked candidates are added to it,
 * otherwise they are printed.
 */
static NetworkDeviceDriver *SelectDriver(SNMP_Transport *transport, const SNMP_ObjectId& oid, json_t *output)
{
   StructArray<Candidate> candidates;
   for(int i = 0; i < s_drivers->size(); i++)
   {
      Candidate c;
      c.priority = std::min(s_drivers->get(i)->isPotentialDevice(oid), 255);
      c.index = i;
      c.driver = s_drivers->get(i);
      if (c.priority > 0)
         candidates.add(c);
   }
   candidates.sort(
      [] (const Candidate *c1, const Candidate *c2) -> int
      {
         return (c1->priority != c2->priority) ? c2->priority - c1->priority : c1->index - c2->index;
      });

   SnmpDeviceContext context(transport);
   for(int i = 0; i < candidates.size(); i++)
   {
      Candidate *c = candidates.get(i);
      bool supported = c->driver->isDeviceSupported(&context, oid);
      if (output != nullptr)
      {
         json_t *e = json_object();
         json_object_set_new(e, "name", json_string_w(c->driver->getName()));
         json_object_set_new(e, "priority", json_integer(c->priority));
         json_object_set_new(e, "supported", json_boolean(supported));
         json_array_append_new(output, e);
      }
      else
      {
         _tprintf(_T("Candidate driver %s, priority %d: %s\n"), c->driver->getName(), c->priority, supported ? _T("device is supported") : _T("device is not supported"));
      }
      if (supported)
         return c->driver;
   }
   return nullptr;
}

/**
 * Print metrics provided by driver for this device with their current values
 */
static void PrintMetrics(NetworkDeviceDriver *driver, SNMP_Transport *transport)
{
   SnmpDeviceContext context(transport);
   ObjectArray<AgentParameterDefinition> *metrics = driver->hasMetrics() ? driver->getAvailableMetrics(&context, &s_object, s_driverData) : nullptr;
   if (metrics == nullptr)
   {
      _tprintf(_T("\nMetrics are not available\n"));
      return;
   }

   _tprintf(_T("\nMetrics (%d):\n"), metrics->size());
   for(int i = 0; i < metrics->size(); i++)
   {
      AgentParameterDefinition *m = metrics->get(i);
      wchar_t value[MAX_RESULT_LENGTH];
      DataCollectionError rc = driver->getMetric(&context, &s_object, s_driverData, m->getName(), value, MAX_RESULT_LENGTH);
      if (rc == DCE_SUCCESS)
         _tprintf(_T("   %s = %s   [%s]\n"), m->getName(), value, m->getDescription());
      else
         _tprintf(_T("   %s: error %hs   [%s]\n"), m->getName(), DataCollectionErrorName(rc), m->getDescription());
   }
   delete metrics;
}

/**
 * Print all information that driver provides for the device as JSON document
 */
static void PrintDeviceInformationAsJson(NetworkDeviceDriver *driver, SNMP_Transport *transport, const SNMP_ObjectId& oid, json_t *candidates)
{
   json_t *root = json_object();
   json_object_set_new(root, "sysObjectId", json_string_w(oid.toString()));
   json_object_set_new(root, "candidates", candidates);
   if (driver == nullptr)
   {
      json_object_set_new(root, "driver", json_null());
   }
   else
   {
      json_object_set_new(root, "driver", json_string_w(driver->getName()));
      json_object_set_new(root, "priority", json_integer(driver->isPotentialDevice(oid)));

      SnmpDeviceContext context(transport);
      driver->analyzeDevice(&context, oid, &s_object, &s_driverData);
      json_object_set_new(root, "customAttributes", s_object.getCustomAttributesAsJson());

      DeviceHardwareInfo hwInfo;
      memset(&hwInfo, 0, sizeof(hwInfo));
      if (driver->getHardwareInformation(&context, &s_object, s_driverData, &hwInfo))
      {
         json_t *hardware = json_object();
         json_object_set_new(hardware, "vendor", json_string_w(hwInfo.vendor));
         json_object_set_new(hardware, "productName", json_string_w(hwInfo.productName));
         json_object_set_new(hardware, "productCode", json_string_w(hwInfo.productCode));
         json_object_set_new(hardware, "productVersion", json_string_w(hwInfo.productVersion));
         json_object_set_new(hardware, "serialNumber", json_string_w(hwInfo.serialNumber));
         json_object_set_new(root, "hardware", hardware);
      }
      else
      {
         json_object_set_new(root, "hardware", json_null());
      }

      StructArray<FirmwareInfo> firmware;
      if (driver->getFirmwareInformation(&context, &s_object, s_driverData, &firmware))
      {
         json_t *list = json_array();
         for(int i = 0; i < firmware.size(); i++)
            json_array_append_new(list, firmware.get(i)->toJson());
         json_object_set_new(root, "firmware", list);
      }
      else
      {
         json_object_set_new(root, "firmware", json_null());
      }

      InterfaceList *ifList = driver->getInterfaces(&context, &s_object, s_driverData, true);
      if (ifList != nullptr)
      {
         json_t *list = json_array();
         for(int i = 0; i < ifList->size(); i++)
         {
            InterfaceInfo *iface = ifList->get(i);
            json_t *e = json_object();
            json_object_set_new(e, "index", json_integer(iface->index));
            json_object_set_new(e, "name", json_string_w(iface->name));
            json_object_set_new(e, "description", json_string_w(iface->description));
            json_object_set_new(e, "type", json_integer(iface->type));
            json_object_set_new(e, "physicalPort", json_boolean(iface->isPhysicalPort));
            if (iface->isPhysicalPort)
            {
               wchar_t location[64];
               json_object_set_new(e, "location", json_string_w(iface->location.toString(location, 64)));
            }
            json_array_append_new(list, e);
         }
         json_object_set_new(root, "interfaces", list);
         delete ifList;
      }
      else
      {
         json_object_set_new(root, "interfaces", json_null());
      }

      ObjectArray<AgentParameterDefinition> *metrics = driver->hasMetrics() ? driver->getAvailableMetrics(&context, &s_object, s_driverData) : nullptr;
      if (metrics != nullptr)
      {
         json_t *list = json_array();
         for(int i = 0; i < metrics->size(); i++)
         {
            AgentParameterDefinition *m = metrics->get(i);
            json_t *e = m->toJson();
            wchar_t value[MAX_RESULT_LENGTH];
            DataCollectionError rc = driver->getMetric(&context, &s_object, s_driverData, m->getName(), value, MAX_RESULT_LENGTH);
            if (rc == DCE_SUCCESS)
               json_object_set_new(e, "value", json_string_w(value));
            else
               json_object_set_new(e, "error", json_string(DataCollectionErrorName(rc)));
            json_array_append_new(list, e);
         }
         json_object_set_new(root, "metrics", list);
         delete metrics;
      }
      else
      {
         json_object_set_new(root, "metrics", json_null());
      }
   }

   char *text = json_dumps(root, JSON_INDENT(2));
   puts(text);
   MemFree(text);
   json_decref(root);
}

/**
 * Connect to device
 */
static bool ConnectToDevice(NetworkDeviceDriver *driver, SNMP_Transport *transport)
{
   SnmpDeviceContext context(transport);
   SNMP_ObjectId oid;
   if (!GetDeviceObjectId(transport, &oid))
      return false;

   TCHAR oidText[256];
   _tprintf(_T("Device OID: %s\n"), oid.toString(oidText, 256));

   int pri = driver->isPotentialDevice(oid);
   if (pri <= 0)
   {
      _tprintf(_T("Driver is not suitable for device\n"));
      return false;
   }

   _tprintf(_T("Potential driver, priority %d\n"), pri);

   if (!driver->isDeviceSupported(&context, oid))
   {
      _tprintf(_T("Device is not supported by driver\n"));
      return false;
   }

   _tprintf(_T("Device is supported by driver\n"));

   driver->analyzeDevice(&context, oid, &s_object, &s_driverData);
   _tprintf(_T("Custom attributes after device analyze:\n"));
   auto attributes = s_object.getCustomAttributes();
   attributes->forEach(PrintAttributeCallback, nullptr);
   delete attributes;
   return true;
}

/**
 * Print device information
 */
static void PrintDeviceInformation(NetworkDeviceDriver *driver, SNMP_Transport *transport)
{
   SnmpDeviceContext context(transport);
   bool isWLC = false, isWAP = false;
   if (driver->isWirelessController(&context, &s_object, s_driverData))
   {
      _tprintf(_T("Device is a wireless controller\n"));
      _tprintf(_T("Cluster mode: %d\n"), driver->getClusterMode(&context, &s_object, s_driverData));
      isWLC = true;
   }
   else if (driver->isWirelessAccessPoint(&context, &s_object, s_driverData))
   {
      _tprintf(_T("Device is a wireless access point\n"));
      isWAP = true;
   }
   else
   {
      _tprintf(_T("Device is not a wireless controller nor access point\n"));
   }

   DeviceHardwareInfo hwInfo;
   memset(&hwInfo, 0, sizeof(hwInfo));
   if (driver->getHardwareInformation(&context, &s_object, s_driverData, &hwInfo))
   {
      _tprintf(_T("\nDevice hardware information:\n")
               _T("   Vendor ...........: %s\n")
               _T("   Product name .....: %s\n")
               _T("   Product code .....: %s\n")
               _T("   Product version ..: %s\n")
               _T("   Serial number ....: %s\n"),
               hwInfo.vendor, hwInfo.productName, hwInfo.productCode, hwInfo.productVersion, hwInfo.serialNumber);
   }
   else
   {
      _tprintf(_T("\nDevice hardware information is not available\n"));
   }

   StructArray<FirmwareInfo> firmware;
   if (driver->getFirmwareInformation(&context, &s_object, s_driverData, &firmware))
   {
      _tprintf(_T("\nFirmware information:\n"));
      for(int i = 0; i < firmware.size(); i++)
      {
         const FirmwareInfo *fw = firmware.get(i);
         _tprintf(_T("   %s: role=%s component=%d platform=\"%s\" version=\"%s\" raw=\"%s\"\n"),
                  fw->name, FirmwareRoleName(fw->role), fw->componentIndex, fw->platform, fw->version, fw->raw);
      }
   }
   else
   {
      _tprintf(_T("\nFirmware information is not available\n"));
   }

   if (s_showMetrics)
      PrintMetrics(driver, transport);

   if (s_showInterfaces)
      PrintInterfaces(driver, transport);

   if (s_showVLANs)
      PrintVLANs(driver, transport);

   if (isWLC && s_showAccessPoints)
      PrintAccessPoints(driver, transport);

   if (isWAP && s_showRadioInterfaces)
      PrintRadioInterfaces(driver, transport);

   if ((isWLC || isWAP) && s_showWirelessStations)
      PrintWirelessStations(driver, transport);
}

/**
 * Load driver module and report drivers created by it, without connecting to any device. Module that reads driver
 * definitions from files reports number of errors in them through variable nddProfileErrorCount (messages are
 * written to log, which is printed to standard error). Returns process exit code.
 */
static int CheckDriverModule(const char *module)
{
   wchar_t errorText[1024];
   wchar_t *wmodule = WideStringFromMBString(module);
   HMODULE hModule = DLOpen(wmodule, errorText);
   MemFree(wmodule);
   if (hModule == nullptr)
   {
      WriteToTerminalEx(L"Cannot load driver: %s\n", errorText);
      return 1;
   }

   int *apiVersion = static_cast<int*>(DLGetSymbolAddr(hModule, "nddAPIVersion", errorText));
   ObjectArray<NetworkDeviceDriver> *(* CreateInstances)() = DLGetFunctionAddr<ObjectArray<NetworkDeviceDriver> *(*)()>(hModule, "nddCreateInstances", errorText);
   if ((apiVersion == nullptr) || (CreateInstances == nullptr) || (*apiVersion != NDDRV_API_VERSION))
   {
      _tprintf(_T("Required entry points missing or driver API version mismatch\n"));
      return 1;
   }

   ObjectArray<NetworkDeviceDriver> *drivers = CreateInstances();
   if (drivers == nullptr)
   {
      _tprintf(_T("Initialization of network device driver failed\n"));
      return 1;
   }

   StringSet names;
   int errors = 0;
   for(int i = 0; i < drivers->size(); i++)
   {
      const wchar_t *name = drivers->get(i)->getName();
      if (names.contains(name))
      {
         _tprintf(_T("Duplicate driver name %s\n"), name);
         errors++;
      }
      names.add(name);
      _tprintf(_T("Driver %s (version %s) loaded\n"), name, drivers->get(i)->getVersion());
   }

   int *moduleErrors = static_cast<int*>(DLGetSymbolAddr(hModule, "nddProfileErrorCount", errorText));
   if (moduleErrors != nullptr)
      errors += *moduleErrors;
   _tprintf(_T("%d drivers loaded, %d errors\n"), drivers->size(), errors);
   return (errors > 0) ? 1 : 0;
}

/**
 * Load driver and execute probes
 */
static void LoadDriver(const char *driver, const char *host, SNMP_Version snmpVersion, int snmpPort, const char *community, const shared_ptr<AgentConnection>& agentConnection)
{
   wchar_t errorText[1024];
   wchar_t *wdriver = WideStringFromMBString(driver);
   HMODULE hModule = DLOpen(wdriver, errorText);
   MemFree(wdriver);
   if (hModule == nullptr)
   {
      WriteToTerminalEx(L"Cannot load driver: %s\n", errorText);
      return;
   }

   SNMP_Transport *transport;
   if (agentConnection == nullptr)
   {
      transport = new SNMP_UDPTransport();
      static_cast<SNMP_UDPTransport*>(transport)->createUDPTransport(InetAddress::resolveHostName(host), snmpPort);
   }
   else
   {
      transport = new SNMP_ProxyTransport(agentConnection, InetAddress::resolveHostName(host), snmpPort);
   }
   transport->setSnmpVersion(snmpVersion);
   transport->setSecurityContext(SNMP_SecurityContext(community));

   int *apiVersion = static_cast<int*>(DLGetSymbolAddr(hModule, "nddAPIVersion", errorText));
   ObjectArray<NetworkDeviceDriver> *(* CreateInstances)() = DLGetFunctionAddr<ObjectArray<NetworkDeviceDriver> *(*)()>(hModule, "nddCreateInstances", errorText);
   if ((apiVersion != nullptr) && (CreateInstances != nullptr))
   {
      if (*apiVersion == NDDRV_API_VERSION)
      {
         s_drivers = CreateInstances();
         if (s_drivers != nullptr)
         {
            NetworkDeviceDriver *driver = s_drivers->get(0);
            for(int i = 0; i < s_drivers->size(); i++)
            {
               if (!s_selectDriver && !s_jsonOutput)
                  _tprintf(_T("Driver %s (version %s) loaded\n"), s_drivers->get(i)->getName(), s_drivers->get(i)->getVersion());
               if ((s_driverName != nullptr) && !_tcsicmp(s_driverName, s_drivers->get(i)->getName()))
               {
                  driver = s_drivers->get(i);
               }
            }

            if (s_selectDriver || s_jsonOutput)
            {
               SNMP_ObjectId oid;
               if (GetDeviceObjectId(transport, &oid))
               {
                  json_t *candidates = s_jsonOutput ? json_array() : nullptr;
                  if (s_selectDriver)
                     driver = SelectDriver(transport, oid, candidates);
                  if (s_jsonOutput)
                     PrintDeviceInformationAsJson(driver, transport, oid, candidates);
                  else if (driver == nullptr)
                     _tprintf(_T("No driver in this module supports the device\n"));
               }
               else
               {
                  driver = nullptr;
               }
            }

            if ((driver != nullptr) && !s_jsonOutput)
            {
               _tprintf(_T("Connecting to host %hs:%d using community string %hs and driver %s\n"), host, snmpPort, community, driver->getName());
               if (ConnectToDevice(driver, transport))
               {
                  PrintDeviceInformation(driver, transport);
               }
            }
         }
         else
         {
            _tprintf(_T("Initialization of network device driver failed"));
            DLClose(hModule);
         }
      }
      else
      {
         _tprintf(_T("Driver API version mismatch (driver: %d; server: %d)\n"), *apiVersion, NDDRV_API_VERSION);
      }
   }
   else
   {
      _tprintf(_T("Required entry points missing\n"));
   }

   delete transport;
   DLClose(hModule);
}

/**
 * Write log message of driver module to standard error
 */
static void WriteLogMessage(const wchar_t *tag, const wchar_t *format, va_list args)
{
   wchar_t message[4096];
   nx_vswprintf(message, 4096, format, args);
   fprintf(stderr, "[%ls] %ls\n", (tag != nullptr) ? tag : L"", message);
}

/**
 * Entry point
 */
int main(int argc, char *argv[])
{
   SNMP_Version snmpVersion = SNMP_VERSION_2C;
   int snmpPort = 161;
   const char *community = "public";
   wchar_t *agentAddress = nullptr;
   wchar_t *agentSecret = nullptr;
   uint32_t timeout = 2000;

   InitNetXMSProcess(true);

   // Parse command line
   opterr = 1;
   int ch;
   char *eptr;
   while((ch = getopt(argc, argv, "a:Ac:CD:ijmn:p:rs:St:v:Vw")) != -1)
   {
      switch(ch)
      {
         case 'C':   // Check driver module without connecting to device
            s_checkOnly = true;
            break;
         case 'D':   // Debug level
            nxlog_set_debug_level(strtol(optarg, nullptr, 10));
            break;
         case 'j':   // JSON output
            s_jsonOutput = true;
            break;
         case 'm':   // Show metrics
            s_showMetrics = true;
            break;
         case 'S':   // Select driver the way server does it
            s_selectDriver = true;
            break;
         case 'a':   // proxy agent
            agentAddress = WideStringFromMBStringSysLocale(optarg);
            break;
         case 'A':   // Show access points
            s_showAccessPoints = true;
            break;
         case 'c':
            community = optarg;
            break;
         case 'i':   // Show interfaces
            s_showInterfaces = true;
            break;
         case 'n':
            s_driverName = WideStringFromMBStringSysLocale(optarg);
            break;
         case 'p':   // Port number
            snmpPort = strtol(optarg, &eptr, 0);
            if ((*eptr != 0) || (snmpPort < 0) || (snmpPort > 65535))
            {
               _tprintf(_T("Invalid port number \"%hs\"\n"), optarg);
               return 1;
            }
            break;
         case 'r':   // Show radio interfaces
            s_showRadioInterfaces = true;
            break;
         case 's':   // agent secret
            agentSecret = WideStringFromMBStringSysLocale(optarg);
            break;
         case 't':   // timeout
            timeout = strtoul(optarg, nullptr, 10);
            if (timeout < 100)
               timeout = 100;
            break;
         case 'v':   // Version
            if (!strcmp(optarg, "1"))
            {
               snmpVersion = SNMP_VERSION_1;
            }
            else if (!stricmp(optarg, "2c"))
            {
               snmpVersion = SNMP_VERSION_2C;
            }
            else if (!stricmp(optarg, "3"))
            {
               snmpVersion = SNMP_VERSION_3;
            }
            else
            {
               _tprintf(_T("Invalid SNMP version %hs\n"), optarg);
               return 1;
            }
            break;
         case 'V':   // Show VLANs
            s_showVLANs = true;
            break;
         case 'w':   // Show wireless stations
            s_showWirelessStations = true;
            break;
         case '?':
            return 1;
         default:
            break;
      }
   }

   nxlog_set_debug_writer(WriteLogMessage);

   if (s_checkOnly && (argc - optind == 1))
      return CheckDriverModule(argv[optind]);

   if (argc - optind < 2)
   {
      _tprintf(_T("Usage: nddload [-a agent] [-A] [-c community] [-D debug-level] [-i] [-j] [-m] [-n driver-name] [-p port] [-r] [-s agent-secret] [-S] [-t timeout] [-v snmp-version] [-V] [-w] driver-module device\n")
               _T("       nddload -C driver-module\n")
               _T("   -C : load driver module and report its drivers and errors in driver definitions, without connecting to device\n")
               _T("   -j : print all information provided by driver (including interfaces and metrics) as JSON document\n")
               _T("   -m : show metrics provided by driver with their current values\n")
               _T("   -S : select driver from the module the way server does it (by priority, then by device check)\n"));
      return 1;
   }

   // Initialize WinSock
#ifdef _WIN32
   WSADATA wsaData;
   WSAStartup(2, &wsaData);
#endif

   shared_ptr<AgentConnection> agentConnection;
   if (agentAddress != nullptr)
   {
      uint16_t port = AGENT_LISTEN_PORT;
      TCHAR *p = _tcsrchr(agentAddress, ':');
      if (p != nullptr)
      {
         *p = 0;
         port = static_cast<uint16_t>(_tcstoul(p + 1, nullptr, 10));
         if (port == 0)
         {
            _tprintf(_T("Invalid port number in agent connection string\n"));
            return 1;
         }
      }

      InetAddress addr = InetAddress::resolveHostName(agentAddress);
      if (!addr.isValidUnicast() && !addr.isLoopback())
      {
         _tprintf(_T("Invalid host name in agent connection string\n"));
         return 1;
      }

      agentConnection = make_shared<AgentConnection>(addr, port, agentSecret);
      agentConnection->setCommandTimeout(timeout + 1000);

      if (!InitCryptoLib(0xFFFF))
      {
         _tprintf(_T("Cannot initialize cryptography module\n"));
         return 1;
      }
      RSA_KEY key = RSAGenerateKey(2048);
      uint32_t rcc;
      if (!agentConnection->connect(key, &rcc))
      {
         RSAFree(key);
         _tprintf(_T("Cannot connect to agent at %s:%u (%s)\n"), addr.toString().cstr(), port, AgentErrorCodeToText(rcc));
         return 1;
      }
      RSAFree(key);

      _tprintf(_T("Connected to proxy agent at %s:%u\n"), addr.toString().cstr(), port);
   }

   SnmpSetDefaultTimeout(timeout);
   LoadDriver(argv[optind], argv[optind + 1], snmpVersion, snmpPort, community, agentConnection);

   MemFree(agentAddress);
   MemFree(s_driverName);
   return 0;
}
