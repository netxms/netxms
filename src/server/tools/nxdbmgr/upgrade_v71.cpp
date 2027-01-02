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
** File: upgrade_v71.cpp
**
**/

#include "nxdbmgr.h"
#include <nxevent.h>

/**
 * Upgrade from 71.62 to 72.0
 */
static bool H_UpgradeFromV62()
{
   CHK_EXEC(SetMajorSchemaVersion(72, 0));
   return true;
}

/**
 * Upgrade from 71.61 to 71.62
 */
static bool H_UpgradeFromV61()
{
   CHK_EXEC(SQLQuery(L"UPDATE config SET var_value='0',default_value='0',description='Listener port for connections from mobile agent. Set to 0 to disable the listener.' WHERE var_name='MobileDeviceListenerPort'"));
   CHK_EXEC(SetMinorSchemaVersion(62));
   return true;
}

/**
 * Upgrade from 71.60 to 71.61
 */
static bool H_UpgradeFromV60()
{
   CHK_EXEC(DBResizeColumn(g_dbHandle, L"package_deployment_log", L"command", 4000, true));
   CHK_EXEC(SetMinorSchemaVersion(61));
   return true;
}

/**
 * Upgrade from 71.59 to 71.60
 */
static bool H_UpgradeFromV59()
{
   CHK_EXEC(DBDropColumn(g_dbHandle, L"thresholds", L"match_count"));
   CHK_EXEC(DBDropColumn(g_dbHandle, L"thresholds", L"clear_match_count"));
   CHK_EXEC(DBDropColumn(g_dbHandle, L"dct_threshold_instances", L"match_count"));
   CHK_EXEC(DBDropColumn(g_dbHandle, L"dct_threshold_instances", L"clear_match_count"));
   CHK_EXEC(SetMinorSchemaVersion(60));
   return true;
}

/**
 * Upgrade from 71.58 to 71.59
 */
static bool H_UpgradeFromV58()
{
   CHK_EXEC(CreateEventTemplate(EVENT_KPI_COMPONENT_MISSING, L"SYS_KPI_COMPONENT_MISSING",
            EVENT_SEVERITY_MAJOR, EF_LOG, L"a6f08ce0-5d21-4338-887e-67382133ae6f",
            L"No value of component %<component> for day %<day>: %<details>",
            L"Generated when daily value of KPI component cannot be computed for the last completed day of a facility, although slot of the component is declared in the metering profile, and the component was not missing before. Not generated again while the component stays without a value. Source of the event is the facility.\r\n"
            L"Parameters:\r\n"
            L"   1) facility - Facility name\r\n"
            L"   2) day - Day on which the component was found missing (YYYYMMDD, facility-local): first day without a value when found by engine cycle, last recorded day when found by computation on request\r\n"
            L"   3) component - Component name (EIT, EDC_GROSS, EDC_BG, RES_OS, HU, WIN, WIN_FRE, REUSE)\r\n"
            L"   4) reason - Code of diagnostic reported by computation provider for the component (INPUT_REFUSED, BINDING_COUNT_MISMATCH, etc.), or UNSPECIFIED\r\n"
            L"   5) dciCount - Number of DCIs with unusable data\r\n"
            L"   6) details - Description of the reason with list of DCIs with unusable data"));

   CHK_EXEC(CreateEventTemplate(EVENT_KPI_COMPONENT_RESTORED, L"SYS_KPI_COMPONENT_RESTORED",
            EVENT_SEVERITY_NORMAL, EF_LOG, L"a4572999-b9ef-463f-ac1a-379a55718c71",
            L"Component %<component> is no longer missing on day %<day> (days lost: %<lostDays>)",
            L"Generated when KPI component that was missing has a value again for the last completed day of a facility, or its slot is no longer declared in the metering profile. Lost days stay without a value until they are recomputed with usable data. Source of the event is the facility.\r\n"
            L"Parameters:\r\n"
            L"   1) facility - Facility name\r\n"
            L"   2) day - Facility-local day on which the component is not missing (YYYYMMDD)\r\n"
            L"   3) component - Component name (EIT, EDC_GROSS, EDC_BG, RES_OS, HU, WIN, WIN_FRE, REUSE)\r\n"
            L"   4) lostDays - Number of days without a value in this outage (0 if the only one got a value from late data or recomputation)\r\n"
            L"   5) firstLostDay - First day without a value (YYYYMMDD, empty if there are none)\r\n"
            L"   6) lastLostDay - Last day without a value (YYYYMMDD, empty if there are none)"));

   // Rule number is position within chain, so new rules are added after last rule of main chain
   int ruleId = 0;
   DB_RESULT hResult = SQLSelect(L"SELECT count(*),max(rule_id) FROM event_policy WHERE chain_id=0");
   if (hResult == nullptr)
      return false;
   if (DBGetFieldLong(hResult, 0, 0) > 0)
      ruleId = DBGetFieldLong(hResult, 0, 1) + 1;
   DBFreeResult(hResult);

   CHK_EXEC(SQLQueryFormatted(
      L"INSERT INTO event_policy (chain_id,rule_id,rule_guid,flags,comments,alarm_message,alarm_severity,alarm_key,filter_script,alarm_timeout,alarm_timeout_event,incident_delay,incident_ai_depth,alarm_flap_count,alarm_flap_window) "
      L"VALUES (0,%d,'12365b73-c337-497d-a8cd-51b9561c6284',7944,'Generate alarm when KPI component has no value because of metering outage',"
      L"'%%m',5,'KPI_COMPONENT_MISSING_%%i_%%<component>','',0,%d,0,0,0,0)",
      ruleId, EVENT_ALARM_TIMEOUT));
   CHK_EXEC(SQLQueryFormatted(L"INSERT INTO policy_event_list (chain_id,rule_id,event_code) VALUES (0,%d,%d)", ruleId, EVENT_KPI_COMPONENT_MISSING));

   ruleId++;
   CHK_EXEC(SQLQueryFormatted(
      L"INSERT INTO event_policy (chain_id,rule_id,rule_guid,flags,comments,alarm_message,alarm_severity,alarm_key,filter_script,alarm_timeout,alarm_timeout_event,incident_delay,incident_ai_depth,alarm_flap_count,alarm_flap_window) "
      L"VALUES (0,%d,'5d45ff6a-7532-4a44-84be-5bbbbdbdb7e2',7944,'Terminate metering outage alarm when KPI component is not missing anymore',"
      L"'%%m',6,'KPI_COMPONENT_MISSING_%%i_%%<component>','',0,%d,0,0,0,0)",
      ruleId, EVENT_ALARM_TIMEOUT));
   CHK_EXEC(SQLQueryFormatted(L"INSERT INTO policy_event_list (chain_id,rule_id,event_code) VALUES (0,%d,%d)", ruleId, EVENT_KPI_COMPONENT_RESTORED));

   CHK_EXEC(SetMinorSchemaVersion(59));
   return true;
}

/**
 * Upgrade from 71.57 to 71.58
 */
static bool H_UpgradeFromV57()
{
   // Agent self-registration is off by default and is turned off on upgrade (variable is created if it was deleted)
   CHK_EXEC(CreateConfigParam(L"Agent.EnableRegistration", L"0", L"", nullptr, 'B', true, false, false, false));
   CHK_EXEC(SQLQuery(L"UPDATE config SET var_value='0',default_value='0',description='Enable/disable agent self-registration (agents started with option -r). Registration request is accepted without authentication from any host: node is created for address of that host without check by network discovery filter, and server attempts to communicate with it using all configured credentials.' WHERE var_name='Agent.EnableRegistration'"));
   CHK_EXEC(SetMinorSchemaVersion(58));
   return true;
}

/**
 * Upgrade from 71.56 to 71.57
 */
static bool H_UpgradeFromV56()
{
   if (!DBMgrMetaDataReadInt32(L"CorrectFieldNamesV34", 0))
   {
      CHK_EXEC(DBRenameColumn(g_dbHandle, L"kpi_coverage_edges", L"share", L"coverage_share"));
   }
   CHK_EXEC(SQLQuery(L"DELETE FROM metadata WHERE var_name='CorrectFieldNamesV34'"));
   CHK_EXEC(SetMinorSchemaVersion(57));
   return true;
}

/**
 * Upgrade from 71.55 to 71.56
 */
static bool H_UpgradeFromV55()
{
   CHK_EXEC(CreateConfigParam(L"AgentTunnels.CheckSourceAddress", L"0",
         L"Enable/disable check of agent tunnel source address against primary IP address of the node. If enabled and addresses differ, tunnel attached to node by agent certificate is left unbound, and tunnel cannot be bound to that node. Loopback connections and nodes without valid primary IP address are not checked. Enable only if every agent connects from primary IP address of its node (no address translation, no secondary addresses).",
         nullptr, 'B', true, false, false, false));

   CHK_EXEC(CreateEventTemplate(EVENT_TUNNEL_ADDRESS_MISMATCH, L"SYS_TUNNEL_ADDRESS_MISMATCH",
            EVENT_SEVERITY_WARNING, EF_LOG, L"d83f0a66-ac33-401e-89b8-3a89516ebb55",
            L"Agent tunnel source address %<ipAddress> does not match node primary IP address %<nodeIPAddress>",
            L"Generated when agent connects with certificate of the node from address that differs from primary IP address of the node and server configuration variable AgentTunnels.CheckSourceAddress is on. Tunnel is not bound to the node. Usually indicates cloned system with copy of agent certificate, but can also be caused by legitimate change of IP address; in that case primary IP address of the node should be corrected. After that tunnel is bound to the node when agent reconnects, or it can be bound manually.\r\n"
            L"Parameters:\r\n"
            L"   1) tunnelId - Tunnel ID\r\n"
            L"   2) ipAddress - Remote system IP address\r\n"
            L"   3) systemName - Remote system name\r\n"
            L"   4) hostName - Remote system FQDN\r\n"
            L"   5) nodeIPAddress - Primary IP address of the node\r\n"
            L"   6) agentId - Agent ID"));

   CHK_EXEC(SetMinorSchemaVersion(56));
   return true;
}

/**
 * Upgrade from 71.54 to 71.55
 */
static bool H_UpgradeFromV54()
{
   CHK_EXEC(SQLQuery(L"ALTER TABLE kpi_ledger_entries ADD same_zone char(1)"));
   CHK_EXEC(SQLQuery(L"UPDATE kpi_ledger_entries SET same_zone='0'"));
   CHK_EXEC(DBSetNotNullConstraint(g_dbHandle, L"kpi_ledger_entries", L"same_zone"));
   CHK_EXEC(SetMinorSchemaVersion(55));
   return true;
}

/**
 * Upgrade from 71.53 to 71.54
 */
static bool H_UpgradeFromV53()
{
   CHK_EXEC(SQLBatch(
      L"ALTER TABLE sensors ADD bacnet_device_instance integer\n"
      L"UPDATE sensors SET bacnet_device_instance=4194303\n"
      L"<END>"));
   CHK_EXEC(DBSetNotNullConstraint(g_dbHandle, L"sensors", L"bacnet_device_instance"));
   CHK_EXEC(SetMinorSchemaVersion(54));
   return true;
}

/**
 * Upgrade from 71.52 to 71.53
 */
static bool H_UpgradeFromV52()
{
   CHK_EXEC(CreateConfigParam(L"BACnet.ListenPort", L"47808",
         L"Local UDP port for BACnet/IP communication. Standard port 47808 allows reception of I-Am messages that devices send as broadcast; if it is not available, any free port is used. 0 to always use any free port.",
         nullptr, 'I', true, true, false, false));
   CHK_EXEC(CreateConfigParam(L"NetworkDiscovery.ActiveDiscovery.EnableBACnetProbing", L"0",
         L"Enable/disable BACnet probing during active network discovery. If enabled, server will send BACnet Who-Is requests to detect BACnet devices that are not responding to ICMP pings.",
         nullptr, 'B', true, false, false, false));
   CHK_EXEC(CreateConfigParam(L"NetworkDiscovery.DisableProtocolProbe.BACnet", L"0",
         L"Disable probing discovered addresses for BACnet support.",
         nullptr, 'B', true, false, false, false));
   CHK_EXEC(SetMinorSchemaVersion(53));
   return true;
}

/**
 * Upgrade from 71.51 to 71.52
 */
static bool H_UpgradeFromV51()
{
   CHK_EXEC(SQLBatch(
      L"ALTER TABLE nodes ADD bacnet_proxy integer\n"
      L"UPDATE nodes SET bacnet_proxy=0\n"
      L"<END>"));
   CHK_EXEC(DBSetNotNullConstraint(g_dbHandle, L"nodes", L"bacnet_proxy"));
   CHK_EXEC(SetMinorSchemaVersion(52));
   return true;
}

/**
 * Upgrade from 71.50 to 71.51
 */
