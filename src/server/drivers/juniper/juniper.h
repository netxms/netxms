/* 
** NetXMS - Network Management System
** Driver for Juniper Networks devices
** Copyright (C) 2003-2024 Victor Kirhenshtein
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
** File: juniper.h
**
**/

#ifndef _juniper_h_
#define _juniper_h_

#include <nddrv.h>
#include <map>

#define JUNIPER_DEBUG_TAG   _T("ndd.juniper")

/**
 * Driver's class
 */
class JuniperDriver : public NetworkDeviceDriver
{
private:
   VlanList *getVlansDot1q(DeviceContext *context, NObject *node, DriverData *driverData);

public:
	virtual const TCHAR *getName() override;
	virtual const TCHAR *getVersion() override;

   virtual uint32_t getSupportedTransports() const override;

	virtual int isPotentialDevice(const SNMP_ObjectId& oid) override;
	virtual bool isDeviceSupported(DeviceContext *context, const SNMP_ObjectId& oid) override;
   virtual bool getHardwareInformation(DeviceContext *context, NObject *node, DriverData *driverData, DeviceHardwareInfo *hwInfo) override;
   virtual bool getFirmwareInformation(DeviceContext *context, NObject *node, DriverData *driverData, StructArray<FirmwareInfo> *firmware) override;
	virtual InterfaceList *getInterfaces(DeviceContext *context, NObject *node, DriverData *driverData, bool useIfXTable) override;
   virtual VlanList *getVlans(DeviceContext *context, NObject *node, DriverData *driverData) override;
   virtual StructArray<VlanFdbId> *getVlanFdbIds(DeviceContext *context, NObject *node, DriverData *driverData) override;
   virtual int getModulesOrientation(DeviceContext *context, NObject *node, DriverData *driverData) override;
   virtual void getModuleLayout(DeviceContext *context, NObject *node, DriverData *driverData, int module, NDD_MODULE_LAYOUT *layout) override;
   virtual bool isLldpRemTableUsingIfIndex(const NObject *node, DriverData *driverData) override;
   virtual void getSSHDriverHints(SSHDriverHints *hints) const override;
   virtual bool isConfigBackupSupported(DeviceContext *ctx) override;
   virtual bool getRunningConfig(DeviceContext *ctx, ByteStream *output) override;
   virtual bool isConfigRestoreSupported() override;
   virtual bool restoreConfig(DeviceContext *ctx, const ByteStream& config, StringBuffer *errorLog,
         const std::function<void (int, int)>& progressCallback) override;
};

/**
 * Driver for Juniper ScreenOS devices (former Netscreen)
 */
class NetscreenDriver : public NetworkDeviceDriver
{
public:
   virtual const TCHAR *getName() override;
   virtual const TCHAR *getVersion() override;

   virtual int isPotentialDevice(const SNMP_ObjectId& oid) override;
   virtual bool isDeviceSupported(DeviceContext *context, const SNMP_ObjectId& oid) override;
   virtual InterfaceList *getInterfaces(DeviceContext *context, NObject *node, DriverData *driverData, bool useIfXTable) override;
};

#endif
