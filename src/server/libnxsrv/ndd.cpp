/* 
** NetXMS - Network Management System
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
** File: ndd.cpp
**/

#include "libnxsrv.h"
#include <nddrv.h>
#include <entity_mib.h>
#include <netxms-version.h>
#include <ieee8021x.h>
#include <nxnetconf.h>
#include <netxms-xml.h>
#include <map>

#define DEBUG_TAG _T("ndd.common")

/**
 * 2.4 GHz (802.11b/g/n) frequency to channel number map
 */
static int s_frequencyMap[14] = { 2412, 2417, 2422, 2427, 2432, 2437, 2442, 2447, 2452, 2457, 2462, 2467, 2472, 2484 };

/**
 * Get display name for radio band
 */
const TCHAR LIBNXSRV_EXPORTABLE *RadioBandDisplayName(RadioBand band)
{
   switch(band)
   {
      case RADIO_BAND_2_4_GHZ:
         return _T("2.4 GHz");
      case RADIO_BAND_3_65_GHZ:
         return _T("3.65 GHz");
      case RADIO_BAND_5_GHZ:
         return _T("5 GHz");
      case RADIO_BAND_6_GHZ:
         return _T("6 GHz");
      default:
         return _T("Unknown");
   }
}

/**
 * Helper function for converting frequency to radio band
 */
RadioBand LIBNXSRV_EXPORTABLE WirelessFrequencyToBand(int freq)
{
   if ((freq >= 2412 ) && (freq <= 2484))
      return RADIO_BAND_2_4_GHZ;
   if ((freq >= 3657 ) && (freq <= 3693))
      return RADIO_BAND_3_65_GHZ;
   if ((freq >= 4915 ) && (freq <= 5825))
      return RADIO_BAND_5_GHZ;
   if ((freq >= 5925 ) && (freq <= 7125))
      return RADIO_BAND_6_GHZ;
   return RADIO_BAND_UNKNOWN;
}

/**
 * Helper function for converting frequency to channel number
 */
uint16_t LIBNXSRV_EXPORTABLE WirelessFrequencyToChannel(int freq)
{
   if ((freq >= 5000) && (freq <= 5825))
      return static_cast<uint16_t>((freq - 5000) / 5);
   if ((freq >= 4915) && (freq <= 4980))
      return static_cast<uint16_t>(freq / 5 - 800);
   if ((freq >= 5925) && (freq <= 7125))
      return static_cast<uint16_t>((freq - 5950) / 5);

   for(int i = 0; i < 14; i++)
   {
      if (s_frequencyMap[i] == freq)
         return static_cast<uint16_t>(i + 1);
   }

   return 0;
}

/**
 * Helper function for converting wureless channel to frequency
 */
uint16_t LIBNXSRV_EXPORTABLE WirelessChannelToFrequency(RadioBand band, uint16_t channel)
{
   switch(band)
   {
      case RADIO_BAND_2_4_GHZ:
         return ((channel > 0) && (channel < 15)) ? s_frequencyMap[channel - 1] : 0;
      case RADIO_BAND_5_GHZ:
         return (channel >= 184) ? ((channel + 800) * 5) : (channel * 5 + 5000);
      case RADIO_BAND_6_GHZ:
         return ((channel >= 1) && (channel <= 233)) ? (channel * 5 + 5950) : 0;
      default:
         return 0;
   }
}

/**
 * Compare two lists of radio interfaces
 */
bool LIBNXSRV_EXPORTABLE CompareRadioInterfaceLists(const StructArray<RadioInterfaceInfo> *list1, const StructArray<RadioInterfaceInfo> *list2)
{
   if (list1 == nullptr)
      return list2 == nullptr;

   if (list2 == nullptr)
      return false;

   if (list1->size() != list2->size())
      return false;

   for(int i = 0; i < list1->size(); i++)
   {
      RadioInterfaceInfo *r1 = list1->get(i);
      RadioInterfaceInfo *r2 = nullptr;
      for(int j = 0; j < list2->size(); j++)
      {
         RadioInterfaceInfo *r = list2->get(j);
         if (r1->index == r->index)
         {
            r2 = r;
            break;
         }
      }
      if (r2 == nullptr)
         return false;
      if (memcmp(r1->bssid, r2->bssid, MAC_ADDR_LENGTH) ||
          (r1->frequency != r2->frequency) ||
          (r1->band != r2->band) ||
          (r1->channel != r2->channel) ||
          (r1->ifIndex != r2->ifIndex) ||
          _tcscmp(r1->name, r2->name) ||
          (r1->powerDBm != r2->powerDBm) ||
          (r1->powerMW != r2->powerMW) ||
          _tcscmp(r1->ssid, r2->ssid))
         return false;
   }

   return true;
}

/**
 * Serialize radio interface information to JSON
 */
json_t *RadioInterfaceInfo::toJson() const
{
   json_t *root = json_object();
   json_object_set_new(root, "index", json_integer(index));
   json_object_set_new(root, "ifIndex", json_integer(ifIndex));
   json_object_set_new(root, "name", json_string_t(name));
   json_object_set_new(root, "bssid", MacAddress(bssid, MAC_ADDR_LENGTH).toJson());
   json_object_set_new(root, "ssid", json_string_t(ssid));
   json_object_set_new(root, "band", json_integer(band));
   json_object_set_new(root, "channel", json_integer(channel));
   json_object_set_new(root, "frequency", json_integer(frequency));
   json_object_set_new(root, "powerDBm", json_integer(powerDBm));
   json_object_set_new(root, "powerMW", json_integer(powerMW));
   return root;
}

/**
 * Access point info constructor
 */
AccessPointInfo::AccessPointInfo(uint32_t index, const MacAddress& macAddr, const InetAddress& ipAddr, AccessPointState state,
         const TCHAR *name, const TCHAR *vendor, const TCHAR *model, const TCHAR *serial) : m_macAddr(macAddr), m_ipAddr(ipAddr), m_radioInterfaces(0, 4)
{
   m_index = index;
	m_state = state;
	m_name = MemCopyString(name);
	m_vendor = MemCopyString(vendor);
	m_model = MemCopyString(model);
	m_serial = MemCopyString(serial);
	m_controllerId = 0;
}

/**
 * Access point info destructor
 */
AccessPointInfo::~AccessPointInfo()
{
   MemFree(m_name);
   MemFree(m_vendor);
   MemFree(m_model);
   MemFree(m_serial);
}

/**
 * Fill NXCP message with device view data
 */
void DeviceView::fillMessage(NXCPMessage *msg) const
{
   msg->setField(VID_NUM_ELEMENTS, m_elements.size());
   uint32_t fieldId = VID_ELEMENT_LIST_BASE;
   for(int i = 0; i < m_elements.size(); i++)
   {
      DeviceViewElement *e = m_elements.get(i);
      msg->setField(fieldId++, e->x);
      msg->setField(fieldId++, e->y);
      msg->setField(fieldId++, e->width);
      msg->setField(fieldId++, e->height);
      msg->setField(fieldId++, e->flags);
      msg->setField(fieldId++, e->backgroundColor.toInteger());
      msg->setField(fieldId++, e->borderColor.toInteger());
      msg->setField(fieldId++, e->imageName);
      msg->setField(fieldId++, e->commands);
      fieldId += 11;
   }

   msg->setField(VID_NUM_IMAGES, m_images.size());
   fieldId = VID_IMAGE_LIST_BASE;
   for(int i = 0; i < m_images.size(); i++)
   {
      DeviceViewImage *image = m_images.get(i);
      msg->setField(fieldId++, image->name);
      msg->setField(fieldId++, image->data, image->size);
      fieldId += 8;
   }
}

/**
 * Driver data constructor
 */
DriverData::DriverData()
{
   m_nodeId = 0;
   m_nodeGuid = uuid::NULL_UUID;
   m_nodeName[0] = 0;
}

/**
 * Driver data destructor
 */
DriverData::~DriverData()
{
}

/**
 * Attach driver data to node
 */
void DriverData::attachToNode(uint32_t nodeId, const uuid& nodeGuid, const TCHAR *nodeName)
{
   m_nodeId = nodeId;
   m_nodeGuid = nodeGuid;
   _tcslcpy(m_nodeName, nodeName, MAX_OBJECT_NAME);
   nxlog_debug_tag(DEBUG_TAG, 5, _T("Driver data attached to node %s [%u]"), nodeName, nodeId);
}

/**
 * Constructor
 */
NetworkDeviceDriver::NetworkDeviceDriver()
{
}

/**
 * Destructor
 */
NetworkDeviceDriver::~NetworkDeviceDriver()
{
}

/**
 * Get driver name
 */
const TCHAR *NetworkDeviceDriver::getName()
{
	return _T("GENERIC");
}

/**
 * Get driver version
 *
 * @return driver version
 */
const TCHAR *NetworkDeviceDriver::getVersion()
{
	return NETXMS_VERSION_STRING;
}

/**
 * Get transports that this driver can use. Default implementation
 * declares SNMP only.
 *
 * @return bit mask of NDD_TRANSPORT_* constants
 */
uint32_t NetworkDeviceDriver::getSupportedTransports() const
{
   return NDD_TRANSPORT_SNMP;
}

/**
 * Get transports that must be available for regular driver methods to be called.
 * The server guarantees that every declared transport is available in the device
 * context passed to driver methods (backup/restore methods excluded - those are
 * called with whatever transports are available). Return 0 for a driver that
 * works with any transport set and does its own availability checks. Must be a
 * subset of getSupportedTransports(). Default implementation requires SNMP.
 *
 * Availability of SSH interactive channel is detected with SSH hints of the driver
 * currently bound to the node, so a driver that should be selected for devices
 * without SNMP should not require it (it can still declare it as supported).
 *
 * @return bit mask of NDD_TRANSPORT_* constants
 */
uint32_t NetworkDeviceDriver::getRequiredTransports() const
{
   return NDD_TRANSPORT_SNMP;
}

/**
 * Get custom OID that should be used to test SNMP connectivity. Default
 * implementation always returns NULL.
 *
 * @return OID that should be used to test SNMP connectivity or NULL.
 */
const TCHAR *NetworkDeviceDriver::getCustomTestOID()
{
	return nullptr;
}

/**
 * Check if given device can be potentially supported by driver. Called during driver selection
 * only when SNMP is available for the device; without SNMP every driver compatible with available
 * transports gets the same baseline priority instead. Must not perform any I/O.
 *
 * @param oid Device OID
 * @return driver priority for this device (0 if not supported, maximum 255)
 */
int NetworkDeviceDriver::isPotentialDevice(const SNMP_ObjectId& oid)
{
	return 1;
}

/**
 * Check if given device is supported by driver. Called for candidates in priority order until one
 * confirms; all candidates share one device context. Default implementation confirms any device
 * accessible via SNMP (SNMP drivers normally decide in isPotentialDevice()), so driver that can be
 * selected for devices without SNMP must override this method and probe the device. Probing over SSH
 * must use command channel only - interactive session setup depends on driver hints and cannot be
 * shared between candidates.
 *
 * @param context device context
 * @param oid Device OID (not meaningful if SNMP is not available in context)
 * @return true if device is supported
 */