static bool H_UpgradeFromV50()
{
   CHK_EXEC(SQLBatch(
      L"ALTER TABLE nodes ADD bacnet_port integer\n"
      L"ALTER TABLE nodes ADD bacnet_device_instance integer\n"
      L"UPDATE nodes SET bacnet_port=47808,bacnet_device_instance=4194303\n"
      L"<END>"));
   CHK_EXEC(DBSetNotNullConstraint(g_dbHandle, L"nodes", L"bacnet_port"));
   CHK_EXEC(DBSetNotNullConstraint(g_dbHandle, L"nodes", L"bacnet_device_instance"));

   CHK_EXEC(CreateEventTemplate(EVENT_BACNET_UNREACHABLE, L"SYS_BACNET_UNREACHABLE",
            EVENT_SEVERITY_MAJOR, EF_LOG, L"f3a52d3e-ab65-41e0-a97c-51be72360b8f",
            L"BACnet connectivity failed",
            L"Generated when node is not responding to BACnet requests.\r\n"
            L"Parameters:\r\n"
            L"   No event-specific parameters"));

   CHK_EXEC(CreateEventTemplate(EVENT_BACNET_OK, L"SYS_BACNET_OK",
            EVENT_SEVERITY_NORMAL, EF_LOG, L"a5423839-5fb5-4e99-81d4-b89a7e2d0648",
            L"BACnet connectivity restored",
            L"Generated when BACnet connectivity with the node is restored.\r\n"
            L"Parameters:\r\n"
            L"   No event-specific parameters"));

   CHK_EXEC(SetMinorSchemaVersion(51));
   return true;
}

/**
 * Upgrade from 71.49 to 71.50
 */
static bool H_UpgradeFromV49()
{
   CHK_EXEC(CreateConfigParam(L"Agent.EnableConfigDownload", L"0",
         L"Enable/disable download of agent configuration file from server by agents started with option -M. Configuration is sent without authentication to any host for which filter script of agent configuration returns true.",
         nullptr, 'B', true, false, false, false));

   // Keep configuration download enabled on systems where agent configurations are defined
   DB_RESULT hResult = SQLSelect(L"SELECT count(*) FROM agent_configs");
   if (hResult != nullptr)
   {
      bool configsDefined = (DBGetFieldLong(hResult, 0, 0) > 0);
      DBFreeResult(hResult);
      if (configsDefined)
         CHK_EXEC(SQLQuery(L"UPDATE config SET var_value='1' WHERE var_name='Agent.EnableConfigDownload'"));
   }
   else if (!g_ignoreErrors)
   {
      return false;
   }

   CHK_EXEC(SetMinorSchemaVersion(50));
   return true;
}

/**
 * Upgrade from 71.48 to 71.49
 */
static bool H_UpgradeFromV48()
{
   CHK_EXEC(SQLBatch(
      L"ALTER TABLE images ADD width integer\n"
      L"ALTER TABLE images ADD height integer\n"
      L"ALTER TABLE images ADD content_hash varchar(64)\n"
      L"UPDATE images SET width=0,height=0\n"
      L"<END>"));

   DB_RESULT hResult = SQLSelect(L"SELECT guid,image_data FROM images");
   if (hResult != nullptr)
   {
      DB_STATEMENT hStmt = DBPrepare(g_dbHandle, L"UPDATE images SET width=?,height=?,content_hash=? WHERE guid=?");
      if (hStmt == nullptr)
      {
         DBFreeResult(hResult);
         return false;
      }

      int count = DBGetNumRows(hResult);
      for(int i = 0; i < count; i++)
      {
         size_t size = 0;
         BYTE *data = DBGetFieldBinary(hResult, i, 1, &size);
         if (data == nullptr)
            continue;
         ImageDataAttributes attributes(data, size);
         MemFree(data);

         DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, attributes.width);
         DBBind(hStmt, 2, DB_SQLTYPE_INTEGER, attributes.height);
         DBBind(hStmt, 3, DB_SQLTYPE_VARCHAR, attributes.hash, DB_BIND_STATIC);
         DBBind(hStmt, 4, DB_SQLTYPE_VARCHAR, DBGetFieldGUID(hResult, i, 0));
         if (!SQLExecute(hStmt) && !g_ignoreErrors)
         {
            DBFreeStatement(hStmt);
            DBFreeResult(hResult);
            return false;
         }
      }
      DBFreeStatement(hStmt);
      DBFreeResult(hResult);
   }
   else if (!g_ignoreErrors)
   {
      return false;
   }

   CHK_EXEC(SetMinorSchemaVersion(49));
   return true;
}

/**
 * Upgrade from 71.47 to 71.48
 */
static bool H_UpgradeFromV47()
{
   CHK_EXEC(CreateTable(
      L"CREATE TABLE dci_retention_policies ("
      L"   id integer not null,"
      L"   name varchar(63) not null,"
      L"   description varchar(255) null,"
      L"   retention_time integer not null,"
      L"   hourly_retention integer not null,"
      L"   daily_retention integer not null,"
      L"   PRIMARY KEY(id),"
      L"   UNIQUE(name))"));

   int32_t retentionTime = std::max(DBMgrConfigReadInt32(L"DataCollection.DefaultDCIRetentionTime", 40), 1);
   int32_t hourlyRetention = std::max(DBMgrConfigReadInt32(L"DataCollection.Aggregation.DefaultHourlyRetentionTime", 365), 1);
   int32_t dailyRetention = std::max(DBMgrConfigReadInt32(L"DataCollection.Aggregation.DefaultDailyRetentionTime", 1825), 1);
   CHK_EXEC(SQLQueryFormatted(L"INSERT INTO dci_retention_policies (id,name,description,retention_time,hourly_retention,daily_retention) "
         L"VALUES (1,'default','Built-in retention policy',%d,%d,%d)",
         retentionTime, hourlyRetention, dailyRetention));

   static const wchar_t *batch =
      L"ALTER TABLE items ADD retention_policy_id integer\n"
      L"UPDATE items SET retention_policy_id=1\n"
      L"ALTER TABLE dc_tables ADD retention_policy_id integer\n"
      L"UPDATE dc_tables SET retention_policy_id=1\n"
      L"<END>";
   CHK_EXEC(SQLBatch(batch));
   CHK_EXEC(DBSetNotNullConstraint(g_dbHandle, L"items", L"retention_policy_id"));
   CHK_EXEC(DBSetNotNullConstraint(g_dbHandle, L"dc_tables", L"retention_policy_id"));

   CHK_EXEC(SQLQuery(L"DELETE FROM config WHERE var_name IN ('DataCollection.DefaultDCIRetentionTime','DataCollection.Aggregation.DefaultHourlyRetentionTime','DataCollection.Aggregation.DefaultDailyRetentionTime')"));

   CHK_EXEC(SetMinorSchemaVersion(48));
   return true;
}

/**
 * Upgrade from 71.46 to 71.47
 */
static bool H_UpgradeFromV46()
{
   CHK_EXEC(SQLQuery(L"ALTER TABLE auth_tokens ADD scope varchar(31)"));
   CHK_EXEC(SetMinorSchemaVersion(47));
   return true;
}

/**
 * Upgrade from 71.45 to 71.46
 */
static bool H_UpgradeFromV45()
{
   CHK_EXEC(CreateConfigParam(L"Client.LoginTimeout", L"180",
         L"Time from establishing TCP connection to successful login after which client session is closed. Value of 0 disables this timeout.",
         L"seconds", 'I', true, false, false, false));
   CHK_EXEC(CreateConfigParam(L"Client.MaxUnauthenticatedSessions", L"128",
         L"Maximum number of client sessions that are not logged in. New connections are refused when this number is reached. Value of 0 disables this limit.",
         L"sessions", 'I', true, false, false, false));
   CHK_EXEC(CreateConfigParam(L"Client.MaxUnauthenticatedSessionsPerAddress", L"32",
         L"Maximum number of client sessions from one IP address that are not logged in. New connections from that address are refused when this number is reached. All web console users connect from the address of the web server. Value of 0 disables this limit.",
         L"sessions", 'I', true, false, false, false));
   CHK_EXEC(CreateConfigParam(L"Server.Security.PasswordHash.MaxConcurrentVerifications", L"0",
         L"Maximum number of password verifications for user login that run at the same time. Login that cannot get free slot within 10 seconds is refused. Value of 0 sets limit to number of processors (at least 4).",
         nullptr, 'I', true, false, false, false));
   CHK_EXEC(SetMinorSchemaVersion(46));
   return true;
}

/**
 * Upgrade from 71.44 to 71.45
 */
static bool H_UpgradeFromV44()
{
   CHK_EXEC(SQLBatch(
      L"ALTER TABLE assess_bundles ADD enrichment char(1)\n"
      L"UPDATE assess_bundles SET enrichment='0'\n"
      L"UPDATE assess_bundles SET enrichment='1' WHERE bundle_type='1' AND result='0'\n"
      L"<END>"));

   // Full bundle brought enrichment data if its import report has enrichment records
   DB_RESULT hResult = SQLSelect(L"SELECT id,report FROM assess_bundles WHERE bundle_type='0' AND result='0'");
   if (hResult != nullptr)
   {
      int count = DBGetNumRows(hResult);
      for(int i = 0; i < count; i++)
      {
         char *report = DBGetFieldUTF8(hResult, i, 1, nullptr, 0);
         json_t *json = (report != nullptr) ? json_loads(report, 0, nullptr) : nullptr;
         MemFree(report);
         bool enrichment = (json_object_get_int32(json, "enrichment", 0) > 0);
         json_decref(json);
         if (!enrichment)
            continue;

         wchar_t query[128];
         nx_swprintf(query, 128, L"UPDATE assess_bundles SET enrichment='1' WHERE id=%u", DBGetFieldUInt32(hResult, i, 0));
         if (!SQLQuery(query) && !g_ignoreErrors)
         {
            DBFreeResult(hResult);
            return false;
         }
      }
      DBFreeResult(hResult);
   }
   else if (!g_ignoreErrors)
   {
      return false;
   }

   CHK_EXEC(DBSetNotNullConstraint(g_dbHandle, L"assess_bundles", L"enrichment"));
   CHK_EXEC(SetMinorSchemaVersion(45));
   return true;
}

/**
 * Upgrade from 71.43 to 71.44
 */
static bool H_UpgradeFromV43()
{
   CHK_EXEC(CreateConfigParam(L"AI.Chat.GenerateTitles", L"1",
         L"Enable/disable generation of titles for saved AI assistant chats by LLM (provider for \"fast\" slot or default provider). Until title is generated, or if generation is disabled or fails, beginning of first prompt is used as title.",
         nullptr, 'B', true, false, false, false));
   CHK_EXEC(SetMinorSchemaVersion(44));
   return true;
}

/**
 * Upgrade from 71.42 to 71.43
 */
static bool H_UpgradeFromV42()
{
   CHK_EXEC(CreateTable(
      L"CREATE TABLE ai_chats ("
      L"   id integer not null,"
      L"   user_id integer not null,"
      L"   title varchar(255) null,"
      L"   pinned char(1) not null,"
      L"   flags integer not null,"
      L"   incident_id integer not null,"
      L"   loaded_skills $SQL:TEXT null,"
      L"   system_additions $SQL:TEXT null,"
      L"   creation_time integer not null,"
      L"   last_update_time integer not null,"
      L"   context_tokens $SQL:INT64 not null,"
      L"   context_window integer not null,"
      L"   PRIMARY KEY(id))"));
   CHK_EXEC(SQLQuery(L"CREATE INDEX idx_ai_chats_user ON ai_chats(user_id)"));

   CHK_EXEC(CreateTable(
      L"CREATE TABLE ai_chat_messages ("
      L"   chat_id integer not null,"
      L"   message_index integer not null,"
      L"   message_time integer not null,"
      L"   message_kind char(1) not null,"
      L"   content $SQL:TEXT not null,"
      L"   PRIMARY KEY(chat_id,message_index))"));

   CHK_EXEC(CreateConfigParam(L"AI.Chat.RetentionTime", L"90",
      L"Retention time in days for saved AI assistant chats. Chats that were not used for longer time are deleted by housekeeping process, except pinned chats. Set to 0 to keep chats forever.",
      L"days", 'I', true, false, false, false));

   CHK_EXEC(SetMinorSchemaVersion(43));
   return true;
}

/**
 * Upgrade from 71.41 to 71.42
 */
