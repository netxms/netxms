/* 
** NetXMS - Network Management System
** Drivers for HPE (Hewlett Packard Enterprise) devices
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
** File: hpe.h
**
**/

#ifndef _hpe_h_
#define _hpe_h_

#include <nddrv.h>
#include <netxms-version.h>

/**
 * Driver for HPE Aruba CX (AOS-CX) switches
 */
class ArubaCXDriver : public NetworkDeviceDriver
{
public:
   virtual const TCHAR *getName() override;
   virtual const TCHAR *getVersion() override;

   virtual int isPotentialDevice(const SNMP_ObjectId& oid) override;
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
 * Driver for Aruba switches
 */
class ArubaSwitchDriver : public NetworkDeviceDriver
{
public:
   virtual const TCHAR *getName() override;
   virtual const TCHAR *getVersion() override;

   virtual int isPotentialDevice(const SNMP_ObjectId& oid) override;
   virtual bool isDeviceSupported(DeviceContext *context, const SNMP_ObjectId& oid) override;
   virtual bool getHardwareInformation(DeviceContext *context, NObject *node, DriverData *driverData, DeviceHardwareInfo *hwInfo) override;
   virtual bool isWirelessController(DeviceContext *context, NObject *node, DriverData *driverData) override;
   virtual ObjectArray<AccessPointInfo> *getAccessPoints(DeviceContext *context, NObject *node, DriverData *driverData) override;
   virtual ObjectArray<WirelessStationInfo> *getWirelessStations(DeviceContext *context, NObject *node, DriverData *driverData) override;
   virtual AccessPointState getAccessPointState(DeviceContext *context, NObject *node, DriverData *driverData,
         uint32_t apIndex, const MacAddress& macAddr, const InetAddress& ipAddr, const StructArray<RadioInterfaceInfo>& radioInterfaces) override;
   virtual void getSSHDriverHints(SSHDriverHints *hints) const override;
   virtual bool isConfigBackupSupported(DeviceContext *ctx) override;
   virtual bool getRunningConfig(DeviceContext *ctx, ByteStream *output) override;
};

/**
 * Base class for drivers for Comware-based devices (H3C, HP A-series)
 */
class ComwareDeviceDriver : public NetworkDeviceDriver
{
public:
   virtual void getSSHDriverHints(SSHDriverHints *hints) const override;
   virtual bool isConfigBackupSupported(DeviceContext *ctx) override;
   virtual bool getRunningConfig(DeviceContext *ctx, ByteStream *output) override;
   virtual bool getStartupConfig(DeviceContext *ctx, ByteStream *output) override;
};

/**
 * Driver for H3C (now HP A-series) switches
 */
class H3CDriver : public ComwareDeviceDriver
{
public:
	virtual const TCHAR *getName() override;
	virtual const TCHAR *getVersion() override;

	virtual int isPotentialDevice(const SNMP_ObjectId& oid) override;
	virtual bool isDeviceSupported(DeviceContext *context, const SNMP_ObjectId& oid) override;
	virtual void analyzeDevice(DeviceContext *context, const SNMP_ObjectId& oid, NObject *node, DriverData **driverData) override;
	virtual InterfaceList *getInterfaces(DeviceContext *context, NObject *node, DriverData *driverData, bool useIfXTable) override;
   virtual VlanList *getVlans(DeviceContext *context, NObject *node, DriverData *driverData) override;
   virtual int getModulesOrientation(DeviceContext *context, NObject *node, DriverData *driverData) override;
   virtual void getModuleLayout(DeviceContext *context, NObject *node, DriverData *driverData, int module, NDD_MODULE_LAYOUT *layout) override;
};

/**
 * Driver for HP switches with HH3C MIB support
 */
class HPSwitchDriver : public ComwareDeviceDriver
{
public:
   virtual const TCHAR *getName() override;
   virtual const TCHAR *getVersion() override;

   virtual int isPotentialDevice(const SNMP_ObjectId& oid) override;
   virtual bool isDeviceSupported(DeviceContext *context, const SNMP_ObjectId& oid) override;
   virtual InterfaceList *getInterfaces(DeviceContext *context, NObject *node, DriverData *driverData, bool useIfXTable) override;
};

/**
 * Driver for HPE iLO controllers
 */
class ILODriver : public NetworkDeviceDriver
{
public:
   virtual const TCHAR *getName() override;
   virtual const TCHAR *getVersion() override;

   virtual int isPotentialDevice(const SNMP_ObjectId& oid) override;
   virtual bool isDeviceSupported(DeviceContext *context, const SNMP_ObjectId& oid) override;
   virtual bool getHardwareInformation(DeviceContext *context, NObject *node, DriverData *driverData, DeviceHardwareInfo *hwInfo) override;
   virtual bool getFirmwareInformation(DeviceContext *context, NObject *node, DriverData *driverData, StructArray<FirmwareInfo> *firmware) override;
   virtual InterfaceList *getInterfaces(DeviceContext *context, NObject *node, DriverData *driverData, bool useIfXTable) override;
   virtual void getInterfaceState(DeviceContext *context, NObject *node, DriverData *driverData, uint32_t ifIndex, const TCHAR *ifName,
         uint32_t ifType, int ifTableSuffixLen, const uint32_t *ifTableSuffix, InterfaceAdminState *adminState, InterfaceOperState *operState, uint64_t *speed) override;
};

/**
 * Normalize version of HPE switch software image: letters naming hardware family, dot and dot-separated
 * integers ("FL.10.13.1080", "KB.16.11.0021", "R.11.25"). Returns false for anything else.
 */
static inline bool NormalizeHPEImageVersion(const wchar_t *image, wchar_t *version, size_t size)
{
   return (*image >= L'A') && (*image <= L'Z') && (wcschr(image, L'.') != nullptr) && NormalizeIntDotFirmwareVersion(image, version, size);
}

/**
 * Driver for HP ProCurve switches
 */
class ProCurveDriver : public NetworkDeviceDriver
{
public:
   virtual const TCHAR *getName() override;
   virtual const TCHAR *getVersion() override;

   virtual int isPotentialDevice(const SNMP_ObjectId& oid) override;
   virtual bool isDeviceSupported(DeviceContext *context, const SNMP_ObjectId& oid) override;
   virtual void analyzeDevice(DeviceContext *context, const SNMP_ObjectId& oid, NObject *node, DriverData **driverData) override;
   virtual bool getFirmwareInformation(DeviceContext *context, NObject *node, DriverData *driverData, StructArray<FirmwareInfo> *firmware) override;
   virtual InterfaceList *getInterfaces(DeviceContext *context, NObject *node, DriverData *driverData, bool useIfXTable) override;
   virtual void getSSHDriverHints(SSHDriverHints *hints) const override;
   virtual bool isConfigBackupSupported(DeviceContext *ctx) override;
   virtual bool getRunningConfig(DeviceContext *ctx, ByteStream *output) override;
   virtual bool getStartupConfig(DeviceContext *ctx, ByteStream *output) override;
   virtual bool isConfigRestoreSupported() override;
   virtual bool restoreConfig(DeviceContext *ctx, const ByteStream& config, StringBuffer *errorLog,
         const std::function<void (int, int)>& progressCallback) override;
};

#endif
