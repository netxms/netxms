/*
** nxdbmgr - NetXMS database manager
** Copyright (C) 2026 Raden Solutions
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
** File: upgrade_v72.cpp
**
**/

#include "nxdbmgr.h"

/**
 * Upgrade from 72.4 to 72.5
 */
static bool H_UpgradeFromV4()
{
   CHK_EXEC(CreateConfigParam(L"NetworkDiscovery.UseDHCPLeases", L"0",
      L"Use active DHCP leases for new node discovery. Leases are taken from nodes that are DHCP servers and have network discovery polls enabled.",
      nullptr, 'B', true, false, false, false));
   CHK_EXEC(CreateConfigParam(L"Objects.Nodes.ResolveNames.UseDHCPLeases", L"0",
      L"Use host name from active DHCP lease as node name if node name is an IP address that cannot be resolved by other means (see Objects.Nodes.ResolveNames). Host names in DHCP leases are chosen by DHCP clients and may not be unique.",
      nullptr, 'B', true, false, false, false));
   CHK_EXEC(SetMinorSchemaVersion(5));
   return true;
}

/**
 * Upgrade from 72.3 to 72.4
 */
static bool H_UpgradeFromV3()
{
   // Mobile device connector is removed together with its configuration
   CHK_EXEC(SQLQuery(L"DELETE FROM config WHERE var_name IN ('MobileDeviceListenerPort','ThreadPool.MobileDevices.BaseSize','ThreadPool.MobileDevices.MaxSize')"));
   CHK_EXEC(SQLQuery(L"DELETE FROM config_values WHERE var_name='MobileDeviceListenerPort'"));

   // Clear no longer used access right bit 18 (former SYSTEM_ACCESS_MOBILE_DEVICE_LOGIN = 0x40000 = 262144) from all users and groups
   if ((g_dbSyntax == DB_SYNTAX_DB2) || (g_dbSyntax == DB_SYNTAX_ORACLE))
   {
      CHK_EXEC(SQLQuery(L"UPDATE users SET system_access=system_access-262144 WHERE BITAND(system_access, 262144)<>0"));
      CHK_EXEC(SQLQuery(L"UPDATE user_groups SET system_access=system_access-262144 WHERE BITAND(system_access, 262144)<>0"));
   }
   else if (g_dbSyntax == DB_SYNTAX_MSSQL)
   {
      CHK_EXEC(SQLQuery(L"UPDATE users SET system_access=system_access-262144 WHERE (CAST(system_access AS bigint) & CAST(262144 AS bigint))<>0"));
      CHK_EXEC(SQLQuery(L"UPDATE user_groups SET system_access=system_access-262144 WHERE (CAST(system_access AS bigint) & CAST(262144 AS bigint))<>0"));
   }
   else
   {
      CHK_EXEC(SQLQuery(L"UPDATE users SET system_access=system_access-262144 WHERE (system_access & 262144)<>0"));
      CHK_EXEC(SQLQuery(L"UPDATE user_groups SET system_access=system_access-262144 WHERE (system_access & 262144)<>0"));
   }
   CHK_EXEC(SetMinorSchemaVersion(4));
   return true;
}

/**
 * Upgrade from 72.2 to 72.3
 */
static bool H_UpgradeFromV2()
{
   CHK_EXEC(SQLBatch(
      L"ALTER TABLE mobile_devices ADD token_hash varchar(64)\n"
      L"ALTER TABLE mobile_devices ADD token_issue_time integer\n"
      L"UPDATE mobile_devices SET token_issue_time=0\n"
      L"<END>"));
   CHK_EXEC(DBSetNotNullConstraint(g_dbHandle, L"mobile_devices", L"token_issue_time"));
   CHK_EXEC(SetMinorSchemaVersion(3));
   return true;
}

/**
 * Upgrade from 72.1 to 72.2
 */
static bool H_UpgradeFromV1()
{
   if (GetSchemaLevelForMajorVersion(71) < 62)
   {
      CHK_EXEC(SQLQuery(L"UPDATE config SET var_value='0',default_value='0',description='Listener port for connections from mobile agent. Set to 0 to disable the listener.' WHERE var_name='MobileDeviceListenerPort'"));
      CHK_EXEC(SetSchemaLevelForMajorVersion(71, 62));
   }
   CHK_EXEC(SetMinorSchemaVersion(2));
   return true;
}

/**
 * Upgrade from 72.0 to 72.1
 */
static bool H_UpgradeFromV0()
{
   CHK_EXEC(CreateTable(
      L"CREATE TABLE kpi_model_parameter_sets ("
      L"   id integer not null,"
      L"   facility_id integer not null,"
      L"   provider_id varchar(63) not null,"
      L"   object_id integer not null,"
      L"   effective_from integer not null,"
      L"   justification varchar(1023) not null,"
      L"   created_by integer not null,"
      L"   created_at $SQL:INT64 not null,"
      L"   superseded_by integer not null,"
      L"   PRIMARY KEY(id))"));

   CHK_EXEC(CreateTable(
      L"CREATE TABLE kpi_model_parameter_values ("
      L"   set_id integer not null,"
      L"   param_name varchar(63) not null,"
      L"   param_value $SQL:DOUBLE not null,"
      L"   PRIMARY KEY(set_id,param_name))"));

   CHK_EXEC(SQLQuery(L"ALTER TABLE kpi_daily_diagnostics ADD input_name varchar(63)"));

   // Slot is not part of metering profile anymore
   CHK_EXEC(SQLQuery(L"DELETE FROM kpi_metering_profiles WHERE slot_tag='power.feed'"));

   CHK_EXEC(SetMinorSchemaVersion(1));
   return true;
}

/**
 * Upgrade map
 */
static struct
{
   int version;
   int nextMajor;
   int nextMinor;
   bool (*upgradeProc)();
} s_dbUpgradeMap[] = {
   { 4,  72, 5,  H_UpgradeFromV4  },
   { 3,  72, 4,  H_UpgradeFromV3  },
   { 2,  72, 3,  H_UpgradeFromV2  },
   { 1,  72, 2,  H_UpgradeFromV1  },
   { 0,  72, 1,  H_UpgradeFromV0  },
   { 0,  0,  0,  nullptr }
};

/**
 * Upgrade database to new version
 */
bool MajorSchemaUpgrade_V72()
{
   int32_t major, minor;
   if (!DBGetSchemaVersion(g_dbHandle, &major, &minor))
      return false;

   while ((major == 72) && (minor < DB_SCHEMA_VERSION_V72_MINOR))
   {
      // Find upgrade procedure
      int i;
      for (i = 0; s_dbUpgradeMap[i].upgradeProc != nullptr; i++)
         if (s_dbUpgradeMap[i].version == minor)
            break;
      if (s_dbUpgradeMap[i].upgradeProc == nullptr)
      {
         WriteToTerminalEx(L"Unable to find upgrade procedure for version 72.%d\n", minor);
         return false;
      }
      WriteToTerminalEx(L"Upgrading from version 72.%d to %d.%d\n", minor, s_dbUpgradeMap[i].nextMajor, s_dbUpgradeMap[i].nextMinor);
      DBBegin(g_dbHandle);
      if (s_dbUpgradeMap[i].upgradeProc())
      {
         DBCommit(g_dbHandle);
         if (!DBGetSchemaVersion(g_dbHandle, &major, &minor))
            return false;
      }
      else
      {
         WriteToTerminal(L"Rolling back last stage due to upgrade errors...\n");
         DBRollback(g_dbHandle);
         return false;
      }
   }
   return true;
}