static bool H_UpgradeFromV41()
{
   CHK_EXEC(CreateTable(
      L"CREATE TABLE kpi_ledger_entries ("
      L"   id integer not null,"
      L"   facility_id integer not null,"
      L"   kind char(1) not null,"
      L"   energy_type char(1) not null,"
      L"   quantity $SQL:DOUBLE not null,"
      L"   period_from integer not null,"
      L"   period_to integer not null,"
      L"   asset_commissioned integer not null,"
      L"   production_from integer not null,"
      L"   production_to integer not null,"
      L"   external_ref varchar(127) null,"
      L"   justification varchar(1023) not null,"
      L"   created_by integer not null,"
      L"   created_at $SQL:INT64 not null,"
      L"   superseded_by integer not null,"
      L"   PRIMARY KEY(id))"));

   CHK_EXEC(CreateTable(
      L"CREATE TABLE kpi_annual_snapshots ("
      L"   id integer not null,"
      L"   facility_id integer not null,"
      L"   reporting_year integer not null,"
      L"   version integer not null,"
      L"   supersedes integer not null,"
      L"   set_id varchar(31) not null,"
      L"   set_version varchar(31) not null,"
      L"   frozen_at $SQL:INT64 not null,"
      L"   frozen_by integer not null,"
      L"   reason varchar(1023) null,"
      L"   content $SQL:TEXT not null,"
      L"   PRIMARY KEY(id),"
      L"   UNIQUE(facility_id,reporting_year,version))"));

   CHK_EXEC(CreateEventTemplate(EVENT_KPI_SNAPSHOT_FROZEN, L"SYS_KPI_SNAPSHOT_FROZEN",
            EVENT_SEVERITY_NORMAL, EF_LOG, L"aa90d938-dc80-45d8-bfbb-9c981582ca29",
            L"Annual snapshot of reporting year %<year> is frozen",
            L"Generated when annual snapshot of a reporting year is frozen for the first time (version 1), automatically after all days of the year are settled or on request. Source of the event is the facility.\r\n"
            L"Parameters:\r\n"
            L"   1) facility - Facility name\r\n"
            L"   2) year - Reporting year\r\n"
            L"   3) version - Snapshot version (always 1)\r\n"
            L"   4) snapshotId - Snapshot ID"));

   CHK_EXEC(CreateEventTemplate(EVENT_KPI_SNAPSHOT_SUPERSEDED, L"SYS_KPI_SNAPSHOT_SUPERSEDED",
            EVENT_SEVERITY_NORMAL, EF_LOG, L"ef123f36-61e2-48ff-b355-b51fd03b58f3",
            L"Annual snapshot of reporting year %<year> is superseded by version %<version> (%<reason>)",
            L"Generated when new version of annual snapshot is frozen for a reporting year that already has a snapshot. Previous version is kept. Source of the event is the facility.\r\n"
            L"Parameters:\r\n"
            L"   1) facility - Facility name\r\n"
            L"   2) year - Reporting year\r\n"
            L"   3) version - Version of new snapshot\r\n"
            L"   4) snapshotId - ID of new snapshot\r\n"
            L"   5) supersededSnapshotId - ID of superseded snapshot\r\n"
            L"   6) reason - Reason given for new version"));

   CHK_EXEC(SetMinorSchemaVersion(42));
   return true;
}

/**
 * Upgrade from 71.40 to 71.41
 */
static bool H_UpgradeFromV40()
{
   CHK_EXEC(SQLBatch(
      L"ALTER TABLE assess_findings ADD reported char(1)\n"
      L"UPDATE assess_findings SET reported='0'\n"
      L"<END>"));
   CHK_EXEC(DBSetNotNullConstraint(g_dbHandle, L"assess_findings", L"reported"));

   CHK_EXEC(CreateConfigParam(L"Assessment.Events.ExposureSeverityThreshold", L"3",
         L"Minimal severity of vulnerability (derived from CVSS score) for generating individual events on exposure of an object to it (SYS_VULN_EXPOSURE_OPENED and SYS_VULN_EXPOSURE_RESOLVED). Exposure to known exploited vulnerability is reported at any severity.",
         nullptr, 'C', true, false, false, false));
   CHK_EXEC(SQLBatch(
      L"INSERT INTO config_values (var_name,var_value,var_description) VALUES ('Assessment.Events.ExposureSeverityThreshold','0','Normal (any CVSS score)')\n"
      L"INSERT INTO config_values (var_name,var_value,var_description) VALUES ('Assessment.Events.ExposureSeverityThreshold','1','Warning (CVSS score 0.1 or higher)')\n"
      L"INSERT INTO config_values (var_name,var_value,var_description) VALUES ('Assessment.Events.ExposureSeverityThreshold','2','Minor (CVSS score 4.0 or higher, or no score)')\n"
      L"INSERT INTO config_values (var_name,var_value,var_description) VALUES ('Assessment.Events.ExposureSeverityThreshold','3','Major (CVSS score 7.0 or higher)')\n"
      L"INSERT INTO config_values (var_name,var_value,var_description) VALUES ('Assessment.Events.ExposureSeverityThreshold','4','Critical (CVSS score 9.0 or higher)')\n"
      L"INSERT INTO config_values (var_name,var_value,var_description) VALUES ('Assessment.Events.ExposureSeverityThreshold','5','Known exploited vulnerabilities only')\n"
      L"<END>"));

   CHK_EXEC(CreateEventTemplate(EVENT_VULN_EXPOSURE_OPENED, L"SYS_VULN_EXPOSURE_OPENED",
            EVENT_SEVERITY_WARNING, EF_LOG, L"6c2c1180-2b97-4478-bf02-1a4bc8a0db0c",
            L"Exposure to vulnerability %<vulnId> detected (severity %<severity>)",
            L"Generated when object becomes exposed to a vulnerability: its firmware is affected according to vulnerability record and no advisory rule tells that vulnerability does not apply. Generated once for vulnerability record, also when several of its affects entries apply to the object. Only for vulnerabilities that are listed as known exploited or have severity at or above configured threshold, and only when confidence is probable or better. Not generated for suppressed findings, on first evaluation of the object, and on first evaluation against advisories for platforms of its firmware.\r\n"
            L"Parameters:\r\n"
            L"   1) vulnId - Vulnerability record ID\r\n"
            L"   2) vulnTitle - Title of vulnerability record (can be empty)\r\n"
            L"   3) severity - Severity derived from CVSS score (normal, warning, minor, major, critical)\r\n"
            L"   4) cvssScore - CVSS score (empty if vulnerability record has none)\r\n"
            L"   5) knownExploited - true if vulnerability is listed as known exploited, otherwise false\r\n"
            L"   6) confidence - Confidence that vulnerability record applies to the object (exact, probable)\r\n"
            L"   7) priority - Priority of the finding (0 to 1000)\r\n"
            L"   8) findingId - Finding ID (of most urgent finding if several affects entries apply)"));

   CHK_EXEC(CreateEventTemplate(EVENT_VULN_EXPOSURE_RESOLVED, L"SYS_VULN_EXPOSURE_RESOLVED",
            EVENT_SEVERITY_NORMAL, EF_LOG, L"838d21b3-eebc-49d1-87ef-9dca60f5277a",
            L"Exposure to vulnerability %<vulnId> is resolved",
            L"Generated when exposure that counted as open is over: firmware of the object is no longer affected, advisory rule tells that vulnerability does not apply or it cannot be told anymore if it does, finding was suppressed, vulnerability record was removed, or exposure no longer qualifies for individual events (vulnerability is no longer listed as known exploited; severity, confidence or configured threshold was changed). Exposure recorded without event, on first evaluation of the object or first evaluation against advisories for platforms of its firmware, counts as open as well.\r\n"
            L"Parameters:\r\n"
            L"   1) vulnId - Vulnerability record ID\r\n"
            L"   2) vulnTitle - Title of vulnerability record (can be empty)\r\n"
            L"   3) severity - Severity derived from CVSS score (normal, warning, minor, major, critical)\r\n"
            L"   4) cvssScore - CVSS score (empty if vulnerability record has none)\r\n"
            L"   5) knownExploited - true if vulnerability is listed as known exploited, otherwise false"));

   CHK_EXEC(SQLQuery(
            L"UPDATE event_cfg SET message='Assessment completed (policies: %<violations> violations, %<notAssessable> not assessable; vulnerabilities: %<exposures> exposures, %<possibleExposures> possible exposures)',"
            L"description='Generated after evaluation of compliance policies and vulnerability advisories when effective state of findings was changed and changes were not reported by individual events: on first evaluation of the object, on first evaluation against advisories for platforms of its firmware, for changes that do not open or resolve a violation or an exposure, for policies with severity below configured threshold, and for vulnerabilities that do not qualify for individual events. After change of a policy or its assignments single event with the server as source is generated for all objects, with policy ID set and counts covering findings of that policy. After change of advisories or advisory rules single event with the server as source is generated for all objects evaluated because of that change, with counts covering all findings of those objects.\r\n"
            L"Parameters:\r\n"
            L"   1) policyId - Policy ID if event is for single policy on all objects, otherwise empty\r\n"
            L"   2) findings - Number of policy findings\r\n"
            L"   3) compliant - Number of compliant policy findings\r\n"
            L"   4) violations - Number of policy violations\r\n"
            L"   5) notAssessable - Number of policy findings that cannot be assessed\r\n"
            L"   6) suppressed - Number of suppressed policy findings\r\n"
            L"   7) violationsNormal - Number of violations with severity normal\r\n"
            L"   8) violationsWarning - Number of violations with severity warning\r\n"
            L"   9) violationsMinor - Number of violations with severity minor\r\n"
            L"   10) violationsMajor - Number of violations with severity major\r\n"
            L"   11) violationsCritical - Number of violations with severity critical\r\n"
            L"   12) exposures - Number of exposures to vulnerabilities (affects entries of vulnerability records that apply)\r\n"
            L"   13) possibleExposures - Number of possible exposures (it cannot be told if vulnerability applies)\r\n"
            L"   14) notExposed - Number of vulnerabilities in firmware that do not apply according to advisory rules\r\n"
            L"   15) suppressedExposures - Number of suppressed advisory findings\r\n"
            L"   16) exposuresNormal - Number of exposures with severity normal\r\n"
            L"   17) exposuresWarning - Number of exposures with severity warning\r\n"
            L"   18) exposuresMinor - Number of exposures with severity minor\r\n"
            L"   19) exposuresMajor - Number of exposures with severity major\r\n"
            L"   20) exposuresCritical - Number of exposures with severity critical\r\n"
            L"   21) scope - What the counts cover: object (findings of source object), policy (findings of single policy on all objects), advisories (findings of objects evaluated after change of advisories or advisory rules)' WHERE guid='94338471-0fbd-4265-8dd0-16731aba1fc0'"));

   // Rule number is position within chain, so new rules are added after last rule of main chain
   int ruleId = 0;
   DB_RESULT hResult = SQLSelect(L"SELECT count(*),max(rule_id) FROM event_policy WHERE chain_id=0");
   if (hResult == nullptr)
      return false;
   if (DBGetFieldLong(hResult, 0, 0) > 0)
      ruleId = DBGetFieldLong(hResult, 0, 1) + 1;
   DBFreeResult(hResult);

   CHK_EXEC(SQLQueryFormatted(
      L"INSERT INTO event_policy (chain_id,rule_id,rule_guid,flags,comments,alarm_message,alarm_severity,alarm_key,filter_script,alarm_timeout,alarm_timeout_event,incident_delay,incident_ai_depth,alarm_flap_count,alarm_flap_window) "
      L"VALUES (0,%d,'3d519658-c94d-4f85-a3fc-7d383afa0ad8',7944,'Generate alarm when exposure to vulnerability is detected',"
      L"'%%m',5,'VULN_%%i_%%<vulnId>','',0,%d,0,0,0,0)",
      ruleId, EVENT_ALARM_TIMEOUT));
   CHK_EXEC(SQLQueryFormatted(L"INSERT INTO policy_event_list (chain_id,rule_id,event_code) VALUES (0,%d,%d)", ruleId, EVENT_VULN_EXPOSURE_OPENED));

   ruleId++;
   CHK_EXEC(SQLQueryFormatted(
      L"INSERT INTO event_policy (chain_id,rule_id,rule_guid,flags,comments,alarm_message,alarm_severity,alarm_key,filter_script,alarm_timeout,alarm_timeout_event,incident_delay,incident_ai_depth,alarm_flap_count,alarm_flap_window) "
      L"VALUES (0,%d,'6ff2f62e-649f-4b51-aacd-aabea3c2684b',7944,'Terminate vulnerability exposure alarm when exposure is resolved',"
      L"'%%m',6,'VULN_%%i_%%<vulnId>','',0,%d,0,0,0,0)",
      ruleId, EVENT_ALARM_TIMEOUT));
   CHK_EXEC(SQLQueryFormatted(L"INSERT INTO policy_event_list (chain_id,rule_id,event_code) VALUES (0,%d,%d)", ruleId, EVENT_VULN_EXPOSURE_RESOLVED));

   CHK_EXEC(SetMinorSchemaVersion(41));
   return true;
}

/**
 * Upgrade from 71.39 to 71.40
 */
