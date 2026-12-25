/* 
** NetXMS - Network Management System
** Drivers Cisco devices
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
** File: cisco.h
**
**/

#ifndef _cisco_h_
#define _cisco_h_

#include <nddrv.h>

#define DEBUG_TAG_CISCO _T("ndd.cisco")

/**
 * Strip diagnostic preamble from Cisco configuration output.
 * Removes lines like "Building configuration..." that appear before the actual config
 * which always starts with a comment line (!)
 */
static inline void StripCiscoConfigPreamble(ByteStream *output)
{
   const char *data = reinterpret_cast<const char*>(output->buffer());
   size_t len = output->size();

   // Find first line starting with '!' which marks the beginning of actual configuration
   size_t pos = 0;
   while (pos < len)
   {
      if (data[pos] == '!')
         break;
      // Skip to next line
      while (pos < len && data[pos] != '\n')
         pos++;
      if (pos < len)
         pos++;
   }

   if (pos > 0 && pos < len)
      output->truncateLeft(pos);
}

/**
 * Time to skip reading of BRIDGE-MIB in per-VLAN SNMP contexts after device rejected all of them (in seconds)
 */
#define VLAN_CONTEXT_RETRY_INTERVAL 86400

/**
 * Time during which device should reject all per-VLAN SNMP contexts on every attempt before reading
 * in these contexts is suspended (in seconds)
 */
#define VLAN_CONTEXT_REJECT_CONFIRMATION_TIME 3600

/**
 * Driver data for devices handled by CiscoDeviceDriver and derived drivers. Members are advisory values
 * that can be accessed by concurrent polls without locking.
 */
class CiscoDriverData : public DriverData
{
private:
   time_t m_vlanContextFirstRejectTime;   // Time of first attempt when device rejected all per-VLAN SNMP contexts (0 if last attempt was successful)
   time_t m_vlanContextSuspendTime;       // Time when reading in per-VLAN SNMP contexts was suspended (0 if not suspended)

public:
   CiscoDriverData() : DriverData()
   {
      m_vlanContextFirstRejectTime = 0;
      m_vlanContextSuspendTime = 0;
   }

   /**
    * Check if reading in per-VLAN SNMP contexts is suspended
    */
   bool isVlanContextSuspended() const
   {
      return (m_vlanContextSuspendTime != 0) && (time(nullptr) - m_vlanContextSuspendTime < VLAN_CONTEXT_RETRY_INTERVAL);
   }

   /**
    * Register successful request in per-VLAN SNMP context
    */
   void vlanContextAccepted()
   {
      m_vlanContextFirstRejectTime = 0;
      m_vlanContextSuspendTime = 0;
   }

   /**
    * Register attempt when device rejected all per-VLAN SNMP contexts. Reading in these contexts is suspended only
    * when such attempt is made at least confirmation time after first one, without successful attempt in between,
    * so that short term problem on a switch (lost responses when it is overloaded, for example) does not leave it
    * without per-VLAN data. Time of first rejected attempt is kept when retry interval expires, so device that
    * still rejects VLAN contexts is suspended again after one attempt. Returns true if reading was suspended.
    */
   bool vlanContextRejected()
   {
      time_t now = time(nullptr);
      if (m_vlanContextFirstRejectTime == 0)
      {
         m_vlanContextFirstRejectTime = now;
         return false;
      }
      if (now - m_vlanContextFirstRejectTime < VLAN_CONTEXT_REJECT_CONFIRMATION_TIME)
         return false;
      m_vlanContextSuspendTime = now;
      return true;
   }
};

/**
 * Generic Cisco driver
 */
class CiscoDeviceDriver : public NetworkDeviceDriver
{
public:
   virtual const TCHAR *getVersion() override;
   virtual void analyzeDevice(DeviceContext *context, const SNMP_ObjectId& oid, NObject *node, DriverData **driverData) override;
   virtual bool getHardwareInformation(DeviceContext *context, NObject *node, DriverData *driverData, DeviceHardwareInfo *hwInfo) override;
   virtual bool getFirmwareInformation(DeviceContext *context, NObject *node, DriverData *driverData, StructArray<FirmwareInfo> *firmware) override;
   virtual InterfaceList *getInterfaces(DeviceContext *context, NObject *node, DriverData *driverData, bool useIfXTable) override;
	virtual VlanList *getVlans(DeviceContext *context, NObject *node, DriverData *driverData) override;
   virtual StructArray<ForwardingDatabaseEntry> *getForwardingDatabase(DeviceContext *context, NObject *node, DriverData *driverData) override;
   virtual StructArray<BridgePort> *getBridgePorts(DeviceContext *context, NObject *node, DriverData *driverData) override;
   virtual DataCollectionError getDhcpScopes(DeviceContext *context, NObject *node, DriverData *driverData, ObjectArray<DhcpScopeInfo> *scopes) override;
   virtual DataCollectionError getDhcpLeases(DeviceContext *context, NObject *node, DriverData *driverData, ObjectArray<DhcpLeaseInfo> *leases) override;
   virtual void getSSHDriverHints(SSHDriverHints *hints) const override;
   virtual bool isConfigBackupSupported(DeviceContext *ctx) override;
   virtual bool getRunningConfig(DeviceContext *ctx, ByteStream *output) override;
   virtual bool getStartupConfig(DeviceContext *ctx, ByteStream *output) override;
   virtual bool isConfigRestoreSupported() override;
   virtual bool restoreConfig(DeviceContext *ctx, const ByteStream& config, StringBuffer *errorLog,
         const std::function<void (int, int)>& progressCallback) override;
};

