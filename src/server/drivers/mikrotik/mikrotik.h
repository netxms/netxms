/* 
 ** NetXMS - Network Management System
 ** Driver for Mikrotik routers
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
 ** File: mikrotik.h
 **
 **/

#ifndef _mikrotik_h_
#define _mikrotik_h_

#include <nddrv.h>

#define DEBUG_TAG _T("ndd.mikrotik")

/**
 * Record from "print terse" output: flags and property map
 */
struct TerseRecord
{
   StringMap properties;
   MutableString flags;

   const wchar_t *get(const wchar_t *name) const { return properties.get(name); }
   bool hasFlag(wchar_t flag) const { return wcschr(flags, flag) != nullptr; }
};

ObjectArray<TerseRecord> *ExecuteTersePrint(DeviceContext *context, const char *command);

/**
 * Driver's class
 */
class MikrotikDriver : public NetworkDeviceDriver
{
public:
   virtual const wchar_t *getName() override;
   virtual const wchar_t *getVersion() override;

   virtual int isPotentialDevice(const SNMP_ObjectId& oid) override;
   virtual bool isDeviceSupported(DeviceContext *context, const SNMP_ObjectId& oid) override;
   virtual void analyzeDevice(DeviceContext *context, const SNMP_ObjectId& oid, NObject *node, DriverData **driverData) override;
   virtual bool getHardwareInformation(DeviceContext *context, NObject *node, DriverData *driverData, DeviceHardwareInfo *hwInfo) override;
   virtual bool getFirmwareInformation(DeviceContext *context, NObject *node, DriverData *driverData, StructArray<FirmwareInfo> *firmware) override;
   virtual InterfaceList* getInterfaces(DeviceContext *context, NObject *node, DriverData *driverData, bool useIfXTable) override;
   virtual bool lldpNameToInterfaceId(DeviceContext *context, NObject *node, DriverData *driverData, const wchar_t *lldpName, InterfaceId *id) override;
   virtual bool isFdbUsingIfIndex(const NObject *node, DriverData *driverData) override;
   virtual StructArray<ForwardingDatabaseEntry> *getForwardingDatabase(DeviceContext *context, NObject *node, DriverData *driverData) override;
   virtual bool isWirelessAccessPoint(DeviceContext *context, NObject *node, DriverData *driverData) override;
   virtual StructArray<RadioInterfaceInfo> *getRadioInterfaces(DeviceContext *context, NObject *node, DriverData *driverData) override;
   virtual ObjectArray<WirelessStationInfo> *getWirelessStations(DeviceContext *context, NObject *node, DriverData *driverData) override;
   virtual DataCollectionError getDhcpScopes(DeviceContext *context, NObject *node, DriverData *driverData, ObjectArray<DhcpScopeInfo> *scopes) override;
   virtual DataCollectionError getDhcpLeases(DeviceContext *context, NObject *node, DriverData *driverData, ObjectArray<DhcpLeaseInfo> *leases) override;
   virtual bool hasMetrics() override;
   virtual DataCollectionError getMetric(DeviceContext *context, NObject *node, DriverData *driverData, const TCHAR *name, TCHAR *value, size_t size) override;
   virtual ObjectArray<AgentParameterDefinition>* getAvailableMetrics(DeviceContext *context, NObject *node, DriverData *driverData) override;
   virtual void getSSHDriverHints(SSHDriverHints *hints) const override;
   virtual bool isConfigBackupSupported(DeviceContext *ctx) override;
   virtual bool getRunningConfig(DeviceContext *ctx, ByteStream *output) override;
};

/**
 * Mikrotik Device data
 */
class MikrotikDriverData : public HostMibDriverData
{
private:
   StringMap m_oidCache;
   time_t m_cacheTimestamp = 0;
   Mutex m_cacheLock;

   void updateDeviceInfoInternal(SNMP_Transport *snmp);
   uint32_t metricInfoWalkCallback(SNMP_Variable *v, SNMP_Transport *snmp);

public:
   bool getMetricOID(const TCHAR *name, SNMP_Transport *snmp, TCHAR *oid);
   void updateDeviceInfo(SNMP_Transport *snmp);
   void registerMetrics(ObjectArray<AgentParameterDefinition> *metrics);
};

#endif