static bool H_UpgradeFromV39()
{
   CHK_EXEC(CreateTable(
      L"CREATE TABLE kpi_daily_records ("
      L"   facility_id integer not null,"
      L"   record_day integer not null,"
      L"   component integer not null,"
      L"   value $SQL:DOUBLE null,"
      L"   quality integer not null,"
      L"   lower_bound $SQL:DOUBLE null,"
      L"   upper_bound $SQL:DOUBLE null,"
      L"   completeness $SQL:DOUBLE not null,"
      L"   method_id integer not null,"
      L"   state char(1) not null,"
      L"   basis integer null,"
      L"   basis_shares varchar(63) null,"
      L"   input_digest varchar(64) not null,"
      L"   computed_at $SQL:INT64 not null,"
      L"   PRIMARY KEY(facility_id,record_day,component))"));

   CHK_EXEC(CreateTable(
      L"CREATE TABLE kpi_daily_diagnostics ("
      L"   facility_id integer not null,"
      L"   record_day integer not null,"
      L"   seq integer not null,"
      L"   component integer not null,"
      L"   dci_id integer not null,"
      L"   code integer not null,"
      L"   time_from $SQL:INT64 not null,"
      L"   time_to $SQL:INT64 not null,"
      L"   detail $SQL:DOUBLE null,"
      L"   PRIMARY KEY(facility_id,record_day,seq))"));

   CHK_EXEC(CreateTable(
      L"CREATE TABLE kpi_definition_sets ("
      L"   set_id varchar(31) not null,"
      L"   version varchar(31) not null,"
      L"   display_name varchar(255) not null,"
      L"   parameters varchar(1000) not null,"
      L"   registered_at $SQL:INT64 not null,"
      L"   PRIMARY KEY(set_id,version))"));

   CHK_EXEC(CreateEventTemplate(EVENT_KPI_NONDETERMINISTIC_METHOD, L"SYS_KPI_NONDETERMINISTIC_METHOD",
            EVENT_SEVERITY_MAJOR, EF_LOG, L"a0bc3667-de7c-4cf6-b487-91b96e4cc6a4",
            L"Computation method %<method> gave different result for component %<component> on day %<day> from the same input",
            L"Generated when recomputation of a daily record from the same input by the same version of computation method gives different result. Stored record is kept.\r\n"
            L"Parameters:\r\n"
            L"   1) facility - Facility name\r\n"
            L"   2) day - Facility-local day (YYYYMMDD)\r\n"
            L"   3) method - Computation method ID and version\r\n"
            L"   4) component - First component that differs"));

   CHK_EXEC(CreateEventTemplate(EVENT_KPI_SUBSET_VIOLATION, L"SYS_KPI_SUBSET_VIOLATION",
            EVENT_SEVERITY_WARNING, EF_LOG, L"7e56c48c-9e35-4b52-bbd8-7a25741a8c6d",
            L"Component %<subsetComponent> (%<subsetValue>) exceeds %<parentComponent> (%<parentValue>) on day %<day>",
            L"Generated when computed daily value of a component that is a subset of another component exceeds value of that component. Values are stored as computed.\r\n"
            L"Parameters:\r\n"
            L"   1) facility - Facility name\r\n"
            L"   2) day - Facility-local day (YYYYMMDD)\r\n"
            L"   3) subsetComponent - Subset component\r\n"
            L"   4) parentComponent - Component the subset belongs to\r\n"
            L"   5) subsetValue - Value of subset component\r\n"
            L"   6) parentValue - Value of parent component"));

   CHK_EXEC(SetMinorSchemaVersion(40));
   return true;
}

/**
 * Upgrade from 71.38 to 71.39
 */
static bool H_UpgradeFromV38()
{
   CHK_EXEC(CreateTable(
      L"CREATE TABLE vuln_enrichment ("
      L"   id varchar(127) not null,"
      L"   kev char(1) not null,"
      L"   kev_added integer not null,"
      L"   kev_due integer not null,"
      L"   kev_ransomware char(1) not null,"
      L"   epss_score integer not null,"
      L"   epss_percentile integer not null,"
      L"   epss_date integer not null,"
      L"   PRIMARY KEY(id))"));

   CHK_EXEC(SQLQuery(L"UPDATE config SET description='Maximum share of vulnerability records or enrichment records that can be left out as invalid when assessment bundle is imported. Bundle with larger share of invalid records is rejected.' WHERE var_name='Assessment.Import.MaxSkippedRecords'"));

   CHK_EXEC(SetMinorSchemaVersion(39));
   return true;
}

/**
 * Upgrade from 71.37 to 71.38
 */
static bool H_UpgradeFromV37()
{
   CHK_EXEC(CreateTable(
      L"CREATE TABLE vuln_rules ("
      L"   rule_id varchar(127) not null,"
      L"   origin char(1) not null,"
      L"   rev integer not null,"
      L"   record_id varchar(127) not null,"
      L"   aid varchar(127) not null,"
      L"   enabled char(1) not null,"
      L"   definition $SQL:TEXT not null,"
      L"   PRIMARY KEY(rule_id,origin))"));

   CHK_EXEC(SetMinorSchemaVersion(38));
   return true;
}

/**
 * Upgrade from 71.36 to 71.37
 */
static bool H_UpgradeFromV36()
{
   static const wchar_t *batch =
      L"ALTER TABLE assess_findings ADD confidence char(1)\n"
      L"ALTER TABLE assess_findings ADD priority integer\n"
      L"UPDATE assess_findings SET confidence='0',priority=0\n"
      L"UPDATE assess_findings SET priority=severity*125 WHERE result='1'\n"
      L"UPDATE assess_findings SET priority=severity*62 WHERE result='2'\n"
      L"ALTER TABLE assess_object_state ADD advisories_hash varchar(64)\n"
      L"<END>";
   CHK_EXEC(SQLBatch(batch));
   CHK_EXEC(DBSetNotNullConstraint(g_dbHandle, L"assess_findings", L"confidence"));
   CHK_EXEC(DBSetNotNullConstraint(g_dbHandle, L"assess_findings", L"priority"));

   CHK_EXEC(SetMinorSchemaVersion(37));
   return true;
}

/**
 * Upgrade from 71.35 to 71.36
 */
static bool H_UpgradeFromV35()
{
   CHK_EXEC(CreateTable(
      L"CREATE TABLE assess_bundles ("
      L"   id integer not null,"
      L"   bundle_type char(1) not null,"
      L"   publisher varchar(63) not null,"
      L"   pack_id varchar(127) null,"
      L"   bundle_sequence $SQL:INT64 not null,"
      L"   key_id varchar(32) not null,"
      L"   creation_time integer not null,"
      L"   import_time integer not null,"
      L"   user_id integer not null,"
      L"   forced char(1) not null,"
      L"   result char(1) not null,"
      L"   record_count integer not null,"
      L"   skipped_count integer not null,"
      L"   report $SQL:TEXT null,"
      L"   PRIMARY KEY(id))"));

   CHK_EXEC(CreateTable(
      L"CREATE TABLE vuln_vendors ("
      L"   id varchar(63) not null,"
      L"   name varchar(255) not null,"
      L"   definition $SQL:TEXT not null,"
      L"   PRIMARY KEY(id))"));

   CHK_EXEC(CreateTable(
      L"CREATE TABLE vuln_platforms ("
      L"   id varchar(63) not null,"
      L"   vendor varchar(63) null,"
      L"   name varchar(127) null,"
      L"   version_scheme varchar(31) not null,"
      L"   config_dialect varchar(31) null,"
      L"   definition $SQL:TEXT not null,"
      L"   PRIMARY KEY(id))"));

   CHK_EXEC(CreateTable(
      L"CREATE TABLE vuln_records ("
      L"   id varchar(127) not null,"
      L"   rev integer not null,"
      L"   title varchar(255) null,"
      L"   published integer not null,"
      L"   modified integer not null,"
      L"   cvss_score integer not null,"
      L"   cvss_vector varchar(127) null,"
      L"   withdrawn char(1) not null,"
      L"   definition $SQL:TEXT not null,"
      L"   PRIMARY KEY(id))"));

   CHK_EXEC(CreateTable(
      L"CREATE TABLE vuln_affects ("
      L"   record_id varchar(127) not null,"
      L"   aid varchar(127) not null,"
      L"   platform varchar(63) not null,"
      L"   status char(1) not null,"
      L"   quality char(1) not null,"
      L"   conditional char(1) not null,"
      L"   PRIMARY KEY(record_id,aid))"));
   CHK_EXEC(SQLQuery(L"CREATE INDEX idx_vuln_affects_platform ON vuln_affects(platform)"));

   CHK_EXEC(CreateConfigParam(L"Assessment.Import.MaxSkippedRecords", L"1",
         L"Maximum share of vulnerability records that can be left out as invalid when advisory bundle is imported. Bundle with larger share of invalid records is rejected.",
         L"%", 'I', true, false, false, false));

   CHK_EXEC(SetMinorSchemaVersion(36));
   return true;
}

/**
 * Upgrade from 71.34 to 71.35
 */
static bool H_UpgradeFromV34()
{
   CHK_EXEC(CreateTable(
      L"CREATE TABLE assess_trusted_keys ("
      L"   key_id varchar(32) not null,"
      L"   public_key varchar(44) not null,"
      L"   publisher varchar(63) not null,"
      L"   enabled char(1) not null,"
      L"   created_by integer not null,"
      L"   creation_time integer not null,"
      L"   PRIMARY KEY(key_id))"));

   CHK_EXEC(SetMinorSchemaVersion(35));
   return true;
}

/**
 * Upgrade from 71.33 to 71.34
 */
static bool H_UpgradeFromV33()
{
   CHK_EXEC(CreateTable(
      L"CREATE TABLE kpi_metering_profiles ("
      L"   facility_id integer not null,"
      L"   slot_tag varchar(63) not null,"
      L"   state integer not null,"
      L"   expected_bindings integer not null,"
      L"   summing_class integer not null,"
      L"   summing_domain_type integer not null,"
      L"   comments varchar(255) null,"
      L"   PRIMARY KEY(facility_id,slot_tag))"));

   CHK_EXEC(CreateTable(
      L"CREATE TABLE kpi_coverage_edges ("
      L"   facility_id integer not null,"
      L"   dci_id integer not null,"
      L"   covered_object_id integer not null,"
      L"   coverage_share $SQL:DOUBLE not null,"
      L"   PRIMARY KEY(facility_id,dci_id,covered_object_id))"));

   // Indicator that column name is correct ("coverage_share" instead of "share", which is reserved word in Oracle)
   CHK_EXEC(DBMgrMetaDataWriteInt32(L"CorrectFieldNamesV34", 1));

   CHK_EXEC(CreateTable(
      L"CREATE TABLE kpi_facility_declarations ("
      L"   facility_id integer not null,"
      L"   decl_key varchar(31) not null,"
      L"   effective_from integer not null,"
      L"   decl_value varchar(255) not null,"
      L"   created_at $SQL:INT64 not null,"
      L"   created_by integer not null,"
      L"   PRIMARY KEY(facility_id,decl_key,effective_from))"));

   CHK_EXEC(CreateTable(
      L"CREATE TABLE kpi_proxy_declarations ("
      L"   id integer not null,"
      L"   facility_id integer not null,"
      L"   slot_tag varchar(63) not null,"
      L"   kind char(1) not null,"
      L"   daily_quantity $SQL:DOUBLE not null,"
      L"   valid_from integer not null,"
      L"   valid_to integer not null,"
      L"   justification varchar(1023) not null,"
      L"   created_by integer not null,"
      L"   created_at $SQL:INT64 not null,"
      L"   superseded_by integer not null,"
      L"   PRIMARY KEY(id))"));

   CHK_EXEC(SetMinorSchemaVersion(34));
   return true;
}

/**
 * Upgrade from 71.32 to 71.33
 */
static bool H_UpgradeFromV32()
{
   CHK_EXEC(SQLQuery(L"ALTER TABLE power_domains ADD source_kind integer"));
   CHK_EXEC(SQLQuery(L"UPDATE power_domains SET source_kind=0"));
   CHK_EXEC(DBSetNotNullConstraint(g_dbHandle, L"power_domains", L"source_kind"));
   CHK_EXEC(SetMinorSchemaVersion(33));
   return true;
}

/**
 * Upgrade from 71.31 to 71.32
 */
static bool H_UpgradeFromV31()
{
   CHK_EXEC(SQLQuery(L"UPDATE config SET description='Enable/disable the use of fully qualified domain names in node names set by configuration poll (name resolution and synchronization with DNS or SNMP system name). If disabled, domain part is removed.' WHERE var_name='NetworkDiscovery.UseFQDNForNodeNames'"));
   CHK_EXEC(SQLQuery(L"UPDATE config SET description='Resolve node name if current node name is an IP address. Sources are tried in order: DNS (primary IP address, then interface addresses), agent host name, SNMP system name.' WHERE var_name='Objects.Nodes.ResolveNames'"));
   CHK_EXEC(SQLQuery(L"UPDATE config SET description='Log warning when OTLP resource cannot be matched to any node. Each unmatched resource is reported at most once within match cache TTL (OTLP.MatchCacheTTL).' WHERE var_name='OTLP.LogUnmatchedResources'"));
   CHK_EXEC(SQLQuery(L"UPDATE config SET description='TTL in seconds for OTLP resource-to-node match cache. Applies to both successful and failed matches.' WHERE var_name='OTLP.MatchCacheTTL'"));
   CHK_EXEC(SQLQuery(L"UPDATE event_cfg SET "
      L"description='Generated when interface object deleted from the database.\r\n"
      L"Please note that source of event is node, not an interface itself.\r\n"
      L"Parameters:\r\n"
      L"   1) interfaceIndex - Interface index\r\n"
      L"   2) interfaceName - Interface name\r\n"
      L"   3) interfaceIpAddress - Interface IP address\r\n"
      L"   4) interfaceMask - Interface netmask'"
      L" WHERE event_code=16"));   // SYS_IF_DELETED
   CHK_EXEC(SetMinorSchemaVersion(32));
   return true;
}