bool NetworkDeviceDriver::isDeviceSupported(DeviceContext *context, const SNMP_ObjectId& oid)
{
   return context->isSNMPAvailable();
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
void NetworkDeviceDriver::analyzeDevice(DeviceContext *context, const SNMP_ObjectId& oid, NObject *node, DriverData **driverData)
{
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
bool NetworkDeviceDriver::getHardwareInformation(DeviceContext *context, NObject *node, DriverData *driverData, DeviceHardwareInfo *hwInfo)
{
   return false;
}

/**
 * Read firmware version from SNMP object. Version is returned without surrounding whitespace and is empty
 * if device does not have this object. Returns false if device cannot be read.
 */
bool LIBNXSRV_EXPORTABLE ReadFirmwareVersion(SNMP_Transport *snmp, const SNMP_ObjectId& oid, wchar_t *version, size_t size)
{
   version[0] = 0;
   if (snmp == nullptr)
      return false;
   uint32_t rc = SnmpGetEx(snmp, nullptr, oid.value(), oid.length(), version, size * sizeof(wchar_t), SG_STRING_RESULT);
   if (rc == SNMP_ERR_NO_OBJECT)
   {
      version[0] = 0;
      return true;   // Device does not have this object
   }
   if (rc != SNMP_ERR_SUCCESS)
   {
      version[0] = 0;
      return false;
   }
   TrimW(version);
   return true;
}

/**
 * Get firmware information for device that reports version of its only firmware in single SNMP object.
 * Version is reported as main firmware without platform. If device does not have this object or it is empty,
 * generic implementation is used.
 *
 * @param context device context
 * @param node Node
 * @param driverData driver data
 * @param oid SNMP object with firmware version
 * @param name product name of the firmware (empty string if firmware has no product name)
 * @param firmware list of firmware to fill
 * @return true if device was read successfully, false if device cannot be read
 */
bool NetworkDeviceDriver::getFirmwareInformationFromSnmpObject(DeviceContext *context, NObject *node, DriverData *driverData, const SNMP_ObjectId& oid, const wchar_t *name, StructArray<FirmwareInfo> *firmware)
{
   wchar_t version[256];
   if (!ReadFirmwareVersion(context->getSNMPTransport(), oid, version, 256))
      return false;
   if (version[0] == 0)
      return NetworkDeviceDriver::getFirmwareInformation(context, node, driverData, firmware);
   AddFirmwareInfo(firmware, FirmwareRole::MAIN, name, L"", L"", version);
   return true;
}

/**
 * Get firmware information from device. Default implementation reads software and firmware revisions of root
 * physical entity (chassis or stack) from ENTITY MIB. Software revision is reported as main firmware and
 * firmware revision as "other" (it is boot ROM on some devices and actual firmware on others), both without
 * platform because it cannot be determined in a generic way.
 *
 * @param context device context
 * @param node Node
 * @param driverData driver data
 * @param firmware list of firmware to fill
 * @return true if device was read successfully (list is empty if device does not report any firmware or does not
 *         support ENTITY MIB), false if device cannot be read
 */
bool NetworkDeviceDriver::getFirmwareInformation(DeviceContext *context, NObject *node, DriverData *driverData, StructArray<FirmwareInfo> *firmware)
{
   SNMP_Transport *snmp = context->getSNMPTransport();
   if (snmp == nullptr)
      return false;

   // Read entPhysicalContainedIn to find root entity and entities directly under it
   IntegerArray<uint32_t> indexes(64, 64);
   IntegerArray<uint32_t> parents(64, 64);
   uint32_t rc = SnmpWalk(snmp, { 1, 3, 6, 1, 2, 1, 47, 1, 1, 1, 1, 4 },
      [&indexes, &parents] (SNMP_Variable *v) -> uint32_t
      {
         indexes.add(v->getName().getLastElement());
         parents.add(v->getValueAsUInt());
         return SNMP_ERR_SUCCESS;
      });
   if (rc != SNMP_ERR_SUCCESS)
      return false;

   // Device can have several entities without parent (chassis and power supplies, for example).
   // Take first of them that is chassis or stack.
   uint32_t oid[] = { 1, 3, 6, 1, 2, 1, 47, 1, 1, 1, 1, 5, 0 };  // entPhysicalClass
   uint32_t root = 0, entityClass = 0;
   for(int i = 0; (i < parents.size()) && (root == 0); i++)
   {
      if (parents.get(i) != 0)
         continue;
      oid[12] = indexes.get(i);
      if (SnmpGetEx(snmp, nullptr, oid, sizeof(oid) / sizeof(uint32_t), &entityClass, sizeof(uint32_t), 0) != SNMP_ERR_SUCCESS)
         return false;
      if ((entityClass == COMPONENT_CLASS_CHASSIS) || (entityClass == COMPONENT_CLASS_STACK))
         root = indexes.get(i);
   }
   if (root == 0)
      return true;   // ENTITY MIB is not supported or does not have chassis or stack without parent

   // Device could be reported as stack but consist from single chassis only
   if (entityClass == COMPONENT_CLASS_STACK)
   {
      uint32_t child = 0;
      int childCount = 0;
      for(int i = 0; i < parents.size(); i++)
      {
         if (parents.get(i) == root)
         {
            child = indexes.get(i);
            childCount++;
         }
      }
      if (childCount == 1)
      {
         oid[12] = child;
         uint32_t childClass;
         if ((SnmpGetEx(snmp, nullptr, oid, sizeof(oid) / sizeof(uint32_t), &childClass, sizeof(uint32_t), 0) == SNMP_ERR_SUCCESS) && (childClass == COMPONENT_CLASS_CHASSIS))
         {
            root = child;
            entityClass = childClass;
         }
      }
   }
   wchar_t softwareRevision[256], firmwareRevision[256];
   if (!ReadFirmwareVersion(snmp, { 1, 3, 6, 1, 2, 1, 47, 1, 1, 1, 1, 10, root }, softwareRevision, 256) ||   // entPhysicalSoftwareRev
       !ReadFirmwareVersion(snmp, { 1, 3, 6, 1, 2, 1, 47, 1, 1, 1, 1, 9, root }, firmwareRevision, 256))      // entPhysicalFirmwareRev
      return false;

   if (softwareRevision[0] != 0)
      AddFirmwareInfo(firmware, FirmwareRole::MAIN, L"", L"", L"", softwareRevision);
   if (firmwareRevision[0] != 0)
      AddFirmwareInfo(firmware, FirmwareRole::OTHER, L"", L"", L"", firmwareRevision);
   return true;
}

/**
 * Check if this driver supports ENTITY MIB emulation for given device.
 *
 * @param context device context
 * @param node Node
 * @param driverData driver data
 * @return true if this driver supports ENTITY MIB emulation for given device
 */
bool NetworkDeviceDriver::isEntityMibEmulationSupported(DeviceContext *context, NObject *node, DriverData *driverData)
{
   return false;
}

/**
 * Build hardware component tree (simulate ENTITY MIB for devices that does not support it).
 *
 * @param context device context
 * @param node Node
 * @param driverData driver data
 * @return hardware component tree or NULL
 */
shared_ptr<ComponentTree> NetworkDeviceDriver::buildComponentTree(DeviceContext *context, NObject *node, DriverData *driverData)
{
   return shared_ptr<ComponentTree>();
}

/**
 * Build device view. On success driver should return device view witl elements in drawing order.
 * First element should define a rectangle that encompasses all subsequent elements, therefore defining picture size.
 *
 * @param context device context
 * @param node Node
 * @param driverData driver data
 * @param rootComponent root element of component tree (can be NULL)
 * @return device view elements in drawing order or NULL
 */
shared_ptr<DeviceView> NetworkDeviceDriver::buildDeviceView(DeviceContext *context, NObject *node, DriverData *driverData, const Component *rootComponent)
{
   return shared_ptr<DeviceView>();
}

/**
 * Get device virtualization type.
 *
 * @param context device context
 * @param node Node
 * @param driverData driver data
 * @param vtype pointer to virtualization type enum to fill
 * @return true if virtualization type is known
 */
bool NetworkDeviceDriver::getVirtualizationType(DeviceContext *context, NObject *node, DriverData *driverData, VirtualizationType *vtype)
{
   return false;
}

/**
 * Get device geographical location.
 *
 * @param context device context
 * @param node Node
 * @param driverData driver data
 * @return device geographical location or "UNSET" type location object
 */
GeoLocation NetworkDeviceDriver::getGeoLocation(DeviceContext *context, NObject *node, DriverData *driverData)
{
   return GeoLocation();
}

/**
 * Handler for enumerating indexes via ifXTable
 */
static uint32_t HandlerIndexIfXTable(SNMP_Variable *var, SNMP_Transport *transport, InterfaceList *ifList)
{
   const SNMP_ObjectId& name = var->getName();
   uint32_t index = name.value()[name.length() - 1];
   if (ifList->findByIfIndex(index) == nullptr)
   {
	   ifList->add(new InterfaceInfo(index));
   }
   return SNMP_ERR_SUCCESS;
}

/**
 * Handler for enumerating IP addresses via ipAddrTable
 */
static uint32_t HandlerIpAddr(SNMP_Variable *var, SNMP_Transport *transport, InterfaceList *ifList)
{
   // Get address type and prefix
   SNMP_ObjectId oid = var->getName();
   SNMP_PDU request(SNMP_GET_REQUEST, SnmpNewRequestId(), transport->getSnmpVersion());
   oid.changeElement(9, 3); // ipAdEntNetMask
   request.bindVariable(new SNMP_Variable(oid));
   oid.changeElement(9, 2); // ipAdEntIfIndex
   request.bindVariable(new SNMP_Variable(oid));
   SNMP_PDU *response;
   uint32_t rc = transport->doRequest(&request, &response);
   if (rc == SNMP_ERR_SUCCESS)
   {
      // check number of varbinds and address type (1 = unicast)
      if ((response->getErrorCode() == SNMP_PDU_ERR_SUCCESS) && (response->getNumVariables() == 2))
      {
         InterfaceInfo *iface = ifList->findByIfIndex(response->getVariable(1)->getValueAsUInt());
         if (iface != nullptr)
         {
            iface->ipAddrList.add(InetAddress(ntohl(var->getValueAsUInt()), ntohl(response->getVariable(0)->getValueAsUInt())));
         }
      }
      else
      {
         nxlog_debug_tag(DEBUG_TAG, 6, _T("NetworkDeviceDriver::getInterfaces(%p): SNMP GET in HandlerIpAddr failed (%s)"), transport, SnmpGetProtocolErrorText(response->getErrorCode()));
      }
      delete response;
   }
   else
   {
      nxlog_debug_tag(DEBUG_TAG, 6, _T("NetworkDeviceDriver::getInterfaces(%p): SNMP GET in HandlerIpAddr failed (%s)"), transport, SnmpGetErrorText(rc));
   }
   return rc;
}

/**
 * Build IP address from OID part (encoded as type length value)
 * If "withMask" set to true, OID element following address is interpreted as prefix length
 */
InetAddress LIBNXSRV_EXPORTABLE InetAddressFromOID(const uint32_t* oid, size_t oidLen, bool withMask, int *shift)
{
   InetAddress addr;
   if (oidLen < 2)
   {
      if (shift != nullptr)
         *shift = 0;
      return addr;
   }
   size_t minLen;
   if (((oid[0] == 1) && (oid[1] == 4)) || ((oid[0] == 3) && (oid[1] == 8))) // ipv4 and ipv4z
   {
      minLen = static_cast<size_t>(oid[1]) + (withMask ? 3 : 2);
      if (oidLen >= minLen)
      {
         addr = InetAddress((oid[2] << 24) | (oid[3] << 16) | (oid[4] << 8) | oid[5]);
         if (withMask)
            addr.setMaskBits(static_cast<int>(*(oid + oid[1] + 2)));
      }
      if (shift != nullptr)
         *shift = static_cast<int>(oid[1]) + (withMask ? 3 : 2);
   }
   else if (((oid[0] == 2) && (oid[1] == 16)) || ((oid[0] == 4) && (oid[1] == 20))) // ipv6 and ipv6z
   {
      minLen = static_cast<size_t>(oid[1]) + (withMask ? 3 : 2);
      if (oidLen >= minLen)
      {
         BYTE bytes[16];
         const uint32_t *p = oid + 2;
         for(int i = 0; i < 16; i++)
            bytes[i] = static_cast<BYTE>(*p++);
         addr = InetAddress(bytes);
         if (withMask)
            addr.setMaskBits(static_cast<int>(*(oid + oid[1] + 2)));
      }
      if (shift != nullptr)
         *shift = static_cast<int>(oid[1]) + (withMask ? 3 : 2);
   }
   else if (oid[0] == 1) // IPv4 without length byte (non-standard encoding used by some devices like Cisco ASA)
   {
      minLen = withMask ? 6 : 5;
      if (oidLen >= minLen)
      {
         addr = InetAddress((oid[1] << 24) | (oid[2] << 16) | (oid[3] << 8) | oid[4]);
         if (withMask)
            addr.setMaskBits(static_cast<int>(oid[5]));
      }
      if (shift != nullptr)
         *shift = withMask ? 6 : 5;
   }
   else
   {
      if (shift != nullptr)
         *shift = (oidLen >= 2) ? static_cast<int>(oid[1]) + (withMask ? 3 : 2) : 0;
   }
   return addr;
}

/**
 * Prefix value for ipAddressTable
 */
static SNMP_ObjectId s_ipAddressPrefixEntry { 1, 3, 6, 1, 2, 1, 4, 32, 1 };

/**
 * Handler for enumerating IP addresses via ipAddressTable
 */
static uint32_t HandlerIpAddressTable(SNMP_Variable *var, SNMP_Transport *transport, InterfaceList *ifList)
{
   uint32_t oid[128];
   memset(oid, 0, sizeof(oid));
   size_t oidLen = var->getName().length();
   memcpy(oid, var->getName().value(), oidLen * sizeof(uint32_t));

   uint32_t ifIndex = var->getValueAsUInt();
   InterfaceInfo *iface = ifList->findByIfIndex(ifIndex);
   if (iface == nullptr)
      return SNMP_ERR_SUCCESS;

   // Build IP address from OID
   InetAddress addr = InetAddressFromOID(&oid[10], oidLen - 10, false, nullptr);
   if (!addr.isValid())
      return SNMP_ERR_SUCCESS;   // Unknown or unsupported address format

   if (iface->hasAddress(addr))
      return SNMP_ERR_SUCCESS;   // This IP already set from ipAddrTable

   // Get address type and prefix
   SNMP_PDU request(SNMP_GET_REQUEST, SnmpNewRequestId(), transport->getSnmpVersion());
   oid[9] = 4; // ipAddressType
   request.bindVariable(new SNMP_Variable(oid, oidLen));
   oid[9] = 5; // ipAddressPrefix
   request.bindVariable(new SNMP_Variable(oid, oidLen));
   SNMP_PDU *response;
   if (transport->doRequest(&request, &response) == SNMP_ERR_SUCCESS)
   {
      // check number of varbinds and address type (1 = unicast)
      if ((response->getNumVariables() == 2) && (response->getVariable(0)->getValueAsInt() == 1))
      {
         SNMP_ObjectId prefix = response->getVariable(1)->getValueAsObjectId();
         if (prefix.isValid() && !prefix.isZeroDotZero() && (prefix.compare(s_ipAddressPrefixEntry) == OID_LONGER))
         {
            // Last element in ipAddressPrefixTable index is prefix length
            addr.setMaskBits((int)prefix.value()[prefix.length() - 1]);
         }
         else
         {
            TCHAR buffer[64];
            nxlog_debug_tag(DEBUG_TAG, 7, _T("NetworkDeviceDriver::getInterfaces(%p): no prefix reference for %s"), transport, addr.toString(buffer));
            ifList->setPrefixWalkNeeded();
            addr.setMaskBits(0);
         }
         iface->ipAddrList.add(addr);
      }
      delete response;
   }
   return SNMP_ERR_SUCCESS;
}

/**
 * Handler for enumerating IP address prefixes via ipAddressPrefixTable
 */
static uint32_t HandlerIpAddressPrefixTable(SNMP_Variable *var, SNMP_Transport *transport, InterfaceList *ifList)
{
   const uint32_t *oid = var->getName().value();
   size_t oidLen = var->getName().length();

   // Build IP address from OID
   InetAddress prefix = InetAddressFromOID(&oid[11], oidLen - 11, true, nullptr);
   if (!prefix.isValid())
      return SNMP_ERR_SUCCESS;   // Unknown or unsupported address format

   // Find matching IP and set mask
   InterfaceInfo *iface = ifList->findByIfIndex(oid[10]);
   if (iface != nullptr)
   {
      for(int i = 0; i < iface->ipAddrList.size(); i++)
      {
         InetAddress *addr = iface->ipAddrList.getList().get(i);
         if ((addr != nullptr) && prefix.contains(*addr))
         {
            addr->setMaskBits(prefix.getMaskBits());
            TCHAR buffer[64];
            nxlog_debug_tag(DEBUG_TAG, 7, _T("NetworkDeviceDriver::getInterfaces(%p): mask bits set from prefix table: %s/%d"), transport, addr->toString(buffer), addr->getMaskBits());
         }
      }
   }
   return SNMP_ERR_SUCCESS;
}

/**
 * Handler for enumerating IP address prefixes via local routes in inetCidrRouteTable
 */
static void ProcessInetCidrRouteingTableEntry(SNMP_Variable *var, SNMP_Transport *transport, InterfaceList *ifList, const wchar_t *debugId)
{
   if (var->getName().length() < 27)
      return;

   uint32_t oid[256];
   memset(oid, 0, sizeof(oid));
   memcpy(oid, var->getName().value(), var->getName().length() * sizeof(uint32_t));

   // Check route type, only use 1 (other) and 3 (local)
   if ((var->getValueAsInt() != 1) && (var->getValueAsInt() != 3))
      return;

   // Build IP address and next hop from OID
   size_t oidLen = var->getName().length();
   int shift;
   InetAddress prefix = InetAddressFromOID(&oid[11], oidLen - 11, true, &shift);
   if (!prefix.isValid() || prefix.isAnyLocal() || prefix.isMulticast() || (prefix.getMaskBits() == 0) || (prefix.getHostBits() == 0))
      return;   // Unknown or unsupported address format, or prefix of no interest

   uint32_t *policy = &oid[11 + shift]; // Policy follows prefix
   if (static_cast<size_t>(policy - oid + 3) >= oidLen)
      return;   // Check that length is valid and do not point beyond OID end

   size_t nextHopOffset = static_cast<size_t>(policy - oid) + policy[0] + 1;
   if (nextHopOffset >= oidLen)
      return;
   InetAddress nextHop = InetAddressFromOID(&oid[nextHopOffset], oidLen - nextHopOffset, false, nullptr);
   if (!nextHop.isValid() || !nextHop.isAnyLocal())
      return;   // Unknown or unsupported address format, or next hop is not 0.0.0.0

   // Get interface index
   oid[10] = 7;   // inetCidrRouteIfIndex
   uint32_t ifIndex = 0;
   if (SnmpGetEx(transport, nullptr, oid, var->getName().length(), &ifIndex, sizeof(uint32_t), 0, nullptr) == SNMP_ERR_SUCCESS)
   {
      InterfaceInfo *iface = ifList->findByIfIndex(ifIndex);
      if (iface != nullptr)
      {
         for(int i = 0; i < iface->ipAddrList.size(); i++)
         {
            InetAddress *addr = iface->ipAddrList.getList().get(i);
            if ((addr != nullptr) && (addr->getHostBits() == 0) && prefix.contains(*addr))
            {
               addr->setMaskBits(prefix.getMaskBits());
               TCHAR buffer[64];
               nxlog_debug_tag(DEBUG_TAG, 7, _T("NetworkDeviceDriver::getInterfaces(%s): mask bits set from routing table: %s/%d"), debugId, addr->toString(buffer), addr->getMaskBits());
            }
         }
      }
   }
}

/**
 * Get interface speed. Will not change value pointed by "speed" if interface speed cannot be retrieved.
 */
bool NetworkDeviceDriver::getInterfaceSpeed(SNMP_Transport *snmp, uint32_t ifIndex, int ifTableSuffixLen, const uint32_t *ifTableSuffix, uint64_t *speed)
{
   uint32_t oid[128] = { 1, 3, 6, 1, 2, 1, 31, 1, 1, 1, 15 };
   size_t oidLen;

   // try ifHighSpeed first
   if (ifTableSuffixLen > 0)
   {
      memcpy(&oid[11], ifTableSuffix, ifTableSuffixLen * sizeof(uint32_t));
      oidLen = 11 + ifTableSuffixLen;
   }
   else
   {
      oid[11] = ifIndex;
      oidLen = 12;
   }

   uint32_t ifHighSpeed;
   bool success = (SnmpGet(snmp->getSnmpVersion(), snmp, nullptr, oid, oidLen, &ifHighSpeed, sizeof(uint32_t), 0) == SNMP_ERR_SUCCESS);
   if (!success || (ifHighSpeed < 2000))  // ifHighSpeed not supported or slow interface, use ifSpeed
   {
      static uint32_t ifTable[] = { 1, 3, 6, 1, 2, 1, 2, 2, 1, 5 };
      memcpy(oid, ifTable, 10 * sizeof(uint32_t));
      if (ifTableSuffixLen > 0)
      {
         memcpy(&oid[10], ifTableSuffix, ifTableSuffixLen * sizeof(uint32_t));
         oidLen = 10 + ifTableSuffixLen;
      }
      else
      {
         oid[10] = ifIndex;
         oidLen = 11;
      }

      uint32_t ifSpeed;
      if (SnmpGet(snmp->getSnmpVersion(), snmp, nullptr, oid, oidLen, &ifSpeed, sizeof(uint32_t), 0) == SNMP_ERR_SUCCESS)
      {
         *speed = ifSpeed;
      }
      else if (success)
      {
         // Successfully got ifHighSpeed but not ifSpeed
         *speed = static_cast<uint64_t>(ifHighSpeed) * _ULL(1000000);
      }
   }
   else
   {
      *speed = static_cast<uint64_t>(ifHighSpeed) * _ULL(1000000);
   }

   return success;
}

/**
 * Read link aggregation membership from device. Membership is read from dot3adAggPortAttachedAggID (IEEE8023-LAG-MIB)
 * first, then ifStackTable is used for interfaces still without known aggregate. Only ifStackTable entries where higher
 * layer is link aggregation interface are accepted, because that table also describes VLAN and sub-interface stacking.
 */
static void ReadLinkAggregationMembership(SNMP_Transport *snmp, InterfaceList *ifList, const wchar_t *debugId)
{
   // dot3adAggPortAttachedAggID - indexed by ifIndex of the port, value is ifIndex of aggregator (0 if not attached).
   // Port that is not part of any aggregation can be reported as attached to its own individual aggregator.
   SnmpWalk(snmp, { 1, 2, 840, 10006, 300, 43, 1, 2, 1, 1, 13 },
      [ifList, debugId] (SNMP_Variable *v) -> uint32_t
      {
         uint32_t portIndex = v->getName().getLastElement();
         uint32_t aggregateIndex = v->getValueAsUInt();
         if ((aggregateIndex != 0) && (aggregateIndex != portIndex))
         {
            InterfaceInfo *port = ifList->findByIfIndex(portIndex);
            if ((port != nullptr) && (ifList->findByIfIndex(aggregateIndex) != nullptr))
            {
               port->aggregateIndex = aggregateIndex;
               nxlog_debug_tag(DEBUG_TAG, 7, L"NetworkDeviceDriver::getInterfaces(%s): interface %u is member of link aggregation %u (IEEE8023-LAG-MIB)", debugId, portIndex, aggregateIndex);
            }
         }
         return SNMP_ERR_SUCCESS;
      });

   bool hasAggregates = false;
   for(int i = 0; i < ifList->size(); i++)
   {
      if (ifList->get(i)->type == IFTYPE_IEEE8023ADLAG)
      {
         hasAggregates = true;
         break;
      }
   }
   if (!hasAggregates)
      return;

   // ifStackStatus - indexed by ifIndex of higher layer and ifIndex of lower layer
   SnmpWalk(snmp, { 1, 3, 6, 1, 2, 1, 31, 1, 2, 1, 3 },
      [ifList, debugId] (SNMP_Variable *v) -> uint32_t
      {
         const SNMP_ObjectId& name = v->getName();
         int32_t status = v->getValueAsInt();
         if ((name.length() != 13) || ((status != 1) && (status != 2)))   // accept only active and notInService
            return SNMP_ERR_SUCCESS;

         uint32_t higherIndex = name.getElement(11);
         uint32_t lowerIndex = name.getElement(12);
         if ((higherIndex == 0) || (lowerIndex == 0) || (higherIndex == lowerIndex))
            return SNMP_ERR_SUCCESS;

         InterfaceInfo *higher = ifList->findByIfIndex(higherIndex);
         InterfaceInfo *lower = ifList->findByIfIndex(lowerIndex);
         if ((higher != nullptr) && (lower != nullptr) && (higher->type == IFTYPE_IEEE8023ADLAG) &&
             (lower->type != IFTYPE_IEEE8023ADLAG) && (lower->aggregateIndex == 0))
         {
            lower->aggregateIndex = higherIndex;
            nxlog_debug_tag(DEBUG_TAG, 7, L"NetworkDeviceDriver::getInterfaces(%s): interface %u is member of link aggregation %u (ifStackTable)", debugId, lowerIndex, higherIndex);
         }
         return SNMP_ERR_SUCCESS;
      });
}

/**
 * Get list of interfaces for given node
 *
 * @param context device context
 * @param node Node
 * @param driverData driver data
 * @param useIfXTable if true, usage of ifXTable is allowed
 */
InterfaceList *NetworkDeviceDriver::getInterfaces(DeviceContext *context, NObject *node, DriverData *driverData, bool useIfXTable)
{
   SNMP_Transport *snmp = context->getSNMPTransport();
   if (snmp == nullptr)
      return nullptr;

   bool success = false;

   wchar_t debugId[128];
   nx_swprintf(debugId, 128, L"%s [%u]", node->getName(), node->getId());
	nxlog_debug_tag(DEBUG_TAG, 6, L"NetworkDeviceDriver::getInterfaces(%s): useIfXTable=%s, transport=%p", debugId, BooleanToString(useIfXTable), snmp);

   // Get number of interfaces
	// Some devices may not return ifNumber at all or return completely insane values
   // (for example, DLink DGS-3612 can return negative value)
   // Anyway it's just a hint for initial array size
	uint32_t interfaceCount = 0;
	SnmpGet(snmp->getSnmpVersion(), snmp, { 1, 3, 6, 1, 2, 1, 2, 1, 0 }, &interfaceCount, sizeof(uint32_t), 0);
	if ((interfaceCount <= 0) || (interfaceCount > 4096))
	{
	   nxlog_debug_tag(DEBUG_TAG, 6, _T("NetworkDeviceDriver::getInterfaces(%s): invalid interface count %d received from device"), debugId, interfaceCount);
		interfaceCount = 64;
	}

   // Create empty list
	InterfaceList *ifList = new InterfaceList(interfaceCount);

   // Gather interface indexes
   nxlog_debug_tag(DEBUG_TAG, 7, _T("NetworkDeviceDriver::getInterfaces(%s): reading indexes from ifTable"), debugId);
   uint32_t rc = SnmpWalk(snmp, { 1, 3, 6, 1, 2, 1, 2, 2, 1, 1 },
      [ifList] (SNMP_Variable *var) -> uint32_t
      {
         ifList->add(new InterfaceInfo(var->getValueAsUInt()));
         return SNMP_ERR_SUCCESS;
      });
   if (rc == SNMP_ERR_SUCCESS)
   {
      // Gather additional interfaces from ifXTable
      nxlog_debug_tag(DEBUG_TAG, 7, _T("NetworkDeviceDriver::getInterfaces(%s): reading indexes from ifXTable"), debugId);
      rc = SnmpWalk(snmp, { 1, 3, 6, 1, 2, 1, 31, 1, 1, 1, 1 }, HandlerIndexIfXTable, ifList);
      if (rc != SNMP_ERR_SUCCESS)
         nxlog_debug_tag(DEBUG_TAG, 6, _T("NetworkDeviceDriver::getInterfaces(%s): SNMP WALK 1.3.6.1.2.1.31.1.1.1.1 failed (%s)"), debugId, SnmpGetErrorText(rc));

      // Enumerate interfaces
      nxlog_debug_tag(DEBUG_TAG, 7, _T("NetworkDeviceDriver::getInterfaces(%s): reading interface information"), debugId);
		for(int i = 0; i < ifList->size(); i++)
      {
			InterfaceInfo *iface = ifList->get(i);

			// Get interface description
		   uint32_t oid[32] = { 1, 3, 6, 1, 2, 1, 2, 2, 1, 2, iface->index };
	      if (SnmpGet(snmp->getSnmpVersion(), snmp, nullptr, oid, 11, iface->description, MAX_DB_STRING * sizeof(TCHAR), 0) != SNMP_ERR_SUCCESS)
         {
            // Try to get name from ifXTable
	         static uint32_t ifXTable[] = { 1, 3, 6, 1, 2, 1, 31, 1, 1, 1, 1 };
	         memcpy(oid, ifXTable, sizeof(ifXTable));
	         oid[11] = iface->index;
	         if (SnmpGet(snmp->getSnmpVersion(), snmp, nullptr, oid, 12, iface->description, MAX_DB_STRING * sizeof(TCHAR), 0) != SNMP_ERR_SUCCESS)
	         {
	            nxlog_debug_tag(DEBUG_TAG, 6, _T("NetworkDeviceDriver::getInterfaces(%s): cannot read interface description for interface %u"), debugId, iface->index);
   	         continue;
	         }
         }

         // Interface speed
         if (!getInterfaceSpeed(snmp, iface->index, 0, nullptr, &iface->speed))
            iface->speed = 0;

         SNMP_PDU request(SNMP_GET_REQUEST, SnmpNewRequestId(), snmp->getSnmpVersion());
         request.bindVariable(new SNMP_Variable({ 1, 3, 6, 1, 2, 1, 31, 1, 1, 1, 18, iface->index }));  // ifAlias
         request.bindVariable(new SNMP_Variable({ 1, 3, 6, 1, 2, 1, 31, 1, 1, 1, 1, iface->index }));  // ifName
         request.bindVariable(new SNMP_Variable({ 1, 3, 6, 1, 2, 1, 2, 2, 1, 3, iface->index }));  // ifType
         request.bindVariable(new SNMP_Variable({ 1, 3, 6, 1, 2, 1, 2, 2, 1, 4, iface->index }));  // MTU
         request.bindVariable(new SNMP_Variable({ 1, 3, 6, 1, 2, 1, 2, 2, 1, 6, iface->index }));  // MAC address
         SNMP_PDU *response;
         if (snmp->doRequest(&request, &response) == SNMP_ERR_SUCCESS)
         {
            SNMP_Variable *var = response->getVariable(0);
            if ((var != nullptr) && (var->getType() == ASN_OCTET_STRING))
            {
               var->getValueAsString(iface->alias, MAX_DB_STRING);
               Trim(iface->alias);
            }

            // Try to get interface name from ifXTable, if unsuccessful or disabled, use ifDescr from ifTable
            var = response->getVariable(1);
            if (useIfXTable && (var != nullptr) && (var->getType() == ASN_OCTET_STRING))
            {
               var->getValueAsString(iface->name, MAX_DB_STRING);
            }
            else
            {
               wcslcpy(iface->name, iface->description, MAX_DB_STRING);
            }

            // Interface type
            var = response->getVariable(2);
            if ((var != nullptr) && var->isInteger())
            {
               iface->type = var->getValueAsUInt();
            }
            else
            {
               iface->type = IFTYPE_OTHER;
            }

            // Interface MTU
            var = response->getVariable(3);
            if ((var != nullptr) && var->isInteger())
            {
               iface->mtu = var->getValueAsUInt();
            }

            // MAC address
            var = response->getVariable(4);
            if ((var != nullptr) && (var->getType() == ASN_OCTET_STRING))
            {
               var->getRawValue(iface->macAddr, MAC_ADDR_LENGTH);
            }

            delete response;
         }
      }

      // Interface IP addresses and netmasks from ipAddrTable
		if (!node->getCustomAttributeAsBoolean(_T("snmp.ignore.ipAddrTable"), false))
		{
	      nxlog_debug_tag(DEBUG_TAG, 7, _T("NetworkDeviceDriver::getInterfaces(%s): reading ipAddrTable"), debugId);
         uint32_t error = SnmpWalk(snmp, { 1, 3, 6, 1, 2, 1, 4, 20, 1, 1 }, HandlerIpAddr, ifList);
         if (error == SNMP_ERR_SUCCESS)
         {
            success = true;
         }
         else
         {
            nxlog_debug_tag(DEBUG_TAG, 6, _T("NetworkDeviceDriver::getInterfaces(%s): SNMP WALK 1.3.6.1.2.1.4.20.1.1 failed (%s)"), debugId, SnmpGetErrorText(error));
         }
		}
		else
		{
         success = true;
		}

      // Get IP addresses from ipAddressTable if available
      if (!node->getCustomAttributeAsBoolean(_T("snmp.ignore.ipAddressTable"), false))
      {
         nxlog_debug_tag(DEBUG_TAG, 7, _T("NetworkDeviceDriver::getInterfaces(%s): reading ipAddressTable"), debugId);
         SnmpWalk(snmp, { 1, 3, 6, 1, 2, 1, 4, 34, 1, 3 }, HandlerIpAddressTable, ifList);
         if (ifList->isPrefixWalkNeeded())
         {
            nxlog_debug_tag(DEBUG_TAG, 6, _T("NetworkDeviceDriver::getInterfaces(%s): prefix length is not set for some IP addresses, walk on prefix table is needed"), debugId);
            SnmpWalk(snmp, { 1, 3, 6, 1, 2, 1, 4, 32, 1, 5 }, HandlerIpAddressPrefixTable, ifList);

            // Re-check addresses
            bool prefixNotFoundV4 = false, prefixNotFoundV6 = false;
            for(int i = 0; (i < ifList->size()) && (!prefixNotFoundV4 || !prefixNotFoundV6); i++)
            {
               InterfaceInfo *iface = ifList->get(i);
               for(int j = 0; (j < iface->ipAddrList.size()) && (!prefixNotFoundV4 || !prefixNotFoundV6); j++)
               {
                  InetAddress a = iface->ipAddrList.get(j);
                  if (a.getMaskBits() == 0)
                  {
                     if (a.getFamily() == AF_INET)
                        prefixNotFoundV4 = true;
                     else
                        prefixNotFoundV6 = true;
                  }
               }
            }

            if (prefixNotFoundV4 || prefixNotFoundV6)
            {
               nxlog_debug_tag(DEBUG_TAG, 6, _T("NetworkDeviceDriver::getInterfaces(%s): doing prefix lookup in routing table (IPv4=%s IPv6=%s)"),
                  debugId, BooleanToString(prefixNotFoundV4), BooleanToString(prefixNotFoundV6));
               int limit = 1000;
               if (prefixNotFoundV4)
               {
                  SnmpWalk(snmp, { 1, 3, 6, 1, 2, 1, 4, 24, 7, 1, 8, 1 },
                     [&limit, ifList, snmp, &debugId] (SNMP_Variable *v) -> uint32_t
                     {
                        ProcessInetCidrRouteingTableEntry(v, snmp, ifList, debugId);
                        return (--limit == 0) ? SNMP_ERR_ABORTED : SNMP_ERR_SUCCESS;
                     });
                  if (limit == 0)
                     nxlog_debug_tag(DEBUG_TAG, 6, _T("NetworkDeviceDriver::getInterfaces(%s): prefix lookup aborted because routing table is too big"), debugId);
               }
               if (prefixNotFoundV6 && (limit > 0))
               {
                  limit = 1000;
                  SnmpWalk(snmp, { 1, 3, 6, 1, 2, 1, 4, 24, 7, 1, 8, 2 },
                     [&limit, ifList, snmp, &debugId] (SNMP_Variable *v) -> uint32_t
                     {
                        ProcessInetCidrRouteingTableEntry(v, snmp, ifList, debugId);
                        return (--limit == 0) ? SNMP_ERR_ABORTED : SNMP_ERR_SUCCESS;
                     });
                  if (limit == 0)
                     nxlog_debug_tag(DEBUG_TAG, 6, _T("NetworkDeviceDriver::getInterfaces(%s): prefix lookup aborted because routing table is too big"), debugId);
               }
            }
            else
            {
               nxlog_debug_tag(DEBUG_TAG, 6, _T("NetworkDeviceDriver::getInterfaces(%s): prefix lookup in routing table is not needed"), debugId);
            }
         }
      }
   }
	else
	{
		nxlog_debug_tag(DEBUG_TAG, 6, _T("NetworkDeviceDriver::getInterfaces(%s): SNMP WALK 1.3.6.1.2.1.2.2.1.1 failed (%s)"), debugId, SnmpGetErrorText(rc));
	}

   if (success)
   {
      ReadLinkAggregationMembership(snmp, ifList, debugId);
   }
   else
   {
      delete_and_null(ifList);
   }

   nxlog_debug_tag(DEBUG_TAG, 6, _T("NetworkDeviceDriver::getInterfaces(%s): completed, ifList=%p"), debugId, ifList);
   return ifList;
}

/**
 * Get interface state. Both states must be set to UNKNOWN if cannot be read from device. This method should not change value pointed by
 * "speed" if interface speed cannot be retrieved.
 * 
 * @param context device context
 * @param node Node
 * @param driverData driver's data
 * @param ifIndex interface index
 * @param ifName interface name
 * @param ifType interface type
 * @param ifTableSuffixLen length of interface table suffix
 * @param ifTableSuffix interface table suffix
 * @param adminState OUT: interface administrative state
 * @param operState OUT: interface operational state
 * @param speed OUT: updated interface speed
 */
void NetworkDeviceDriver::getInterfaceState(DeviceContext *context, NObject *node, DriverData *driverData, uint32_t ifIndex, const TCHAR *ifName,
         uint32_t ifType, int ifTableSuffixLen, const uint32_t *ifTableSuffix, InterfaceAdminState *adminState, InterfaceOperState *operState, uint64_t *speed)
{
   SNMP_Transport *snmp = context->getSNMPTransport();
   if (snmp == nullptr)
   {
      *adminState = IF_ADMIN_STATE_UNKNOWN;
      *operState = IF_OPER_STATE_UNKNOWN;
      return;
   }
   uint32_t oid[128] = { 1, 3, 6, 1, 2, 1, 2, 2, 1, 7 };
   size_t oidLen;
   if (ifTableSuffixLen > 0)
   {
      memcpy(&oid[10], ifTableSuffix, ifTableSuffixLen * sizeof(uint32_t));
      oidLen = ifTableSuffixLen + 10;
   }
   else
   {
      oidLen = 11;
      oid[10] = ifIndex;
   }

   SNMP_PDU request(SNMP_GET_REQUEST, SnmpNewRequestId(), snmp->getSnmpVersion());
   request.bindVariable(new SNMP_Variable(oid, oidLen));

   oid[9] = 8; // oper state
   request.bindVariable(new SNMP_Variable(oid, oidLen));

   SNMP_PDU *response;
   if (snmp->doRequest(&request, &response) == SNMP_ERR_SUCCESS)
   {
      int32_t state = (response->getNumVariables() > 0) ? response->getVariable(0)->getValueAsInt() : 0;
      switch(state)
      {
         case 2:
            *adminState = IF_ADMIN_STATE_DOWN;
            *operState = IF_OPER_STATE_DOWN;
            break;
         case 1:
         case 3:
            *adminState = static_cast<InterfaceAdminState>(state);
            // Check interface operational state
            state = (response->getNumVariables() > 1) ? response->getVariable(1)->getValueAsInt() : 0;
            switch(state)
            {
               case 1:
                  *operState = IF_OPER_STATE_UP;
                  getInterfaceSpeed(snmp, ifIndex, ifTableSuffixLen, ifTableSuffix, speed);
                  break;
               case 2:  // down: interface is down
               case 7:  // lowerLayerDown: down due to state of lower-layer interface(s)
                  *operState = IF_OPER_STATE_DOWN;
                  break;
               case 3:
                  *operState = IF_OPER_STATE_TESTING;
                  getInterfaceSpeed(snmp, ifIndex, ifTableSuffixLen, ifTableSuffix, speed);
                  break;
               case 5:
                  *operState = IF_OPER_STATE_DORMANT;
                  getInterfaceSpeed(snmp, ifIndex, ifTableSuffixLen, ifTableSuffix, speed);
                  break;
               case 6:
                  *operState = IF_OPER_STATE_NOT_PRESENT;
                  break;
               default:
                  *operState = IF_OPER_STATE_UNKNOWN;
                  break;
            }
            break;
         default:
            *adminState = IF_ADMIN_STATE_UNKNOWN;
            *operState = IF_OPER_STATE_UNKNOWN;
            break;
      }
      delete response;
   }
   else
   {
      *adminState = IF_ADMIN_STATE_UNKNOWN;
      *operState = IF_OPER_STATE_UNKNOWN;
   }
}

/**
 * Check if device supports IEEE 802.1x port-based network access control. Default implementation probes
 * the standard IEEE8021-PAE-MIB by reading dot1xPaeSystemAuthControl (.1.0.8802.1.1.1.1.1.1.0) and
 * returns true if it equals 1 (enabled).
 *
 * @param context device context
 * @param node Node
 * @param driverData driver's data
 * @return true if device supports 802.1x and capability flag should be set on the node
 */
bool NetworkDeviceDriver::is8021xSupported(DeviceContext *context, NObject *node, DriverData *driverData)
{
   SNMP_Transport *snmp = context->getSNMPTransport();
   return (snmp != nullptr) && CheckSNMPIntegerValue(snmp, { 1, 0, 8802, 1, 1, 1, 1, 1, 1, 0 }, 1);
}

/**
 * Read IEEE 802.1x PAE and backend authentication states for given interface. Default implementation reads
 * dot1xAuthPaeState (.1.0.8802.1.1.1.1.2.1.1.1.<ifIndex>) and dot1xAuthBackendAuthState
 * (.1.0.8802.1.1.1.1.2.1.1.2.<ifIndex>) from the standard IEEE8021-PAE-MIB. State values that cannot
 * be retrieved are left as PAE_STATE_UNKNOWN / BACKEND_STATE_UNKNOWN.
 *
 * @param context device context
 * @param node Node
 * @param driverData driver's data
 * @param ifIndex interface index
 * @param paeState OUT: PAE state machine state (PAE_STATE_* constant)
 * @param backendState OUT: backend authentication state machine state (BACKEND_STATE_* constant)
 */
void NetworkDeviceDriver::get8021xPortState(DeviceContext *context, NObject *node, DriverData *driverData, uint32_t ifIndex, int32_t *paeState, int32_t *backendState)
{
   SNMP_Transport *snmp = context->getSNMPTransport();
   *paeState = PAE_STATE_UNKNOWN;
   *backendState = BACKEND_STATE_UNKNOWN;
   if (snmp == nullptr)
      return;

   uint32_t oid[12] = { 1, 0, 8802, 1, 1, 1, 1, 2, 1, 1, 1, 0 };
   oid[11] = ifIndex;
   SnmpGetEx(snmp, nullptr, oid, 12, paeState, sizeof(int32_t), 0);

   oid[10] = 2;
   SnmpGetEx(snmp, nullptr, oid, 12, backendState, sizeof(int32_t), 0);
}

/**
 * Translate LLDP port name (port ID subtype 5) to local interface id. Default implementation always returns false.
 *
 * @param context device context
 * @param node Node
 * @param driverData driver's data
 * @param lldpName port name received from LLDP MIB
 * @param id interface ID structure to be filled at success
 * @return true if interface identification provided
 */
bool NetworkDeviceDriver::lldpNameToInterfaceId(DeviceContext *context, NObject *node, DriverData *driverData, const TCHAR *lldpName, InterfaceId *id)
{
   return false;
}

/**
 * Returns true if lldpRemTable uses ifIndex instead of bridge port number for referencing interfaces.
 * Default implementation always return false.
 *
 * @param node Node
 * @param driverData driver-specific data previously created in analyzeDevice
 * @return true if lldpRemTable uses ifIndex instead of bridge port number
 */
bool NetworkDeviceDriver::isLldpRemTableUsingIfIndex(const NObject *node, DriverData *driverData)
{
   return false;
}

/**
 * Returns true if lldpRemLocalPortNum is expected to be valid interface index or bridge port number.
 * Default implementation always return true.
 *
 * @param node Node
 * @param driverData driver-specific data previously created in analyzeDevice
 * @return true if lldpRemLocalPortNum is expected to be valid
 */
bool NetworkDeviceDriver::isValidLldpRemLocalPortNum(const NObject *node, DriverData *driverData)
{
   return true;
}

/**
 * Handler for VLAN egress port enumeration
 */
static void ProcessVlanPortRecord(SNMP_Variable *var, VlanList *vlanList, bool tagged)
{
   uint32_t vlanId = var->getName().getLastElement();
	VlanInfo *vlan = vlanList->findById(vlanId);
	if (vlan != nullptr)
	{
		BYTE buffer[4096];
		size_t size = var->getRawValue(buffer, 4096);
		for(int i = 0; i < (int)size; i++)
		{
		   // VLAN egress port map description from Q-BRIDGE-MIB:
		   // ===================================================
		   // Each octet within this value specifies a set of eight
		   // ports, with the first octet specifying ports 1 through
		   // 8, the second octet specifying ports 9 through 16, etc.
		   // Within each octet, the most significant bit represents
		   // the lowest numbered port, and the least significant bit
		   // represents the highest numbered port.  Thus, each port
		   // of the bridge is represented by a single bit within the
		   // value of this object.  If that bit has a value of '1'
		   // then that port is included in the set of ports; the port
		   // is not included if its bit has a value of '0'.
		   uint32_t port = i * 8 + 1;
		   BYTE map = buffer[i];
		   BYTE mask = 0x80;
		   while(mask > 0)
		   {
		      if (map & mask)
		      {
		         vlan->add(port, tagged);
		      }
		      mask >>= 1;
		      port++;
		   }
		}
	}
}

/**
 * Get list of VLANs on given node
 *
 * @param context device context
 * @param node Node
 * @param driverData driver-specific data previously created in analyzeDevice
 * @return VLAN list or NULL
 */
VlanList *NetworkDeviceDriver::getVlans(DeviceContext *context, NObject *node, DriverData *driverData)
{
   SNMP_Transport *snmp = context->getSNMPTransport();
   if (snmp == nullptr)
      return nullptr;
	VlanList *vlanList = new VlanList();

   // dot1qVlanStaticName
	if (SnmpWalk(snmp, { 1, 3, 6, 1, 2, 1, 17, 7, 1, 4, 3, 1, 1 },
	      [vlanList] (SNMP_Variable *var) -> uint32_t
	      {
	         TCHAR buffer[256];
	         VlanInfo *vlan = new VlanInfo(var->getName().getLastElement(), VLAN_PRM_BPORT, var->getValueAsString(buffer, 256));
	         vlanList->add(vlan);
	         return SNMP_ERR_SUCCESS;
	      }) != SNMP_ERR_SUCCESS)
		goto failure;

   // dot1qVlanCurrentUntaggedPorts
   if (SnmpWalk(snmp, { 1, 3, 6, 1, 2, 1, 17, 7, 1, 4, 2, 1, 5 },
         [vlanList] (SNMP_Variable *var) -> uint32_t
         {
            ProcessVlanPortRecord(var, vlanList, false);
            return SNMP_ERR_SUCCESS;
         }) != SNMP_ERR_SUCCESS)
      goto failure;

   // dot1qVlanCurrentEgressPorts
   if (SnmpWalk(snmp, { 1, 3, 6, 1, 2, 1, 17, 7, 1, 4, 2, 1, 4 },
         [vlanList] (SNMP_Variable *var) -> uint32_t
         {
            ProcessVlanPortRecord(var, vlanList, true);
            vlanList->setData(vlanList);  // to indicate that callback was called
            return SNMP_ERR_SUCCESS;
         }) != SNMP_ERR_SUCCESS)
      goto failure;

   if (vlanList->getData() == nullptr)
   {
      // Some devices does not return anything under dot1qVlanCurrentEgressPorts.
      // In that case we use dot1qVlanStaticEgressPorts
      if (SnmpWalk(snmp, { 1, 3, 6, 1, 2, 1, 17, 7, 1, 4, 3, 1, 2 },
            [vlanList] (SNMP_Variable *var) -> uint32_t
            {
               ProcessVlanPortRecord(var, vlanList, false);
               return SNMP_ERR_SUCCESS;
            }) != SNMP_ERR_SUCCESS)
		   goto failure;
   }

   return vlanList;

failure:
   delete vlanList;
   return nullptr;
}

/**
 * Get orientation of the modules in the device. Default implementation always returns NDD_ORIENTATION_HORIZONTAL.
 *
 * @param context device context
 * @param node Node
 * @param driverData driver-specific data previously created in analyzeDevice
 * @return module orientation
 */
int NetworkDeviceDriver::getModulesOrientation(DeviceContext *context, NObject *node, DriverData *driverData)
{
	return NDD_ORIENTATION_HORIZONTAL;
}

/**
 * Get port layout of given module. Default implementation always set NDD_PN_UNKNOWN as layout.
 *
 * @param context device context
 * @param node Node
 * @param driverData driver-specific data previously created in analyzeDevice
 * @param module Module number (starting from 1)
 * @param layout Layout structure to fill
 */
void NetworkDeviceDriver::getModuleLayout(DeviceContext *context, NObject *node, DriverData *driverData, int module, NDD_MODULE_LAYOUT *layout)
{
	layout->numberingScheme = NDD_PN_UNKNOWN;
	layout->rows = 2;
}

/**
 * Get mapping between bridge ports and interfaces.
 *
 * @param context device context
 * @param node Node
 * @param driverData driver-specific data previously created in analyzeDevice
 * @return bridge port to interface mapping or NULL on failure
 */
StructArray<BridgePort> *NetworkDeviceDriver::getBridgePorts(DeviceContext *context, NObject *node, DriverData *driverData)
{
   SNMP_Transport *snmp = context->getSNMPTransport();
   if (snmp == nullptr)
      return nullptr;
   auto bports = new StructArray<BridgePort>(0, 64);
   if (SnmpWalk(snmp, { 1, 3, 6, 1, 2, 1, 17, 1, 4, 1, 2 },
      [bports] (SNMP_Variable *var) -> uint32_t
      {
         BridgePort *bp = bports->addPlaceholder();
         bp->portNumber = var->getName().getElement(11);
         bp->ifIndex = var->getValueAsUInt();
         return SNMP_ERR_SUCCESS;
      }) != SNMP_ERR_SUCCESS)
   {
      delete_and_null(bports);
   }
   return bports;
}

/**
 * Get additional STP bridge ID used by the device in spanning tree protocol in addition to the
 * standard dot1dBaseBridgeAddress. Devices running MC-LAG / V-STP act as a single logical bridge and
 * share one bridge ID across the pair - usually the bridge MAC of one of the members, so on the member
 * that does not own it the shared ID resolves to the peer node. Reporting it here allows the STP topology
 * code to recognize the device's own designated ports and avoid creating false inter-switch links toward
 * the MC-LAG peer.
 * Default implementation returns an invalid (empty) address, meaning the device uses only its
 * dot1dBaseBridgeAddress as STP bridge identifier.
 *
 * @param context device context
 * @param node Node
 * @param driverData driver-specific data previously created in analyzeDevice
 * @return additional STP bridge ID or invalid MacAddress if none
 */
MacAddress NetworkDeviceDriver::getStpBridgeId(DeviceContext *context, NObject *node, DriverData *driverData)
{
   return MacAddress();
}

/**
 * Returns true if FDB uses ifIndex instead of bridge port number for referencing interfaces.
 * Default implementation always return false;
 *
 * @param node Node
 * @param driverData driver-specific data previously created in analyzeDevice
 * @return true if FDB uses ifIndex instead of bridge port number for referencing interfaces
 */
bool NetworkDeviceDriver::isFdbUsingIfIndex(const NObject *node, DriverData *driverData)
{
   return false;
}

/**
 * Instance of forwarding database table row: filtering database ID (dot1qTpFdbTable only) and MAC address
 */
struct FdbRowInstance
{
   uint32_t fdbId;
   BYTE macAddr[MAC_ADDR_LENGTH];

   /**
    * Parse instance part of column object name. Returns false if it does not have expected form.
    */
   bool parse(const SNMP_ObjectId& name, size_t columnOidLen, bool hasFdbId)
   {
      if (name.length() != columnOidLen + (hasFdbId ? MAC_ADDR_LENGTH + 1 : MAC_ADDR_LENGTH))
         return false;
      const uint32_t *instance = name.value() + columnOidLen;
      fdbId = hasFdbId ? *instance++ : 0;
      for(int i = 0; i < MAC_ADDR_LENGTH; i++)
      {
         if (instance[i] > 255)
            return false;
         macAddr[i] = static_cast<BYTE>(instance[i]);
      }
      return true;
   }

   /**
    * Key for joining columns of same row
    */
   std::pair<uint32_t, uint64_t> key() const
   {
      uint64_t mac = 0;
      for(int i = 0; i < MAC_ADDR_LENGTH; i++)
         mac = (mac << 8) | macAddr[i];
      return std::pair<uint32_t, uint64_t>(fdbId, mac);
   }
};

/**
 * Read dot1dTpFdbTable or dot1qTpFdbTable (both have port in column 2 and status in column 3) by walking
 * status and port columns and joining them by row instance. Rows with status other than other(1)
 * (forwarding controlled by another MIB object, e.g. port security or 802.1X), learned(3), mgmt(5) or 6
 * (secure, possibly H3C specific), with port 0, or missing in one of columns (because table changed between
 * walks) are skipped. Entries are added to given array only if both walks succeed.
 *
 * @param snmp SNMP transport
 * @param entryOid OID of table entry (dot1dTpFdbEntry or dot1qTpFdbEntry)
 * @param hasFdbId true if row instance starts with filtering database ID (dot1qTpFdbTable)
 * @param vlanId VLAN ID to set in entries
 * @param fdb array to add entries to
 * @return SNMP error code
 */
static uint32_t ReadFdbTable(SNMP_Transport *snmp, std::initializer_list<uint32_t> entryOid, bool hasFdbId, uint16_t vlanId, StructArray<ForwardingDatabaseEntry> *fdb)
{
   uint32_t columnOid[MAX_OID_LEN];
   memcpy(columnOid, entryOid.begin(), entryOid.size() * sizeof(uint32_t));
   size_t columnOidLen = entryOid.size() + 1;

   std::map<std::pair<uint32_t, uint64_t>, uint16_t> rowStatus;
   columnOid[columnOidLen - 1] = 3;
   uint32_t rcc = SnmpWalk(snmp, columnOid, columnOidLen,
      [columnOidLen, hasFdbId, &rowStatus] (SNMP_Variable *var) -> uint32_t
      {
         int status = var->getValueAsInt();
         FdbRowInstance instance;
         if (((status == 1) || (status == 3) || (status == 5) || (status == 6)) && instance.parse(var->getName(), columnOidLen, hasFdbId))
            rowStatus.emplace(instance.key(), static_cast<uint16_t>(status));
         return SNMP_ERR_SUCCESS;
      }, false, true);
   if ((rcc != SNMP_ERR_SUCCESS) || rowStatus.empty())
      return rcc;

   int startSize = fdb->size();
   columnOid[columnOidLen - 1] = 2;
   rcc = SnmpWalk(snmp, columnOid, columnOidLen,
      [columnOidLen, hasFdbId, vlanId, &rowStatus, fdb] (SNMP_Variable *var) -> uint32_t
      {
         uint32_t port = var->getValueAsUInt();
         FdbRowInstance instance;
         if ((port == 0) || !instance.parse(var->getName(), columnOidLen, hasFdbId))
            return SNMP_ERR_SUCCESS;
         auto status = rowStatus.find(instance.key());
         if (status == rowStatus.end())
            return SNMP_ERR_SUCCESS;
         ForwardingDatabaseEntry *entry = new(fdb->addPlaceholder()) ForwardingDatabaseEntry();
         entry->bridgePort = port;
         entry->macAddr = MacAddress(instance.macAddr, MAC_ADDR_LENGTH);
         entry->fdbId = instance.fdbId;
         entry->vlanId = vlanId;
         entry->type = status->second;
         return SNMP_ERR_SUCCESS;
      }, false, true);
   if (rcc != SNMP_ERR_SUCCESS)
      fdb->shrinkTo(startSize);
   return rcc;
}

/**
 * Read dot1dTpFdbTable in current SNMP context and add its entries to given array. Entries are added only if
 * whole table was read successfully.
 *
 * @param snmp SNMP transport
 * @param vlanId VLAN ID to set in entries
 * @param fdb array to add entries to
 * @return SNMP error code
 */
uint32_t NetworkDeviceDriver::readDot1dTpFdbTable(SNMP_Transport *snmp, uint16_t vlanId, StructArray<ForwardingDatabaseEntry> *fdb)
{
   return ReadFdbTable(snmp, { 1, 3, 6, 1, 2, 1, 17, 4, 3, 1 }, false, vlanId, fdb);
}

/**
 * Get switch forwarding database. Entry should have VLAN ID set if driver knows it. If only filtering
 * database ID is known (as for entries read from dot1qTpFdbTable by default implementation), driver
 * sets it and leaves VLAN ID at 0, and server core finds VLAN ID using mapping returned by getVlanFdbIds().
 *
 * @param context device context
 * @param node Node
 * @param driverData driver-specific data previously created in analyzeDevice
 * @return switch forwarding database or NULL on failure
 */
StructArray<ForwardingDatabaseEntry> *NetworkDeviceDriver::getForwardingDatabase(DeviceContext *context, NObject *node, DriverData *driverData)
{
   SNMP_Transport *snmp = context->getSNMPTransport();
   if (snmp == nullptr)
      return nullptr;
   auto fdb = new StructArray<ForwardingDatabaseEntry>(64, 64);

   // VLAN ID is left 0, entries have filtering database ID instead
   if (ReadFdbTable(snmp, { 1, 3, 6, 1, 2, 1, 17, 7, 1, 2, 2, 1 }, true, 0, fdb) != SNMP_ERR_SUCCESS)
   {
      delete fdb;
      return nullptr;
   }

   int size = fdb->size();
   nxlog_debug_tag(DEBUG_TAG_TOPO_FDB, 5, _T("NetworkDeviceDriver::getForwardingDatabase(%s [%u]): %d entries read from dot1qTpFdbTable"), node->getName(), node->getId(), size);

   if (readDot1dTpFdbTable(snmp, 1, fdb) != SNMP_ERR_SUCCESS)
   {
      delete fdb;
      return nullptr;
   }

   if (isFdbUsingIfIndex(node, driverData))
   {
      for(int i = 0; i < fdb->size(); i++)
      {
         ForwardingDatabaseEntry *e = fdb->get(i);
         e->ifIndex = e->bridgePort;
      }
   }

   nxlog_debug_tag(DEBUG_TAG_TOPO_FDB, 5, _T("NetworkDeviceDriver::getForwardingDatabase(%s [%u]): %d entries read from dot1dTpFdbTable"), node->getName(), node->getId(), fdb->size() - size);
   return fdb;
}

/**
 * Get mapping between VLANs and filtering databases. Server core uses it to find VLAN ID of forwarding
 * database entries that have only filtering database ID. Default implementation reads dot1qVlanFdbId
 * from dot1qVlanCurrentTable. Empty mapping means that device does not provide it.
 *
 * @param context device context
 * @param node Node
 * @param driverData driver-specific data previously created in analyzeDevice
 * @return VLAN to filtering database mapping or NULL on failure
 */
StructArray<VlanFdbId> *NetworkDeviceDriver::getVlanFdbIds(DeviceContext *context, NObject *node, DriverData *driverData)
{
   SNMP_Transport *snmp = context->getSNMPTransport();
   if (snmp == nullptr)
      return nullptr;
   auto mapping = new StructArray<VlanFdbId>(0, 64);
   // dot1qVlanFdbId, indexed by dot1qVlanTimeMark and dot1qVlanIndex
   if (SnmpWalk(snmp, { 1, 3, 6, 1, 2, 1, 17, 7, 1, 4, 2, 1, 3 },
      [mapping] (SNMP_Variable *var) -> uint32_t
      {
         VlanFdbId *m = mapping->addPlaceholder();
         m->vlanId = var->getName().getLastElement();
         m->fdbId = var->getValueAsUInt();
         return SNMP_ERR_SUCCESS;
      }) != SNMP_ERR_SUCCESS)
   {
      delete_and_null(mapping);
   }
   return mapping;
}

/**
 * Get device cluster mode. Default implementation always return CLUSTER_MODE_STANDALONE.
 *
 * @param context device context
 * @param node Node
 * @param driverData driver-specific data previously created in analyzeDevice
 * @return cluster mode (one of CLUSTER_MODE_STANDALONE, CLUSTER_MODE_ACTIVE, CLUSTER_MODE_STANDBY)
 */
int NetworkDeviceDriver::getClusterMode(DeviceContext *context, NObject *node, DriverData *driverData)
{
   return CLUSTER_MODE_STANDALONE;
}

/**
 * Returns true if device is a standalone wireless access point (not managed by a controller). Default implementation always return false.
 *
 * @param context device context
 * @param node Node
 * @param driverData driver-specific data previously created in analyzeDevice
 * @return true if device is a standalone wireless access point
 */
bool NetworkDeviceDriver::isWirelessAccessPoint(DeviceContext *context, NObject *node, DriverData *driverData)
{
   return false;
}

/**
 * Get list of radio interfaces for standalone access point. Default implementation always return NULL.
 *
 * @param context device context
 * @param node Node
 * @param driverData driver-specific data previously created in analyzeDevice
 * @return list of radio interfaces for standalone access point
 */
StructArray<RadioInterfaceInfo> *NetworkDeviceDriver::getRadioInterfaces(DeviceContext *context, NObject *node, DriverData *driverData)
{
   return nullptr;
}

/**
 * Returns true if device is a wireless controller. Default implementation always return false.
 *
 * @param context device context
 * @param node Node
 * @param driverData driver-specific data previously created in analyzeDevice
 * @return true if device is a wireless controller
 */
bool NetworkDeviceDriver::isWirelessController(DeviceContext *context, NObject *node, DriverData *driverData)
{
   return false;
}

/**
 * Get list of wireless access points managed by this controller. Default implementation always return NULL.
 *
 * @param context device context
 * @param node Node
 * @param driverData driver-specific data previously created in analyzeDevice
 * @return list of access points
 */
ObjectArray<AccessPointInfo> *NetworkDeviceDriver::getAccessPoints(DeviceContext *context, NObject *node, DriverData *driverData)
{
   return nullptr;
}

/**
 * Get list of associated wireless stations. Default implementation always return NULL.
 *
 * @param context device context
 * @param node Node
 * @param driverData driver-specific data previously created in analyzeDevice
 * @return list of associated wireless stations
 */
ObjectArray<WirelessStationInfo> *NetworkDeviceDriver::getWirelessStations(DeviceContext *context, NObject *node, DriverData *driverData)
{
   return nullptr;
}

/**
 * Get access point state
 *
 * @param context device context
 * @param node Node
 * @param driverData driver-specific data previously created in analyzeDevice
 * @param apIndex access point index
 * @param macAddr access point MAC address
 * @param ipAddr access point IP address
 * @param radioInterfaces list of radio interfaces for this AP
 * @return state of access point or AP_UNKNOWN if it cannot be determined
 */
AccessPointState NetworkDeviceDriver::getAccessPointState(DeviceContext *context, NObject *node, DriverData *driverData,
      uint32_t apIndex, const MacAddress& macAddr, const InetAddress& ipAddr, const StructArray<RadioInterfaceInfo>& radioInterfaces)
{
   return AP_UNKNOWN;
}

/**
 * Check if driver can provide additional metrics
 */
bool NetworkDeviceDriver::hasMetrics()
{
   return false;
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
DataCollectionError NetworkDeviceDriver::getMetric(DeviceContext *context, NObject *node, DriverData *driverData, const wchar_t *name, wchar_t *value, size_t size)
{
   return DCE_NOT_SUPPORTED;
}

/**
 * Get list of metrics supported by driver
 *
 * @param context device context
 * @param node Node
 * @param driverData driver-specific data previously created in analyzeDevice
 * @return list of metrics supported by driver or NULL on error
 */
ObjectArray<AgentParameterDefinition> *NetworkDeviceDriver::getAvailableMetrics(DeviceContext *context, NObject *node, DriverData *driverData)
{
   return NULL;
}

/**
 * Register standard host MIB metrics
 *
 * @param metrics list of driver's metrics to fill
 */
void NetworkDeviceDriver::registerHostMibMetrics(ObjectArray<AgentParameterDefinition> *metrics)
{
   metrics->add(new AgentParameterDefinition(_T("HostMib.Memory.Physical.Free"), _T("Free physical memory"), DCI_DT_UINT64));
   metrics->add(new AgentParameterDefinition(_T("HostMib.Memory.Physical.FreePerc"), _T("Percentage of free physical memory"), DCI_DT_FLOAT));
   metrics->add(new AgentParameterDefinition(_T("HostMib.Memory.Physical.Total"), _T("Total physical memory"), DCI_DT_UINT64));
   metrics->add(new AgentParameterDefinition(_T("HostMib.Memory.Physical.Used"), _T("Used physical memory"), DCI_DT_UINT64));
   metrics->add(new AgentParameterDefinition(_T("HostMib.Memory.Physical.UsedPerc"), _T("Percentage of used physical memory"), DCI_DT_FLOAT));
}

/**
 * Get value of standard host MIB metric
 *
 * @param context device context
 * @param driverData driver-specific data previously created in analyzeDevice (must be derived from HostMibDriverData)
 * @param name metric name
 * @param value buffer for metric value (size at least MAX_RESULT_LENGTH)
 * @param size buffer size
 * @return data collection error code
 */
DataCollectionError NetworkDeviceDriver::getHostMibMetric(SNMP_Transport *snmp, HostMibDriverData *driverData, const TCHAR *name, TCHAR *value, size_t size)
{
   const HostMibStorageEntry *e;
   const TCHAR *suffix;
   if (!_tcsnicmp(name, _T("HostMib.Memory.Physical."), 24))
   {
      e = driverData->getPhysicalMemory(snmp);
      suffix = &name[24];
   }
   else
   {
      return DCE_NOT_SUPPORTED;
   }

   return ((e != nullptr) && e->getMetric(suffix, value, size)) ? DCE_SUCCESS : DCE_NOT_SUPPORTED;
}

/**
 * Handler for ARP enumeration via ipNetToMediaTable (RFC 1213).
 * OID index: ipNetToMediaIfIndex.ipNetToMediaNetAddress (ifIndex followed by 4-octet IPv4 address)
 */
static uint32_t HandlerArpIpNetToMedia(SNMP_Variable *var, SNMP_Transport *transport, ArpCache *arpCache)
{
   MacAddress macAddr = var->getValueAsMACAddr();
   if (macAddr.isValid())
   {
      const SNMP_ObjectId& oid = var->getName();
      uint32_t ifIndex = oid.getElement(oid.length() - 5);
      uint32_t ipAddr = (oid.getElement(oid.length() - 4) << 24) | (oid.getElement(oid.length() - 3) << 16) | (oid.getElement(oid.length() - 2) << 8) | oid.getElement(oid.length() - 1);
      arpCache->addEntry(InetAddress(ipAddr), macAddr, ifIndex);
   }
   return SNMP_ERR_SUCCESS;
}

/**
 * Handler for ARP enumeration via ipNetToPhysicalTable (RFC 4293).
 * OID index: ipNetToPhysicalIfIndex.ipNetToPhysicalNetAddressType.ipNetToPhysicalNetAddress
 * where ipNetToPhysicalNetAddress is an InetAddress octet string. RFC 4293 encodes it with
 * a length prefix (4 octets for IPv4, 16 for IPv6), but some devices (e.g. Cisco Firepower)
 * omit the length octet. Both forms are accepted; total OID length tells them apart.
 * Zone index of ipv4z/ipv6z addresses (4 trailing octets) is ignored.
 */
static uint32_t HandlerArpIpNetToPhysical(SNMP_Variable *var, SNMP_Transport *transport, ArpCache *arpCache)
{
   MacAddress macAddr = var->getValueAsMACAddr();
   if (!macAddr.isValid())
      return SNMP_ERR_SUCCESS;

   const SNMP_ObjectId& oid = var->getName();
   size_t oidLen = oid.length();

   // Minimum OID length: base(10) + ifIndex(1) + addrType(1)
   if (oidLen < 12)
      return SNMP_ERR_SUCCESS;

   uint32_t ifIndex = oid.getElement(10);
   uint32_t addrType = oid.getElement(11);

   size_t addrLen;
   switch(addrType)
   {
      case 1:  // ipv4
         addrLen = 4;
         break;
      case 2:  // ipv6
         addrLen = 16;
         break;
      case 3:  // ipv4z
         addrLen = 8;
         break;
      case 4:  // ipv6z
         addrLen = 20;
         break;
      default:
         return SNMP_ERR_SUCCESS;
   }

   size_t addrStart;
   if (oidLen == 12 + addrLen)
   {
      addrStart = 12;   // length octet omitted
   }
   else if ((oidLen == 13 + addrLen) && (oid.getElement(12) == addrLen))
   {
      addrStart = 13;
   }
   else
   {
      nxlog_debug_tag(DEBUG_TAG, 7, _T("HandlerArpIpNetToPhysical: unexpected index format in OID %s"), oid.toString().cstr());
      return SNMP_ERR_SUCCESS;
   }

   if ((addrType == 1) || (addrType == 3))
   {
      uint32_t ipAddr = (oid.getElement(addrStart) << 24) | (oid.getElement(addrStart + 1) << 16) | (oid.getElement(addrStart + 2) << 8) | oid.getElement(addrStart + 3);
      arpCache->addEntry(InetAddress(ipAddr), macAddr, ifIndex);
   }
   else
   {
      BYTE addr[16];
      for(int i = 0; i < 16; i++)
         addr[i] = static_cast<BYTE>(oid.getElement(addrStart + i));
      arpCache->addEntry(InetAddress(addr), macAddr, ifIndex);
   }

   return SNMP_ERR_SUCCESS;
}

/**
 * Get ARP cache
 *
 * @param context device context
 * @param driverData driver-specific data previously created in analyzeDevice (must be derived from HostMibDriverData)
 * @return ARP cache or NULL on failure
 */
shared_ptr<ArpCache> NetworkDeviceDriver::getArpCache(DeviceContext *context, DriverData *driverData)
{
   SNMP_Transport *snmp = context->getSNMPTransport();
   if (snmp == nullptr)
      return shared_ptr<ArpCache>();
   shared_ptr<ArpCache> arpCache = make_shared<ArpCache>();

   // Try ipNetToPhysicalTable (RFC 4293) first - supports both IPv4 and IPv6
   uint32_t rc = SnmpWalk(snmp, { 1, 3, 6, 1, 2, 1, 4, 35, 1, 4 }, HandlerArpIpNetToPhysical, arpCache.get(), false, true);
   if (rc == SNMP_ERR_ABORTED)
      return shared_ptr<ArpCache>();

   // Fall back to legacy ipNetToMediaTable (RFC 1213) if newer table cannot be read or returned no results
   if ((rc != SNMP_ERR_SUCCESS) || (arpCache->size() == 0))
   {
      arpCache = make_shared<ArpCache>();
      if (SnmpWalk(snmp, { 1, 3, 6, 1, 2, 1, 4, 22, 1, 2 }, HandlerArpIpNetToMedia, arpCache.get(), false, true) != SNMP_ERR_SUCCESS)
         return shared_ptr<ArpCache>();
   }

   if (arpCache->size() == 0)
      arpCache.reset();
   return arpCache;
}

/**
 * Get DHCP scopes configured on device that acts as DHCP server. Driver may use any transport available in
 * device context (for example, SNMP for pool statistics with fallback to CLI over SSH), and must check
 * availability of transports not declared as required. Scopes should be identified by network address in
 * "address/bits" form (see DhcpScopeInfo::setNetwork), so they match scopes reported by agents.
 * DCE_NOT_SUPPORTED is treated by configuration poll as definite answer and clears DHCP server capability
 * of the node, so it should be returned only when the device has no DHCP server configured or no transport
 * needed to read DHCP information is available in the context. Errors that leave the answer unknown (timeout,
 * SNMP authentication error, command rejected by device) should be reported with another error code.
 * Default implementation returns DCE_NOT_SUPPORTED.
 *
 * @param context device context
 * @param node node object
 * @param driverData driver-specific data previously created in analyzeDevice
 * @param scopes array to add scopes to
 * @return DCE_SUCCESS on success, DCE_NOT_SUPPORTED if device is not a DHCP server or driver cannot read DHCP information, or other error code
 */
DataCollectionError NetworkDeviceDriver::getDhcpScopes(DeviceContext *context, NObject *node, DriverData *driverData, ObjectArray<DhcpScopeInfo> *scopes)
{
   return DCE_NOT_SUPPORTED;
}

/**
 * Get DHCP leases from all scopes on device that acts as DHCP server. Scope ID in each lease must match ID of the
 * scope returned by getDhcpScopes (empty if address does not belong to any known scope). Driver that can read
 * scopes but has no source of lease information with transports available in device context (typical for
 * SNMP-only access) should return DCE_NOT_SUPPORTED. Default implementation returns DCE_NOT_SUPPORTED.
 *
 * @param context device context
 * @param node node object
 * @param driverData driver-specific data previously created in analyzeDevice
 * @param leases array to add leases to
 * @return DCE_SUCCESS on success, DCE_NOT_SUPPORTED if lease information is not available, or other error code
 */
DataCollectionError NetworkDeviceDriver::getDhcpLeases(DeviceContext *context, NObject *node, DriverData *driverData, ObjectArray<DhcpLeaseInfo> *leases)
{
   return DCE_NOT_SUPPORTED;
}

/**
 * Get link layer neighbors.
 *
 * @param context device context
 * @param driverData driver-specific data previously created in analyzeDevice
 * @param ignoreStandardMibs driver can set referenced variable to true to indicate that server should not attempt to read data from standard MIBs (LLDP, CDP, NDP, STP)
 * @return known link layer neighbors or NULL if none known or functionality is not supported
 */
ObjectArray<LinkLayerNeighborInfo> *NetworkDeviceDriver::getLinkLayerNeighbors(DeviceContext *context, DriverData *driverData, bool *ignoreStandardMibs)
{
   return nullptr;
}

/**
 * Get SSH driver hints for interactive CLI sessions.
 * Derived drivers can override this to provide device-specific hints.
 * Default implementation relies on default values provided in SSHDriverHints constructor.
 *
 * @param hints pointer to SSHDriverHints structure to be filled
 */
void NetworkDeviceDriver::getSSHDriverHints(SSHDriverHints *hints) const
{
}

/**
 * Check if device configuration backup is supported by this driver for given device.
 * Default implementation reports support when NETCONF is available, as running
 * configuration can then be read with standard get-config operation. Drivers with
 * device-specific backup implementation should override this.
 *
 * @param ctx device context
 * @return true if config backup is supported
 */
bool NetworkDeviceDriver::isConfigBackupSupported(DeviceContext *ctx)
{
   return ctx->isNETCONFAvailable();
}

/**
 * Get running configuration from device. Default implementation reads running datastore
 * with NETCONF get-config operation and returns content of data element as XML document.
 * Namespace declarations inherited from rpc-reply envelope are copied onto data element,
 * so the result is a self-contained document.
 *
 * @param ctx backup context providing connection methods
 * @param output byte stream to receive configuration data
 * @return true on success
 */
bool NetworkDeviceDriver::getRunningConfig(DeviceContext *ctx, ByteStream *output)
{
   if (!ctx->isNETCONFAvailable())
      return false;

   char *reply = ctx->executeNETCONFRequest("<get-config><source><running/></source></get-config>");
   if (reply == nullptr)
   {
      nxlog_debug_tag(DEBUG_TAG, 5, _T("NetworkDeviceDriver::getRunningConfig: NETCONF RPC execution failed"));
      return false;
   }

   NETCONF_Response response;
   bool success = response.parse(reply, strlen(reply)) && response.isSuccess();
   MemFree(reply);
   if (!success)
   {
      nxlog_debug_tag(DEBUG_TAG, 5, _T("NetworkDeviceDriver::getRunningConfig: device returned error (%s)"), response.getErrorText().cstr());
      return false;
   }

   pugi::xml_node data = response.getData();
   if (!data || !data.first_child())
   {
      nxlog_debug_tag(DEBUG_TAG, 5, _T("NetworkDeviceDriver::getRunningConfig: no configuration data in device reply"));
      return false;
   }

   pugi::xml_document document;
   pugi::xml_node root = document.append_copy(data);
   for(pugi::xml_node parent = data.parent(); parent.type() == pugi::node_element; parent = parent.parent())
   {
      for(pugi::xml_attribute attr = parent.first_attribute(); attr; attr = attr.next_attribute())
      {
         if ((!strcmp(attr.name(), "xmlns") || !strncmp(attr.name(), "xmlns:", 6)) && !root.attribute(attr.name()))
            root.append_attribute(attr.name()) = attr.value();
      }
   }

   xml_byte_stream_writer writer(*output);
   document.print(writer, "    ", pugi::format_default);
   return output->size() > 0;
}

/**
 * Get startup configuration from device.
 *
 * @param ctx backup context providing connection methods
 * @param output byte stream to receive configuration data
 * @return true on success
 */
bool NetworkDeviceDriver::getStartupConfig(DeviceContext *ctx, ByteStream *output)
{
   return false;
}

/**
 * Check if device configuration restore is supported by this driver.
 * Default implementation returns false. Drivers that support config restore should override this.
 *
 * @return true if config restore is supported
 */
bool NetworkDeviceDriver::isConfigRestoreSupported()
{
   return false;
}

/**
 * Restore (push) configuration to device with merge semantics.
 *
 * @param ctx backup context providing connection methods
 * @param config configuration data to push
 * @param errorLog buffer to receive error details on failure
 * @param progressCallback called after each successfully applied command unit as (done, total)
 * @return true on success
 */
bool NetworkDeviceDriver::restoreConfig(DeviceContext *ctx, const ByteStream& config, StringBuffer *errorLog,
      const std::function<void (int, int)>& progressCallback)
{
   errorLog->append(L"Configuration restore is not supported by device driver");
   return false;
}