/**
 * Generic driver
 */
class GenericCiscoDriver : public CiscoDeviceDriver
{
public:
   virtual const TCHAR *getName() override;

   virtual int isPotentialDevice(const SNMP_ObjectId& oid) override;
   virtual bool isDeviceSupported(DeviceContext *context, const SNMP_ObjectId& oid) override;
   virtual InterfaceList *getInterfaces(DeviceContext *context, NObject *node, DriverData *driverData, bool useIfXTable) override;
};

/**
 * Catalyst driver
 */
class CatalystDriver : public CiscoDeviceDriver
{
public:
   virtual const TCHAR *getName() override;

   virtual int isPotentialDevice(const SNMP_ObjectId& oid) override;
   virtual bool isDeviceSupported(DeviceContext *context, const SNMP_ObjectId& oid) override;
   virtual InterfaceList *getInterfaces(DeviceContext *context, NObject *node, DriverData *driverData, bool useIfXTable) override;
};

/**
 * Catalyst 2900 driver
 */
class Cat2900Driver : public CiscoDeviceDriver
{
public:
   virtual const TCHAR *getName() override;

   virtual int isPotentialDevice(const SNMP_ObjectId& oid) override;
   virtual bool isDeviceSupported(DeviceContext *context, const SNMP_ObjectId& oid) override;
   virtual InterfaceList *getInterfaces(DeviceContext *context, NObject *node, DriverData *driverData, bool useIfXTable) override;
};

/**
 * Cisco Firepower NGFW driver
 */
class CiscoFirepowerDriver : public NetworkDeviceDriver
{
public:
   virtual const TCHAR *getName() override;
   virtual const TCHAR *getVersion() override;

   virtual int isPotentialDevice(const SNMP_ObjectId& oid) override;
   virtual bool isDeviceSupported(DeviceContext *context, const SNMP_ObjectId& oid) override;
   virtual bool getHardwareInformation(DeviceContext *context, NObject *node, DriverData *driverData, DeviceHardwareInfo *hwInfo) override;
   virtual bool getFirmwareInformation(DeviceContext *context, NObject *node, DriverData *driverData, StructArray<FirmwareInfo> *firmware) override;
};

/**
 * Cisco ESW driver
 */
class CiscoEswDriver : public NetworkDeviceDriver
{
public:
   virtual const TCHAR *getName() override;

   virtual int isPotentialDevice(const SNMP_ObjectId& oid) override;
   virtual bool isDeviceSupported(DeviceContext *context, const SNMP_ObjectId& oid) override;
   virtual bool getHardwareInformation(DeviceContext *context, NObject *node, DriverData *driverData, DeviceHardwareInfo *hwInfo) override;
   virtual InterfaceList *getInterfaces(DeviceContext *context, NObject *node, DriverData *driverData, bool useIfXTable) override;
};

/**
 * Max number of modules (stack units) for SB switch
 */
#define SB_MAX_MODULE_NUMBER        64

/**
 * Max number of interfaces per row for SB switch
 */
#define SB_MAX_INTERFACES_PER_ROW   32

/**
 * Cisco SB module (stack unit) layout information
 */
struct SB_MODULE_LAYOUT
{
   UINT32 index;
   UINT32 minIfIndex;
   UINT32 maxIfIndex;
   UINT32 rows;
   UINT32 columns;
   UINT32 interfaces[SB_MAX_INTERFACES_PER_ROW * 2];
};

/**
 * Cisco SB driver
 */
class CiscoSbDriver : public NetworkDeviceDriver
{
private:
   int getPhysicalPortLayout(SNMP_Transport *snmp, SB_MODULE_LAYOUT *layout);

public:
   virtual const TCHAR *getName() override;

   virtual int isPotentialDevice(const SNMP_ObjectId& oid) override;
   virtual bool isDeviceSupported(DeviceContext *context, const SNMP_ObjectId& oid) override;
   virtual bool getHardwareInformation(DeviceContext *context, NObject *node, DriverData *driverData, DeviceHardwareInfo *hwInfo) override;
   virtual InterfaceList *getInterfaces(DeviceContext *context, NObject *node, DriverData *driverData, bool useIfXTable) override;
   virtual void getModuleLayout(DeviceContext *context, NObject *node, DriverData *driverData, int module, NDD_MODULE_LAYOUT *layout) override;
};

/**
 * Cisco Nexus driver
 */
class CiscoNexusDriver : public NetworkDeviceDriver
{
public:
   virtual const TCHAR *getName() override;