/**
 * Upgrade from 71.30 to 71.31
 */
static bool H_UpgradeFromV30()
{
   CHK_EXEC(SQLQuery(L"UPDATE config SET need_server_restart=0 WHERE var_name IN ('AgentTunnels.Certificates.ReissueInterval','AgentTunnels.Certificates.ValidityPeriod','Alarms.EnableTimedAck')"));
   CHK_EXEC(SQLQuery(L"UPDATE config SET description='Enable/disable processing of SNMP traps, syslog messages, Windows events and OpenTelemetry log records received from unmanaged nodes.' WHERE var_name='SNMP.Traps.ProcessUnmanagedNodes'"));
   CHK_EXEC(CreateConfigParam(L"ThreadPool.Client.BaseSize", L"16", L"Base size for client session thread pool.", nullptr, 'I', true, true, false, false));
   CHK_EXEC(CreateConfigParam(L"ThreadPool.Client.MaxSize", L"2048", L"Maximum size for client session thread pool.", nullptr, 'I', true, true, false, false));
   CHK_EXEC(SetMinorSchemaVersion(31));
   return true;
}

/**
 * Upgrade from 71.29 to 71.30
 */
static bool H_UpgradeFromV29()
{
   CHK_EXEC(SQLQuery(L"DELETE FROM config WHERE var_name='Agent.DefaultEncryptionPolicy'"));
   CHK_EXEC(SQLQuery(L"DELETE FROM config_values WHERE var_name='Agent.DefaultEncryptionPolicy'"));
   CHK_EXEC(SetMinorSchemaVersion(30));
   return true;
}

/**
 * Upgrade from 71.28 to 71.29
 */
static bool H_UpgradeFromV28()
{
   // Rule number is position within chain, so new rules are added after last rule of main chain
   int ruleId = 0;
   DB_RESULT hResult = SQLSelect(L"SELECT count(*),max(rule_id) FROM event_policy WHERE chain_id=0");
   if (hResult == nullptr)
      return false;
   if (DBGetFieldLong(hResult, 0, 0) > 0)
      ruleId = DBGetFieldLong(hResult, 0, 1) + 1;
   DBFreeResult(hResult);

   CHK_EXEC(SQLQueryFormatted(
      L"INSERT INTO event_policy (chain_id,rule_id,rule_guid,flags,comments,alarm_message,alarm_severity,alarm_key,filter_script,alarm_timeout,alarm_timeout_event,incident_delay,incident_ai_depth,alarm_flap_count,alarm_flap_window) "
      L"VALUES (0,%d,'be13a6e3-b0bb-430e-89fa-bdfa09f34a82',7944,'Generate alarm when compliance policy is violated',"
      L"'%%m',5,'POLICY_VIOLATION_%%i_%%<componentIndex>_%%<policyId>','',0,%d,0,0,0,0)",
      ruleId, EVENT_ALARM_TIMEOUT));
   CHK_EXEC(SQLQueryFormatted(L"INSERT INTO policy_event_list (chain_id,rule_id,event_code) VALUES (0,%d,%d)", ruleId, EVENT_POLICY_VIOLATION_OPENED));

   ruleId++;
   CHK_EXEC(SQLQueryFormatted(
      L"INSERT INTO event_policy (chain_id,rule_id,rule_guid,flags,comments,alarm_message,alarm_severity,alarm_key,filter_script,alarm_timeout,alarm_timeout_event,incident_delay,incident_ai_depth,alarm_flap_count,alarm_flap_window) "
      L"VALUES (0,%d,'4b44357d-fa78-4b7b-8691-7acb35bda1ee',7944,'Terminate compliance policy violation alarm when violation is resolved',"
      L"'%%m',6,'POLICY_VIOLATION_%%i_%%<componentIndex>_%%<policyId>','',0,%d,0,0,0,0)",
      ruleId, EVENT_ALARM_TIMEOUT));
   CHK_EXEC(SQLQueryFormatted(L"INSERT INTO policy_event_list (chain_id,rule_id,event_code) VALUES (0,%d,%d)", ruleId, EVENT_POLICY_VIOLATION_RESOLVED));

   CHK_EXEC(SetMinorSchemaVersion(29));
   return true;
}

/**
 * Upgrade from 71.27 to 71.28
 */
static bool H_UpgradeFromV27()
{
   CHK_EXEC(CreateTable(
      L"CREATE TABLE link_layer_observations ("
      L"   node_id integer not null,"
      L"   sequence_number integer not null,"
      L"   source integer not null,"
      L"   protocol integer not null,"
      L"   is_pt_to_pt char(1) not null,"
      L"   local_port integer not null,"
      L"   local_port_name varchar(255) null,"
      L"   chassis_id_subtype integer not null,"
      L"   chassis_id varchar(344) null,"
      L"   port_id_subtype integer not null,"
      L"   port_id varchar(344) null,"
      L"   remote_port_number integer not null,"
      L"   remote_port_name varchar(255) null,"
      L"   remote_system_name varchar(255) null,"
      L"   remote_system_description $SQL:TEXT null,"
      L"   remote_ip_address varchar(48) null,"
      L"   remote_mac_address varchar(16) null,"
      L"   local_if_index integer not null,"
      L"   remote_object_id integer not null,"
      L"   remote_if_index integer not null,"
      L"   PRIMARY KEY(node_id,sequence_number))"));

   CHK_EXEC(CreateTable(
      L"CREATE TABLE link_layer_neighbors ("
      L"   node_id integer not null,"
      L"   local_if_index integer not null,"
      L"   remote_object_id integer not null,"
      L"   remote_if_index integer not null,"
      L"   protocol integer not null,"
      L"   is_pt_to_pt char(1) not null,"
      L"   is_cached char(1) not null,"
      L"   PRIMARY KEY(node_id,local_if_index))"));

   CHK_EXEC(SetMinorSchemaVersion(28));
   return true;
}

/**
 * Upgrade from 71.26 to 71.27
 */
static bool H_UpgradeFromV26()
{
   CHK_EXEC(CreateConfigParam(L"PackageDeployment.InstallationTimeout", L"600",
         L"Maximum execution time in seconds for package installer on agent. If installer does not complete within this time, installation is considered as failed. Agents that do not support configurable timeout stop waiting for installer after 600 seconds.",
         L"seconds", 'I', true, false, false, false));
   CHK_EXEC(SetMinorSchemaVersion(27));
   return true;
}

/**
 * Upgrade from 71.25 to 71.26
 */
static bool H_UpgradeFromV25()
{
   CHK_EXEC(CreateConfigParam(L"AgentTunnels.Certificates.IdentityAttributes", L"0",
         L"Agent identity attributes embedded into agent certificates issued by server. If certificate presented by agent contains identity attributes, they are validated against data provided by agent on tunnel setup, and on mismatch tunnel is not bound to the node.",
         nullptr, 'C', true, false, false, false));
   CHK_EXEC(SQLBatch(
      L"INSERT INTO config_values (var_name,var_value,var_description) VALUES ('AgentTunnels.Certificates.IdentityAttributes','0','None')\n"
      L"INSERT INTO config_values (var_name,var_value,var_description) VALUES ('AgentTunnels.Certificates.IdentityAttributes','1','Host name')\n"
      L"INSERT INTO config_values (var_name,var_value,var_description) VALUES ('AgentTunnels.Certificates.IdentityAttributes','2','Hardware ID')\n"
      L"INSERT INTO config_values (var_name,var_value,var_description) VALUES ('AgentTunnels.Certificates.IdentityAttributes','3','Host name and hardware ID')\n"
      L"<END>"));

   CHK_EXEC(CreateEventTemplate(EVENT_TUNNEL_IDENTITY_MISMATCH, L"SYS_TUNNEL_IDENTITY_MISMATCH",
            EVENT_SEVERITY_WARNING, EF_LOG, L"6116dc37-2250-45ba-8ae4-01126b7f6526",
            L"Agent identity in certificate does not match agent data on tunnel from %<ipAddress>",
            L"Generated when agent connects with certificate containing identity attributes (host name, hardware ID) that do not match data provided by agent. Tunnel is not bound to the node and can only be bound manually. Usually indicates cloned system with copy of agent certificate, but can also be caused by legitimate change of host name or hardware.\r\n"
            L"Parameters:\r\n"
            L"   1) tunnelId - Tunnel ID\r\n"
            L"   2) ipAddress - Remote system IP address\r\n"
            L"   3) systemName - Remote system name\r\n"
            L"   4) hostName - Remote system FQDN\r\n"
            L"   5) certificateHostName - Host name in certificate\r\n"
            L"   6) agentHostName - Host name provided by agent\r\n"
            L"   7) certificateHardwareId - Hardware ID in certificate\r\n"
            L"   8) agentHardwareId - Hardware ID provided by agent\r\n"
            L"   9) agentId - Agent ID"));

   CHK_EXEC(SetMinorSchemaVersion(26));
   return true;
}

/**
 * Upgrade from 71.24 to 71.25
 */
static bool H_UpgradeFromV24()
{
   CHK_EXEC(CreateTable(
      L"CREATE TABLE assess_policies ("
      L"   policy_id varchar(127) not null,"
      L"   rev integer not null,"
      L"   definition $SQL:TEXT not null,"
      L"   enabled char(1) not null,"
      L"   PRIMARY KEY(policy_id))"));

   CHK_EXEC(CreateTable(
      L"CREATE TABLE assess_assignments ("
      L"   id integer not null,"
      L"   policy_id varchar(127) not null,"
      L"   selection $SQL:TEXT not null,"
      L"   severity_override integer not null,"
      L"   enabled char(1) not null,"
      L"   created_by integer not null,"
      L"   PRIMARY KEY(id))"));

   CHK_EXEC(CreateTable(
      L"CREATE TABLE assess_findings ("
      L"   id $SQL:INT64 not null,"
      L"   object_id integer not null,"
      L"   component_index integer not null,"
      L"   source_type char(1) not null,"
      L"   source_id varchar(127) not null,"
      L"   source_sub_id varchar(127) null,"
      L"   result char(1) not null,"
      L"   reason integer not null,"
      L"   severity integer not null,"
      L"   evidence $SQL:TEXT null,"
      L"   first_seen integer not null,"
      L"   last_changed integer not null,"
      L"   last_evaluated integer not null,"
      L"   PRIMARY KEY(id))"));
   CHK_EXEC(SQLQuery(L"CREATE INDEX idx_assess_findings_object ON assess_findings(object_id)"));
   CHK_EXEC(SQLQuery(L"CREATE INDEX idx_assess_findings_source ON assess_findings(source_type,source_id)"));

   CHK_EXEC(CreateTable(
      L"CREATE TABLE assess_suppressions ("
      L"   id integer not null,"
      L"   object_id integer not null,"
      L"   component_index integer not null,"
      L"   source_type char(1) not null,"
      L"   source_id varchar(127) not null,"
      L"   source_sub_id varchar(127) null,"
      L"   user_id integer not null,"
      L"   suppression_time integer not null,"
      L"   comments $SQL:TEXT null,"
      L"   PRIMARY KEY(id))"));
   CHK_EXEC(SQLQuery(L"CREATE INDEX idx_assess_suppr_object ON assess_suppressions(object_id)"));

   CHK_EXEC(CreateTable(
      L"CREATE TABLE assess_object_state ("
      L"   object_id integer not null,"
      L"   firmware_hash varchar(64) null,"
      L"   config_hash varchar(64) null,"
      L"   policies_hash varchar(64) null,"
      L"   last_evaluated integer not null,"
      L"   PRIMARY KEY(object_id))"));

   CHK_EXEC(CreateConfigParam(L"Assessment.Events.SeverityThreshold", L"3",
         L"Minimal severity of compliance policy for generating individual events on violation (SYS_POLICY_VIOLATION_OPENED and SYS_POLICY_VIOLATION_RESOLVED). Violations of policies with lower severity are reported only by SYS_ASSESSMENT_SUMMARY event.",
         nullptr, 'C', true, false, false, false));
   CHK_EXEC(SQLBatch(
      L"INSERT INTO config_values (var_name,var_value,var_description) VALUES ('Assessment.Events.SeverityThreshold','0','Normal')\n"
      L"INSERT INTO config_values (var_name,var_value,var_description) VALUES ('Assessment.Events.SeverityThreshold','1','Warning')\n"
      L"INSERT INTO config_values (var_name,var_value,var_description) VALUES ('Assessment.Events.SeverityThreshold','2','Minor')\n"
      L"INSERT INTO config_values (var_name,var_value,var_description) VALUES ('Assessment.Events.SeverityThreshold','3','Major')\n"
      L"INSERT INTO config_values (var_name,var_value,var_description) VALUES ('Assessment.Events.SeverityThreshold','4','Critical')\n"
      L"<END>"));

   CHK_EXEC(CreateConfigParam(L"Assessment.ScriptTimeout", L"10",
         L"Maximum execution time of library script used as condition in compliance policy. Script that runs longer is stopped and its result is unknown.",
         L"seconds", 'I', true, false, false, false));

   CHK_EXEC(CreateConfigParam(L"ThreadPool.Assessment.BaseSize", L"2", L"Base size for thread pool used for evaluation of compliance policies.", nullptr, 'I', true, true, false, false));
   CHK_EXEC(CreateConfigParam(L"ThreadPool.Assessment.MaxSize", L"16", L"Maximum size for thread pool used for evaluation of compliance policies.", nullptr, 'I', true, true, false, false));

   // Add SYSTEM_ACCESS_MANAGE_COMPLIANCE_POLICIES (bit 62 = 0x4000000000000000 = 4611686018427387904) to Admins group
   if ((g_dbSyntax == DB_SYNTAX_DB2) || (g_dbSyntax == DB_SYNTAX_ORACLE))
   {
      CHK_EXEC(SQLQuery(L"UPDATE user_groups SET system_access=system_access+4611686018427387904 WHERE id=1073741825 AND BITAND(system_access, 4611686018427387904)=0"));
   }
   else if (g_dbSyntax == DB_SYNTAX_MSSQL)
   {
      CHK_EXEC(SQLQuery(L"UPDATE user_groups SET system_access=system_access+4611686018427387904 WHERE id=1073741825 AND (CAST(system_access AS bigint) & CAST(4611686018427387904 AS bigint))=0"));
   }
   else
   {
      CHK_EXEC(SQLQuery(L"UPDATE user_groups SET system_access=system_access+4611686018427387904 WHERE id=1073741825 AND (system_access & 4611686018427387904)=0"));
   }

   CHK_EXEC(CreateEventTemplate(EVENT_POLICY_VIOLATION_OPENED, L"SYS_POLICY_VIOLATION_OPENED",
            EVENT_SEVERITY_WARNING, EF_LOG, L"3a0e949b-fb96-42c7-84eb-07300c486bf8",
            L"Compliance policy \"%<policyTitle>\" is violated",
            L"Generated when violation of compliance policy is detected on the object and policy severity is at or above configured threshold. Not generated for suppressed findings and on first evaluation of the object or of newly assigned policy.\r\n"
            L"Parameters:\r\n"
            L"   1) policyId - Policy ID\r\n"
            L"   2) policyTitle - Policy title\r\n"
            L"   3) severity - Policy severity after assignment override (normal, warning, minor, major, critical)\r\n"
            L"   4) findingId - Finding ID\r\n"
            L"   5) componentIndex - Component index (-1 for object itself)"));

   CHK_EXEC(CreateEventTemplate(EVENT_POLICY_VIOLATION_RESOLVED, L"SYS_POLICY_VIOLATION_RESOLVED",
            EVENT_SEVERITY_NORMAL, EF_LOG, L"3dd24728-2596-4b86-8fb0-eee3162fa40d",
            L"Violation of compliance policy \"%<policyTitle>\" is resolved",
            L"Generated when previously reported violation of compliance policy no longer exists: object became compliant, finding was suppressed, or object left the scope of the policy.\r\n"
            L"Parameters:\r\n"
            L"   1) policyId - Policy ID\r\n"
            L"   2) policyTitle - Policy title\r\n"
            L"   3) severity - Policy severity after assignment override (normal, warning, minor, major, critical)\r\n"
            L"   4) findingId - Finding ID\r\n"
            L"   5) componentIndex - Component index (-1 for object itself)"));

   CHK_EXEC(CreateEventTemplate(EVENT_ASSESSMENT_SUMMARY, L"SYS_ASSESSMENT_SUMMARY",
            EVENT_SEVERITY_NORMAL, EF_LOG, L"94338471-0fbd-4265-8dd0-16731aba1fc0",
            L"Compliance assessment completed (%<violations> violations, %<notAssessable> not assessable)",
            L"Generated after evaluation of compliance policies when effective state of findings was changed and changes were not reported by individual events: on first evaluation of the object, for changes that do not open or resolve a violation, and for policies with severity below configured threshold. After change of a policy or its assignments single event with the server as source is generated for all objects, with policy ID set and counts covering findings of that policy.\r\n"
            L"Parameters:\r\n"
            L"   1) policyId - Policy ID if event is for single policy on all objects, otherwise empty\r\n"
            L"   2) findings - Number of findings\r\n"
            L"   3) compliant - Number of compliant findings\r\n"
            L"   4) violations - Number of violations\r\n"
            L"   5) notAssessable - Number of findings that cannot be assessed\r\n"
            L"   6) suppressed - Number of suppressed findings\r\n"
            L"   7) violationsNormal - Number of violations with severity normal\r\n"
            L"   8) violationsWarning - Number of violations with severity warning\r\n"
            L"   9) violationsMinor - Number of violations with severity minor\r\n"
            L"   10) violationsMajor - Number of violations with severity major\r\n"
            L"   11) violationsCritical - Number of violations with severity critical"));

   CHK_EXEC(SetMinorSchemaVersion(25));
   return true;
}

/**
 * Upgrade from 71.23 to 71.24
 */
static bool H_UpgradeFromV23()
{
   CHK_EXEC(CreateTable(
      L"CREATE TABLE wireless_domains ("
      L"   id integer not null,"
      L"   zone_uin integer not null,"
      L"   PRIMARY KEY(id))"));
   CHK_EXEC(SQLQuery(L"INSERT INTO wireless_domains (id,zone_uin) SELECT id,-1 FROM object_containers WHERE object_class=34"));

   CHK_EXEC(SQLQuery(L"ALTER TABLE access_points ADD ip_address varchar(48)"));

   CHK_EXEC(CreateConfigParam(L"Objects.AccessPoints.DeleteDuplicateNodes", L"1",
         L"Enable/disable automatic deletion of node objects that represent same device as access point managed by wireless domain. If disabled, such nodes are only reported by SYS_AP_DUPLICATE_NODE event.",
         nullptr, 'B', true, false, false, false));

   CHK_EXEC(CreateEventTemplate(EVENT_AP_DUPLICATE_NODE, L"SYS_AP_DUPLICATE_NODE",
            EVENT_SEVERITY_WARNING, EF_LOG, L"0b4ac82f-d9bd-40fd-a250-d5e277b93919",
            L"Node %<nodeName> represents same device as this access point",
            L"Generated when node object representing same device as access point managed by wireless domain is found and automatic deletion of such nodes is disabled.\r\n"
            L"Parameters:\r\n"
            L"   1) nodeId - ID of duplicate node object\r\n"
            L"   2) nodeName - Name of duplicate node object\r\n"
            L"   3) ipAddress - IP address of access point\r\n"
            L"   4) macAddress - MAC address of access point\r\n"
            L"   5) matchType - How node was matched (mac or ip)"));

   CHK_EXEC(CreateEventTemplate(EVENT_AP_DUPLICATE_NODE_DELETED, L"SYS_AP_DUPLICATE_NODE_DELETED",
            EVENT_SEVERITY_NORMAL, EF_LOG, L"2beb47ea-e5a2-42a8-af3f-4277791ac309",
            L"Node %<nodeName> deleted because it represents same device as this access point",
            L"Generated when node object representing same device as access point managed by wireless domain is deleted.\r\n"
            L"Parameters:\r\n"
            L"   1) nodeId - ID of deleted node object\r\n"
            L"   2) nodeName - Name of deleted node object\r\n"
            L"   3) ipAddress - IP address of access point\r\n"
            L"   4) macAddress - MAC address of access point\r\n"
            L"   5) matchType - How node was matched (mac or ip)"));

   CHK_EXEC(SetMinorSchemaVersion(24));
   return true;
}

/**
 * Upgrade from 71.22 to 71.23
 */
static bool H_UpgradeFromV22()
{
   CHK_EXEC(SQLQuery(
            L"UPDATE event_cfg SET message='Firmware with role \"%<role>\" changed (old version \"%<oldVersion>\", new version \"%<newVersion>\")',"
            L"description='Generated when change of firmware running on the device is detected: different version, firmware added or firmware removed. Not generated when firmware information is collected for the first time.\r\n"
            L"Parameters:\r\n"
            L"   1) name - Firmware product name (empty if firmware has no product name)\r\n"
            L"   2) platform - Firmware platform ID (empty if not known)\r\n"
            L"   3) role - Firmware role (main, patch, bootloader, management-controller, other)\r\n"
            L"   4) componentIndex - Component index (-1 for device itself)\r\n"
            L"   5) oldVersion - Old version (empty if firmware was added)\r\n"
            L"   6) newVersion - New version (empty if firmware was removed)\r\n"
            L"   7) oldRawVersion - Old version as reported by the device\r\n"
            L"   8) newRawVersion - New version as reported by the device'"
            L" WHERE guid='daabaddb-6c08-46a9-a613-addb18d45503'"));

   // Firmware without product name has empty name
   CHK_EXEC(SQLQuery(L"UPDATE object_firmware SET name=NULL WHERE name IN ('Firmware','Software','Boot ROM')"));

   CHK_EXEC(SetMinorSchemaVersion(23));
   return true;
}

/**
 * Upgrade from 71.21 to 71.22
 */
static bool H_UpgradeFromV21()
{
   CHK_EXEC(CreateTable(
      L"CREATE TABLE object_firmware ("
      L"   object_id integer not null,"
      L"   sequence_number integer not null,"
      L"   component_index integer not null,"
      L"   fw_role char(1) not null,"
      L"   name varchar(63) null,"
      L"   platform varchar(63) null,"
      L"   version varchar(63) null,"
      L"   raw_version varchar(255) null,"
      L"   PRIMARY KEY(object_id,sequence_number))"));

   CHK_EXEC(CreateEventTemplate(EVENT_FIRMWARE_CHANGED, L"SYS_FIRMWARE_CHANGED",
            EVENT_SEVERITY_NORMAL, EF_LOG, L"daabaddb-6c08-46a9-a613-addb18d45503",
            L"Firmware \"%1\" changed (old version \"%5\", new version \"%6\")",
            L"Generated when change of firmware running on the device is detected: different version, firmware added or firmware removed. Not generated when firmware information is collected for the first time.\r\n"
            L"Parameters:\r\n"
            L"   1) name - Firmware name\r\n"
            L"   2) platform - Firmware platform ID (empty if not known)\r\n"
            L"   3) role - Firmware role (main, patch, bootloader, management-controller, other)\r\n"
            L"   4) componentIndex - Component index (-1 for device itself)\r\n"
            L"   5) oldVersion - Old version (empty if firmware was added)\r\n"
            L"   6) newVersion - New version (empty if firmware was removed)\r\n"
            L"   7) oldRawVersion - Old version as reported by the device\r\n"
            L"   8) newRawVersion - New version as reported by the device"));

   CHK_EXEC(SetMinorSchemaVersion(22));
   return true;
}

/**
 * Upgrade from 71.20 to 71.21
 */
static bool H_UpgradeFromV20()
{
   // Clear no longer used access right bit 8 (former SYSTEM_ACCESS_DELETE_ALARMS = 0x100 = 256) from all users and groups
   if ((g_dbSyntax == DB_SYNTAX_DB2) || (g_dbSyntax == DB_SYNTAX_ORACLE))
   {
      CHK_EXEC(SQLQuery(L"UPDATE users SET system_access=system_access-256 WHERE BITAND(system_access, 256)<>0"));
      CHK_EXEC(SQLQuery(L"UPDATE user_groups SET system_access=system_access-256 WHERE BITAND(system_access, 256)<>0"));
   }
   else if (g_dbSyntax == DB_SYNTAX_MSSQL)
   {
      CHK_EXEC(SQLQuery(L"UPDATE users SET system_access=system_access-256 WHERE (CAST(system_access AS bigint) & CAST(256 AS bigint))<>0"));
      CHK_EXEC(SQLQuery(L"UPDATE user_groups SET system_access=system_access-256 WHERE (CAST(system_access AS bigint) & CAST(256 AS bigint))<>0"));
   }
   else
   {
      CHK_EXEC(SQLQuery(L"UPDATE users SET system_access=system_access-256 WHERE (system_access & 256)<>0"));
      CHK_EXEC(SQLQuery(L"UPDATE user_groups SET system_access=system_access-256 WHERE (system_access & 256)<>0"));
   }
   CHK_EXEC(SetMinorSchemaVersion(21));
   return true;
}