   virtual int isPotentialDevice(const SNMP_ObjectId& oid) override;
   virtual bool isDeviceSupported(DeviceContext *context, const SNMP_ObjectId& oid) override;
   virtual bool getHardwareInformation(DeviceContext *context, NObject *node, DriverData *driverData, DeviceHardwareInfo *hwInfo) override;
   virtual bool getFirmwareInformation(DeviceContext *context, NObject *node, DriverData *driverData, StructArray<FirmwareInfo> *firmware) override;
   virtual InterfaceList *getInterfaces(DeviceContext *context, NObject *node, DriverData *driverData, bool useIfXTable) override;
   virtual VlanList *getVlans(DeviceContext *context, NObject *node, DriverData *driverData) override;
   virtual void getSSHDriverHints(SSHDriverHints *hints) const override;
   virtual bool isConfigBackupSupported(DeviceContext *ctx) override;
   virtual bool getRunningConfig(DeviceContext *ctx, ByteStream *output) override;
   virtual bool getStartupConfig(DeviceContext *ctx, ByteStream *output) override;
   virtual bool isConfigRestoreSupported() override;
   virtual bool restoreConfig(DeviceContext *ctx, const ByteStream& config, StringBuffer *errorLog,
         const std::function<void (int, int)>& progressCallback) override;
};

/**
 * Maximum number of radio slots per access point examined in bsnAPIfTable
 */
#define AIRESPACE_MAX_RADIO_SLOTS   4

/**
 * Access point enumeration and state via AIRESPACE-WIRELESS-MIB (shared by AireOS and IOS-XE controller drivers)
 */
ObjectArray<AccessPointInfo> *AirespaceGetAccessPoints(SNMP_Transport *snmp);
bool GetCiscoFirmwareInformation(NetworkDeviceDriver *driver, DeviceContext *context, NObject *node, DriverData *driverData, StructArray<FirmwareInfo> *firmware);
AccessPointState AirespaceGetAccessPointState(SNMP_Transport *snmp, uint32_t apIndex, const MacAddress& macAddr,
      const StructArray<RadioInterfaceInfo>& radioInterfaces, const TCHAR *debugTag);

/**
 * Cisco AireOS Wireless LAN Controllers driver
 */
class CiscoWirelessControllerDriver : public NetworkDeviceDriver
{
public:
   virtual const TCHAR *getName() override;
   virtual const TCHAR *getVersion() override;

   virtual int isPotentialDevice(const SNMP_ObjectId& oid) override;
   virtual bool isDeviceSupported(DeviceContext *context, const SNMP_ObjectId& oid) override;
   virtual bool getHardwareInformation(DeviceContext *context, NObject *node, DriverData *driverData, DeviceHardwareInfo *hwInfo) override;
   virtual bool getFirmwareInformation(DeviceContext *context, NObject *node, DriverData *driverData, StructArray<FirmwareInfo> *firmware) override;
   virtual bool getVirtualizationType(DeviceContext *context, NObject *node, DriverData *driverData, VirtualizationType *vtype) override;
   virtual int getClusterMode(DeviceContext *context, NObject *node, DriverData *driverData) override;
   virtual bool isWirelessController(DeviceContext *context, NObject *node, DriverData *driverData) override;
   virtual ObjectArray<AccessPointInfo> *getAccessPoints(DeviceContext *context, NObject *node, DriverData *driverData) override;
   virtual ObjectArray<WirelessStationInfo> *getWirelessStations(DeviceContext *context, NObject *node, DriverData *driverData) override;
   virtual AccessPointState getAccessPointState(DeviceContext *context, NObject *node, DriverData *driverData,
         uint32_t apIndex, const MacAddress& macAddr, const InetAddress& ipAddr, const StructArray<RadioInterfaceInfo>& radioInterfaces) override;
};

/**
 * Cisco Catalyst 9800 (IOS-XE) Wireless LAN Controllers driver
 */
class CiscoC9800Driver : public CiscoDeviceDriver
{
public:
   virtual const TCHAR *getName() override;

   virtual int isPotentialDevice(const SNMP_ObjectId& oid) override;
   virtual bool isDeviceSupported(DeviceContext *context, const SNMP_ObjectId& oid) override;
   virtual bool getVirtualizationType(DeviceContext *context, NObject *node, DriverData *driverData, VirtualizationType *vtype) override;
   virtual int getClusterMode(DeviceContext *context, NObject *node, DriverData *driverData) override;
   virtual bool isWirelessController(DeviceContext *context, NObject *node, DriverData *driverData) override;
   virtual ObjectArray<AccessPointInfo> *getAccessPoints(DeviceContext *context, NObject *node, DriverData *driverData) override;
   virtual ObjectArray<WirelessStationInfo> *getWirelessStations(DeviceContext *context, NObject *node, DriverData *driverData) override;
   virtual AccessPointState getAccessPointState(DeviceContext *context, NObject *node, DriverData *driverData,
         uint32_t apIndex, const MacAddress& macAddr, const InetAddress& ipAddr, const StructArray<RadioInterfaceInfo>& radioInterfaces) override;
};

#endif