/**
 * Upgrade from 71.19 to 71.20
 */
static bool H_UpgradeFromV19()
{
   CHK_EXEC(SQLQuery(L"UPDATE config SET data_type='P' WHERE var_name='Jira.Webhook.Secret'"));
   CHK_EXEC(SetMinorSchemaVersion(20));
   return true;
}

/**
 * Upgrade from 71.18 to 71.19
 */
static bool H_UpgradeFromV18()
{
   // Default retention time becomes 40 days for new installations; configured value is not changed
   CHK_EXEC(SQLQuery(L"UPDATE config SET default_value='40',description='Retention time (in days) for DCIs with history retention set to server default. Anomaly detection needs at least 37 days of history to work correctly.' WHERE var_name='DataCollection.DefaultDCIRetentionTime'"));
   CHK_EXEC(SetMinorSchemaVersion(19));
   return true;
}

/**
 * Upgrade from 71.17 to 71.18
 */
static bool H_UpgradeFromV17()
{
   static const wchar_t *batch =
      L"UPDATE config SET description='File system path to PEM file with trusted CA certificates for CAS server certificate verification. If empty, system trusted certificate store is used.' WHERE var_name='CAS.TrustedCACert'\n"
      L"UPDATE config SET description='Service to validate (usually NetXMS web UI URL). Can be specified either as is or already URL-encoded.' WHERE var_name='CAS.Service'\n"
      L"<END>";
   CHK_EXEC(SQLBatch(batch));
   CHK_EXEC(SetMinorSchemaVersion(18));
   return true;
}

/**
 * Upgrade from 71.16 to 71.17
 */
static bool H_UpgradeFromV16()
{
   // Status shift for relative status propagation becomes a choice from -4 to +4
   wchar_t value[64];
   DBMgrConfigReadStr(L"Objects.StatusCalculation.Shift", value, 64, L"0");
   wchar_t *end;
   long shift = wcstol(value, &end, 10);
   if ((end == value) || (*end != 0))
      shift = 0;
   else if (shift < -STATUS_CRITICAL)
      shift = -STATUS_CRITICAL;
   else if (shift > STATUS_CRITICAL)
      shift = STATUS_CRITICAL;

   wchar_t query[256];
   nx_swprintf(query, 256, L"UPDATE config SET var_value='%ld',data_type='C' WHERE var_name='Objects.StatusCalculation.Shift'", shift);
   CHK_EXEC(SQLQuery(query));

   static const wchar_t *batch =
      L"DELETE FROM config_values WHERE var_name='Objects.StatusCalculation.Shift'\n"
      L"INSERT INTO config_values (var_name,var_value,var_description) VALUES ('Objects.StatusCalculation.Shift','-4','Decrease by 4')\n"
      L"INSERT INTO config_values (var_name,var_value,var_description) VALUES ('Objects.StatusCalculation.Shift','-3','Decrease by 3')\n"
      L"INSERT INTO config_values (var_name,var_value,var_description) VALUES ('Objects.StatusCalculation.Shift','-2','Decrease by 2')\n"
      L"INSERT INTO config_values (var_name,var_value,var_description) VALUES ('Objects.StatusCalculation.Shift','-1','Decrease by 1')\n"
      L"INSERT INTO config_values (var_name,var_value,var_description) VALUES ('Objects.StatusCalculation.Shift','0','No shift')\n"
      L"INSERT INTO config_values (var_name,var_value,var_description) VALUES ('Objects.StatusCalculation.Shift','1','Increase by 1')\n"
      L"INSERT INTO config_values (var_name,var_value,var_description) VALUES ('Objects.StatusCalculation.Shift','2','Increase by 2')\n"
      L"INSERT INTO config_values (var_name,var_value,var_description) VALUES ('Objects.StatusCalculation.Shift','3','Increase by 3')\n"
      L"INSERT INTO config_values (var_name,var_value,var_description) VALUES ('Objects.StatusCalculation.Shift','4','Increase by 4')\n"
      L"<END>";
   CHK_EXEC(SQLBatch(batch));

   CHK_EXEC(SetMinorSchemaVersion(17));
   return true;
}

/**
 * Upgrade from 71.15 to 71.16
 */
static bool H_UpgradeFromV15()
{
   CHK_EXEC(SQLQuery(L"UPDATE config SET var_name='Client.ObjectTools.OutputTimeout',description='Time (in seconds) the client waits for the next output message of a server command, agent command or SSH command object tool before reporting a timeout. The wait restarts with each received message. The command itself is not stopped when the wait expires. A new value takes effect at the next client login.' WHERE var_name='Server.CommandOutputTimeout'"));
   CHK_EXEC(SetMinorSchemaVersion(16));
   return true;
}

/**
 * Upgrade from 71.14 to 71.15
 */
static bool H_UpgradeFromV14()
{
   static const wchar_t *batch =
      L"ALTER TABLE items ADD anomaly_settings $SQL:TEXT\n"
      L"ALTER TABLE items ADD anomaly_baseline_start integer\n"
      L"UPDATE items SET anomaly_baseline_start=0,anomaly_profile=NULL,anomaly_profile_timestamp=0\n"
      L"ALTER TABLE raw_dci_values ADD anomaly_state varchar(255)\n"
      L"<END>";
   CHK_EXEC(SQLBatch(batch));
   CHK_EXEC(DBSetNotNullConstraint(g_dbHandle, L"items", L"anomaly_baseline_start"));

   // Flag 0x200 no longer enables anomaly detection on its own (it enables LLM tuning of detection enabled by flag 0x1)
   if ((g_dbSyntax == DB_SYNTAX_DB2) || (g_dbSyntax == DB_SYNTAX_ORACLE))
   {
      CHK_EXEC(SQLQuery(L"UPDATE items SET flags=flags+1 WHERE BITAND(flags, 513)=512"));
   }
   else
   {
      CHK_EXEC(SQLQuery(L"UPDATE items SET flags=flags+1 WHERE (flags & 513)=512"));
   }

   CHK_EXEC(SetMinorSchemaVersion(15));
   return true;
}

/**
 * Upgrade from 71.13 to 71.14 (manages transactions itself)
 */
static bool H_UpgradeFromV13()
{
   if (GetSchemaLevelForMajorVersion(70) < 62)
   {
      if (g_dbSyntax == DB_SYNTAX_TSDB)
      {
         CHK_EXEC_NO_SP(RebuildAggregatesWithIncorrectNumericFilter());
      }
      CHK_EXEC_NO_SP(SetSchemaLevelForMajorVersion(70, 62));
   }
   CHK_EXEC_NO_SP(SetMinorSchemaVersion(14));
   return true;
}

/**
 * Upgrade from 71.12 to 71.13
 */
static bool H_UpgradeFromV12()
{
   CHK_EXEC(SQLQuery(L"UPDATE items SET units_name='TimeSpan' WHERE lower(units_name)='uptime'"));
   CHK_EXEC(SetMinorSchemaVersion(13));
   return true;
}

/**
 * Upgrade from 71.11 to 71.12
 */
static bool H_UpgradeFromV11()
{
   static const wchar_t *batch =
      L"ALTER TABLE interfaces ADD aggregate_iface integer\n"
      L"UPDATE interfaces SET aggregate_iface=0\n"
      L"<END>";
   CHK_EXEC(SQLBatch(batch));
   CHK_EXEC(DBSetNotNullConstraint(g_dbHandle, L"interfaces", L"aggregate_iface"));
   CHK_EXEC(SetMinorSchemaVersion(12));
   return true;
}

/**
 * Upgrade from 71.10 to 71.11
 */
static bool H_UpgradeFromV10()
{
   if (GetSchemaLevelForMajorVersion(70) < 61)
   {
      CHK_EXEC(CreateConfigParam(L"Client.RemoteControl.BlankScreenOnConnect", L"0",
            L"Request UltraVNC servers to disable local input and blank the monitor when a remote control session starts. Ignored for other VNC servers.",
            nullptr, 'B', true, false, false, false));
      CHK_EXEC(SetSchemaLevelForMajorVersion(70, 61));
   }
   CHK_EXEC(SetMinorSchemaVersion(11));
   return true;
}

/**
 * Upgrade from 71.9 to 71.10
 */
static bool H_UpgradeFromV9()
{
   static const wchar_t *batch =
      L"ALTER TABLE interfaces ADD phy_lane integer\n"
      L"ALTER TABLE interfaces ADD phy_location_valid char(1)\n"
      L"UPDATE interfaces SET phy_lane=-1,phy_location_valid='0'\n"
      L"UPDATE interfaces SET phy_location_valid='1' WHERE phy_chassis<>0 OR phy_module<>0 OR phy_pic<>0 OR phy_port<>0\n"
      L"<END>";
   CHK_EXEC(SQLBatch(batch));
   CHK_EXEC(DBSetNotNullConstraint(g_dbHandle, L"interfaces", L"phy_lane"));
   CHK_EXEC(DBSetNotNullConstraint(g_dbHandle, L"interfaces", L"phy_location_valid"));
   CHK_EXEC(SetMinorSchemaVersion(10));
   return true;
}

/**
 * Upgrade from 71.8 to 71.9
 */
static bool H_UpgradeFromV8()
{
   if (GetSchemaLevelForMajorVersion(70) < 60)
   {
      CHK_EXEC(CreateConfigParam(L"Agent.TLS.ReverseTunnels", L"2",
            L"Mode of server-initiated (reverse) TLS tunnels to agents on nodes with agent TLS mode Allowed: disabled (never used), allowed (used only when agent rejects non-TLS connection), or preferred (used whenever agent supports TLS tunnels).",
            nullptr, 'C', true, false, false, false));

      static const wchar_t *batch =
         L"INSERT INTO config_values (var_name,var_value,var_description) VALUES ('Agent.TLS.ReverseTunnels','0','Disabled')\n"
         L"INSERT INTO config_values (var_name,var_value,var_description) VALUES ('Agent.TLS.ReverseTunnels','1','Allowed')\n"
         L"INSERT INTO config_values (var_name,var_value,var_description) VALUES ('Agent.TLS.ReverseTunnels','2','Preferred')\n"
         L"<END>";
      CHK_EXEC(SQLBatch(batch));

      CHK_EXEC(SetSchemaLevelForMajorVersion(70, 60));
   }
   CHK_EXEC(SetMinorSchemaVersion(9));
   return true;
}

/**
 * Upgrade from 71.7 to 71.8
 */
static bool H_UpgradeFromV7()
{
   // Object status TESTING (8) is no longer produced by the server; convert any stored value to UNKNOWN
   CHK_EXEC(SQLQuery(L"UPDATE object_properties SET status=5 WHERE status=8"));
   CHK_EXEC(SetMinorSchemaVersion(8));
   return true;
}

/**
 * Upgrade from 71.6 to 71.7
 */
static bool H_UpgradeFromV6()
{
   CHK_EXEC(SQLQuery(L"ALTER TABLE event_policy ADD alarm_flap_count integer"));
   CHK_EXEC(SQLQuery(L"ALTER TABLE event_policy ADD alarm_flap_window integer"));
   CHK_EXEC(SQLQuery(L"UPDATE event_policy SET alarm_flap_count=0,alarm_flap_window=0"));
   CHK_EXEC(DBSetNotNullConstraint(g_dbHandle, L"event_policy", L"alarm_flap_count"));
   CHK_EXEC(DBSetNotNullConstraint(g_dbHandle, L"event_policy", L"alarm_flap_window"));

   CHK_EXEC(CreateEventTemplate(EVENT_ALARM_FLAPPING_STARTED, L"SYS_ALARM_FLAPPING_STARTED",
            EVENT_SEVERITY_WARNING, EF_LOG, L"67ff29ef-f703-4681-af2d-16922703b6cb",
            L"Alarm flapping started (ID: %1; Text: %2)",
            L"Generated when alarm flapping is detected: alarm is created again for the same key after being terminated by event processing policy the configured number of times within detection window. Alarm stays open until no transitions occur during detection window.\r\n"
            L"Parameters:\r\n"
            L"   1) alarmId - Alarm ID\r\n"
            L"   2) alarmMessage - Alarm message\r\n"
            L"   3) alarmKey - Alarm key\r\n"
            L"   4) originalEventCode - Original event code\r\n"
            L"   5) originalEventName - Original event name"));

   CHK_EXEC(CreateEventTemplate(EVENT_ALARM_FLAPPING_ENDED, L"SYS_ALARM_FLAPPING_ENDED",
            EVENT_SEVERITY_NORMAL, EF_LOG, L"557193b3-f310-4862-b24d-08d995852320",
            L"Alarm flapping ended (ID: %1; Text: %2)",
            L"Generated when alarm leaves flapping state: no transitions between active and terminated states occurred during detection window, or alarm was terminated.\r\n"
            L"Parameters:\r\n"
            L"   1) alarmId - Alarm ID\r\n"
            L"   2) alarmMessage - Alarm message\r\n"
            L"   3) alarmKey - Alarm key\r\n"
            L"   4) originalEventCode - Original event code\r\n"
            L"   5) originalEventName - Original event name"));

   CHK_EXEC(SetMinorSchemaVersion(7));
   return true;
}

/**
 * Upgrade from 71.5 to 71.6
 */
static bool H_UpgradeFromV5()
{
   // Mark existing pseudo-interfaces with IF_PSEUDO flag (0x00000800 = 2048); previously they were identified by index 1, type other(1) and name "unknown".
   // Bit is cleared on all interfaces first because interface flags saved by older versions may contain undefined bits.
   if ((g_dbSyntax == DB_SYNTAX_DB2) || (g_dbSyntax == DB_SYNTAX_ORACLE))
   {
      CHK_EXEC(SQLQuery(L"UPDATE object_properties SET flags=flags-2048 WHERE BITAND(flags, 2048)<>0 AND object_id IN (SELECT id FROM interfaces)"));
   }
   else
   {
      CHK_EXEC(SQLQuery(L"UPDATE object_properties SET flags=flags-2048 WHERE (flags & 2048)<>0 AND object_id IN (SELECT id FROM interfaces)"));
   }
   CHK_EXEC(SQLQuery(L"UPDATE object_properties SET flags=flags+2048 WHERE name='unknown' AND object_id IN (SELECT id FROM interfaces WHERE if_type=1 AND if_index=1)"));

   CHK_EXEC(SetMinorSchemaVersion(6));
   return true;
}

/**
 * Upgrade from 71.4 to 71.5
 */
static bool H_UpgradeFromV4()
{
   // Clear retired node flag NF_PING_PRIMARY_IP (0x04000000 = 67108864) - primary IP is now always checked with ICMP ping
   if ((g_dbSyntax == DB_SYNTAX_DB2) || (g_dbSyntax == DB_SYNTAX_ORACLE))
   {
      CHK_EXEC(SQLQuery(L"UPDATE object_properties SET flags=flags-67108864 WHERE BITAND(flags, 67108864)<>0 AND object_id IN (SELECT id FROM nodes)"));
   }
   else
   {
      CHK_EXEC(SQLQuery(L"UPDATE object_properties SET flags=flags-67108864 WHERE (flags & 67108864)<>0 AND object_id IN (SELECT id FROM nodes)"));
   }

   CHK_EXEC(SetMinorSchemaVersion(5));
   return true;
}

/**
 * Upgrade from 71.3 to 71.4
 */
static bool H_UpgradeFromV3()
{
   CHK_EXEC(SQLQuery(L"CREATE INDEX idx_audit_log_timestamp ON audit_log(timestamp)"));
   CHK_EXEC(SQLQuery(L"CREATE INDEX idx_audit_log_object ON audit_log(object_id,timestamp)"));
   CHK_EXEC(SetMinorSchemaVersion(4));
   return true;
}

/**
 * Upgrade from 71.2 to 71.3
 */
static bool H_UpgradeFromV2()
{
   // Add RF_ACCEPT_CORRELATED (0x4000 = 16384) to default rules "Terminate node down alarms when node is up" and "End downtime",
   // because SYS_NODE_UP can now be correlated (recovery after NetXMS server network connectivity loss)
   if ((g_dbSyntax == DB_SYNTAX_DB2) || (g_dbSyntax == DB_SYNTAX_ORACLE))
   {
      CHK_EXEC(SQLQuery(L"UPDATE event_policy SET flags=flags+16384 WHERE rule_guid IN ('4fa20604-b56f-4f12-bb5d-2c3243a126c9','256c2abd-3e14-4e02-9606-7c78c77e1a78') AND BITAND(flags, 16384)=0"));
   }
   else
   {
      CHK_EXEC(SQLQuery(L"UPDATE event_policy SET flags=flags+16384 WHERE rule_guid IN ('4fa20604-b56f-4f12-bb5d-2c3243a126c9','256c2abd-3e14-4e02-9606-7c78c77e1a78') AND (flags & 16384)=0"));
   }

   CHK_EXEC(SetMinorSchemaVersion(3));
   return true;
}

/**
 * Upgrade from 71.1 to 71.2
 */
static bool H_UpgradeFromV1()
{
   static const wchar_t *batch =
      L"UPDATE config SET var_name='AI.MaxInteractiveSteps',description='Maximum number of LLM steps (round trips with tool calls) for interactive AI assistant chats before the user is asked whether to continue.' WHERE var_name='AI.MaxInteractiveIterations'\n"
      L"UPDATE config SET var_name='AI.MaxBackgroundSteps',description='Maximum number of LLM steps (round trips with tool calls) for background AI assistant requests (event processing, scheduled tasks, incident analysis) before the request is stopped.' WHERE var_name='AI.MaxBackgroundIterations'\n"
      L"UPDATE scheduled_tasks SET taskId='Execute.AIPrompt' WHERE taskId='Execute.AIAgentTask'\n"
      L"ALTER TABLE ai_messages ADD origin_type char(1) null\n"
      L"ALTER TABLE ai_messages ADD origin_id integer null\n"
      L"<END>";
   CHK_EXEC(SQLBatch(batch));

   // Source task columns were never populated, so there is nothing to convert
   CHK_EXEC(DBDropColumn(g_dbHandle, L"ai_messages", L"source_task_id"));
   CHK_EXEC(DBDropColumn(g_dbHandle, L"ai_messages", L"source_task_type"));

   CHK_EXEC(CreateConfigParam(L"AI.Workers.MaxParallel", L"4",
      L"Maximum number of AI workers that can be started by a single run-workers call.",
      nullptr, 'I', true, false, false, false));
   CHK_EXEC(CreateConfigParam(L"AI.Workers.Timeout", L"600",
      L"Maximum time AI assistant waits for workers started by a single run-workers call. Workers that do not complete within this time are cancelled.",
      L"seconds", 'I', true, false, false, false));
   CHK_EXEC(CreateConfigParam(L"ThreadPool.AIWorkers.BaseSize", L"4", L"Base size for AI workers thread pool.", nullptr, 'I', true, true, false, false));
   CHK_EXEC(CreateConfigParam(L"ThreadPool.AIWorkers.MaxSize", L"16", L"Maximum size for AI workers thread pool.", nullptr, 'I', true, true, false, false));

   CHK_EXEC(SetMinorSchemaVersion(2));
   return true;
}

/**
 * Upgrade from 71.0 to 71.1
 */
static bool H_UpgradeFromV0()
{
   // Add SYSTEM_ACCESS_NXSL_FILE_IO (bit 61 = 0x2000000000000000 = 2305843009213693952) to Admins group
   if ((g_dbSyntax == DB_SYNTAX_DB2) || (g_dbSyntax == DB_SYNTAX_ORACLE))
   {
      CHK_EXEC(SQLQuery(L"UPDATE user_groups SET system_access=system_access+2305843009213693952 WHERE id=1073741825 AND BITAND(system_access, 2305843009213693952)=0"));
   }
   else if (g_dbSyntax == DB_SYNTAX_MSSQL)
   {
      CHK_EXEC(SQLQuery(L"UPDATE user_groups SET system_access=system_access+2305843009213693952 WHERE id=1073741825 AND (CAST(system_access AS bigint) & CAST(2305843009213693952 AS bigint))=0"));
   }
   else
   {
      CHK_EXEC(SQLQuery(L"UPDATE user_groups SET system_access=system_access+2305843009213693952 WHERE id=1073741825 AND (system_access & 2305843009213693952)=0"));
   }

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
   bool ownTransactions;   // true if upgrade procedure manages transactions itself
} s_dbUpgradeMap[] = {
   { 62, 72, 0,  H_UpgradeFromV62 },
   { 61, 71, 62, H_UpgradeFromV61 },
   { 60, 71, 61, H_UpgradeFromV60 },
   { 59, 71, 60, H_UpgradeFromV59 },
   { 58, 71, 59, H_UpgradeFromV58 },
   { 57, 71, 58, H_UpgradeFromV57 },
   { 56, 71, 57, H_UpgradeFromV56 },
   { 55, 71, 56, H_UpgradeFromV55 },
   { 54, 71, 55, H_UpgradeFromV54 },
   { 53, 71, 54, H_UpgradeFromV53 },
   { 52, 71, 53, H_UpgradeFromV52 },
   { 51, 71, 52, H_UpgradeFromV51 },
   { 50, 71, 51, H_UpgradeFromV50 },
   { 49, 71, 50, H_UpgradeFromV49 },
   { 48, 71, 49, H_UpgradeFromV48 },
   { 47, 71, 48, H_UpgradeFromV47 },
   { 46, 71, 47, H_UpgradeFromV46 },
   { 45, 71, 46, H_UpgradeFromV45 },
   { 44, 71, 45, H_UpgradeFromV44 },
   { 43, 71, 44, H_UpgradeFromV43 },
   { 42, 71, 43, H_UpgradeFromV42 },
   { 41, 71, 42, H_UpgradeFromV41 },
   { 40, 71, 41, H_UpgradeFromV40 },
   { 39, 71, 40, H_UpgradeFromV39 },
   { 38, 71, 39, H_UpgradeFromV38 },
   { 37, 71, 38, H_UpgradeFromV37 },
   { 36, 71, 37, H_UpgradeFromV36 },
   { 35, 71, 36, H_UpgradeFromV35 },
   { 34, 71, 35, H_UpgradeFromV34 },
   { 33, 71, 34, H_UpgradeFromV33 },
   { 32, 71, 33, H_UpgradeFromV32 },
   { 31, 71, 32, H_UpgradeFromV31 },
   { 30, 71, 31, H_UpgradeFromV30 },
   { 29, 71, 30, H_UpgradeFromV29 },
   { 28, 71, 29, H_UpgradeFromV28 },
   { 27, 71, 28, H_UpgradeFromV27 },
   { 26, 71, 27, H_UpgradeFromV26 },
   { 25, 71, 26, H_UpgradeFromV25 },
   { 24, 71, 25, H_UpgradeFromV24 },
   { 23, 71, 24, H_UpgradeFromV23 },
   { 22, 71, 23, H_UpgradeFromV22 },
   { 21, 71, 22, H_UpgradeFromV21 },
   { 20, 71, 21, H_UpgradeFromV20 },
   { 19, 71, 20, H_UpgradeFromV19 },
   { 18, 71, 19, H_UpgradeFromV18 },
   { 17, 71, 18, H_UpgradeFromV17 },
   { 16, 71, 17, H_UpgradeFromV16 },
   { 15, 71, 16, H_UpgradeFromV15 },
   { 14, 71, 15, H_UpgradeFromV14 },
   { 13, 71, 14, H_UpgradeFromV13, true },
   { 12, 71, 13, H_UpgradeFromV12 },
   { 11, 71, 12, H_UpgradeFromV11 },
   { 10, 71, 11, H_UpgradeFromV10 },
   { 9,  71, 10, H_UpgradeFromV9  },
   { 8,  71, 9,  H_UpgradeFromV8  },
   { 7,  71, 8,  H_UpgradeFromV7  },
   { 6,  71, 7,  H_UpgradeFromV6  },
   { 5,  71, 6,  H_UpgradeFromV5  },
   { 4,  71, 5,  H_UpgradeFromV4  },
   { 3,  71, 4,  H_UpgradeFromV3  },
   { 2,  71, 3,  H_UpgradeFromV2  },
   { 1,  71, 2,  H_UpgradeFromV1  },
   { 0,  71, 1,  H_UpgradeFromV0  },
   { 0,  0,  0,  nullptr }
};

/**
 * Upgrade database to new version
 */
bool MajorSchemaUpgrade_V71()
{
   int32_t major, minor;
   if (!DBGetSchemaVersion(g_dbHandle, &major, &minor))
      return false;

   while (major == 71)
   {
      // Find upgrade procedure
      int i;
      for (i = 0; s_dbUpgradeMap[i].upgradeProc != nullptr; i++)
         if (s_dbUpgradeMap[i].version == minor)
            break;
      if (s_dbUpgradeMap[i].upgradeProc == nullptr)
      {
         WriteToTerminalEx(L"Unable to find upgrade procedure for version 71.%d\n", minor);
         return false;
      }
      WriteToTerminalEx(L"Upgrading from version 71.%d to %d.%d\n", minor, s_dbUpgradeMap[i].nextMajor, s_dbUpgradeMap[i].nextMinor);
      if (s_dbUpgradeMap[i].ownTransactions)
      {
         if (!s_dbUpgradeMap[i].upgradeProc())
            return false;
         if (!DBGetSchemaVersion(g_dbHandle, &major, &minor))
            return false;
         continue;
      }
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
