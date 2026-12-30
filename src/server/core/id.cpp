/*
** NetXMS - Network Management System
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
** File: id.cpp
**
**/

#include "nxcore.h"

#define DEBUG_TAG_STARTUP  L"startup"

/**
 * External functions
 */
int64_t GetLastActionExecutionLogId();
int32_t GetLastAuditRecordId();
int64_t GetLastEventId();
int64_t GetLastNotificationId();
int64_t GetLastSnmpTrapId();
uint64_t GetNextSyslogId();
uint64_t GetNextWinEventId();
uint64_t GetNextOtelLogId();
uint64_t GetLastAssetChangeLogId();
int64_t GetLastAITaskLogRecordId();
bool LoadLastEventId(DB_HANDLE hdb);

/**
 * Constants
 */
#define NUMBER_OF_GROUPS   43

/**
 * Static data
 */
static Mutex s_mutexTableAccess(MutexType::FAST);
static uint32_t s_freeIdTable[NUMBER_OF_GROUPS] =
   {
      100, FIRST_USER_EVENT_ID, 1, 1,
      1, 1, 1, 0x40000001,
      1, 1, 1, 1,
      10000, 10000, 1, 1,
      1, 1, 1, 1,
      1, 1, 1, 1,
      1, 1, 1, 1,
      1, 1, 1, 1,
      1, 1, 1, 1,
      1, 1, 1, 1,
      1, 1, 1
   };
static uint32_t s_idLimits[NUMBER_OF_GROUPS] =
   {
      0xFFFFFFFE, 0x7FFFFFFF, 0x7FFFFFFF, 0x7FFFFFFF,
      0x7FFFFFFF, 0x7FFFFFFF, 0x3FFFFFFF, 0x7FFFFFFF,
      0xFFFFFFFE, 0xFFFFFFFE, 0xFFFFFFFE, 0xFFFFFFFE,
      0xFFFFFFFE, 0xFFFFFFFE, 0xFFFFFFFE, 0xFFFFFFFE,
      0x7FFFFFFE, 0xFFFFFFFE, 0xFFFFFFFE, 0xFFFFFFFE,
      0xFFFFFFFE, 0xFFFFFFFE, 0xFFFFFFFE, 0xFFFFFFFE,
      0xFFFFFFFE, 0xFFFFFFFE, 0xFFFFFFFE, 0xFFFFFFFE,
      0xFFFFFFFE, 0xFFFFFFFE, 0xFFFFFFFE, 0xFFFFFFFE,
      0xFFFFFFFE, 0xFFFFFFFE, 0xFFFFFFFE, 0xFFFFFFFE,
      0xFFFFFFFE, 0xFFFFFFFE, 0xFFFFFFFE, 0xFFFFFFFE,
      0xFFFFFFFE, 0xFFFFFFFE, 0xFFFFFFFE
   };
static const wchar_t *s_groupNames[NUMBER_OF_GROUPS] =
{
   L"Network Objects",
   L"Events",
   L"Data Collection Items",
   L"SNMP Trap",
   L"Actions",
   L"Data Collection Thresholds",
   L"Users",
   L"User Groups",
   L"Alarms",
   L"Alarm Notes",
   L"Packages",
   L"Business Service Tickets",
   L"Object Tools",
   L"Scripts",
   L"Agent Configurations",
   L"Graphs",
   L"Authentication Tokens",
   L"Mapping Tables",
   L"DCI Summary Tables",
   L"Alarm Categories",
   L"User Agent Messages",
   L"Passive Rack Elements",
   L"Physical Links",
   L"Web Service Definitions",
   L"Object Categories",
   L"Geographical Areas",
   L"SSH Keys",
   L"Object Queries",
   L"Business Service Checks",
   L"Business Service Downtime Records",
   L"Maintenance journal",
   L"Package Deployment Jobs",
   L"Incidents",
   L"Incident Comments",
   L"Incident Activity Records",
   L"Storage Class Migrations",
   L"Trusted Devices",
   L"Connection History",
   L"AI Saved Prompts",
   L"NETCONF Queries",
   L"Passive Room Elements",
   L"AI Chats",
   L"DCI Retention Policies"
};

/**
 * Update first free ID in given group from maximum ID used in database. Provided query should return single value.
 */
static bool UpdateFirstFreeId(DB_HANDLE hdb, int group, const wchar_t *query)
{
   DB_RESULT hResult = DBSelect(hdb, query);
   if (hResult == nullptr)
   {
      nxlog_write_tag(NXLOG_ERROR, DEBUG_TAG_STARTUP, L"Cannot determine first available ID for group \"%s\" (database query failed)", s_groupNames[group]);
      return false;
   }

   if (DBGetNumRows(hResult) > 0)
      s_freeIdTable[group] = std::max(s_freeIdTable[group], DBGetFieldULong(hResult, 0, 0) + 1);
   DBFreeResult(hResult);
   return true;
}

/**
 * Initialize ID table. All groups are processed even if some of them fail, so that all failures are logged at once.
 * Returns false if first available ID cannot be determined for at least one group.
 */
bool InitIdTable()
{
   bool success = true;
   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();

   // Get first available object ID
	uint32_t id = ConfigReadULong(_T("FirstFreeObjectId"), s_freeIdTable[IDG_NETWORK_OBJECT]);
	if (id > s_freeIdTable[IDG_NETWORK_OBJECT])
		s_freeIdTable[IDG_NETWORK_OBJECT] = id;
   if (!UpdateFirstFreeId(hdb, IDG_NETWORK_OBJECT, L"SELECT max(object_id) FROM object_properties"))
      success = false;

   // Get first available event code
   if (!UpdateFirstFreeId(hdb, IDG_EVENT, L"SELECT max(event_code) FROM event_cfg"))
      success = false;

   // Get first available data collection object id
   id = ConfigReadULong(_T("FirstFreeDCIId"), s_freeIdTable[IDG_ITEM]);
   if (id > s_freeIdTable[IDG_ITEM])
      s_freeIdTable[IDG_ITEM] = id;
   if (!UpdateFirstFreeId(hdb, IDG_ITEM, L"SELECT max(item_id) FROM items"))
      success = false;
   if (!UpdateFirstFreeId(hdb, IDG_ITEM, L"SELECT max(item_id) FROM dc_tables"))
      success = false;
   if (!UpdateFirstFreeId(hdb, IDG_ITEM, L"SELECT max(dci_id) FROM dci_delete_list"))
      success = false;

   // Get first available SNMP trap configuration record id
   if (!UpdateFirstFreeId(hdb, IDG_SNMP_TRAP, L"SELECT max(trap_id) FROM snmp_trap_cfg"))
      success = false;

   // Get first available action id
   if (!UpdateFirstFreeId(hdb, IDG_ACTION, L"SELECT max(action_id) FROM actions"))
      success = false;

   // Get first available threshold id
   if (!UpdateFirstFreeId(hdb, IDG_THRESHOLD, L"SELECT max(threshold_id) FROM thresholds"))
      success = false;
   if (!UpdateFirstFreeId(hdb, IDG_THRESHOLD, L"SELECT max(id) FROM dct_thresholds"))
      success = false;

   // Get first available user id
   if (!UpdateFirstFreeId(hdb, IDG_USER, L"SELECT max(id) FROM users"))
      success = false;

   // Get first available user group id
   if (!UpdateFirstFreeId(hdb, IDG_USER_GROUP, L"SELECT max(id) FROM user_groups"))
      success = false;

   // Get first available alarm id
   id = ConfigReadULong(_T("FirstFreeAlarmId"), s_freeIdTable[IDG_ALARM]);
   if (id > s_freeIdTable[IDG_ALARM])
      s_freeIdTable[IDG_ALARM] = id;
   if (!UpdateFirstFreeId(hdb, IDG_ALARM, L"SELECT max(alarm_id) FROM alarms"))
      success = false;

   // Get first available alarm note id
   if (!UpdateFirstFreeId(hdb, IDG_ALARM_NOTE, L"SELECT max(note_id) FROM alarm_notes"))
      success = false;

   // Get first available package id
   if (!UpdateFirstFreeId(hdb, IDG_PACKAGE, L"SELECT max(pkg_id) FROM agent_pkg"))
      success = false;

   // Get first available object tool id
   if (!UpdateFirstFreeId(hdb, IDG_OBJECT_TOOL, L"SELECT max(tool_id) FROM object_tools"))
      success = false;

   // Get first available script id
   if (!UpdateFirstFreeId(hdb, IDG_SCRIPT, L"SELECT max(script_id) FROM script_library"))
      success = false;

   // Get first available agent config id
   if (!UpdateFirstFreeId(hdb, IDG_AGENT_CONFIG, L"SELECT max(config_id) FROM agent_configs"))
      success = false;

   // Get first available graph id
   if (!UpdateFirstFreeId(hdb, IDG_GRAPH, L"SELECT max(graph_id) FROM graphs"))
      success = false;

   // Get first available business service ticket id
   if (!UpdateFirstFreeId(hdb, IDG_BUSINESS_SERVICE_TICKET, L"SELECT max(ticket_id) FROM business_service_tickets"))
      success = false;

   // Get first available mapping table id
   if (!UpdateFirstFreeId(hdb, IDG_MAPPING_TABLE, L"SELECT max(id) FROM mapping_tables"))
      success = false;

   // Get first available DCI summary table id
   if (!UpdateFirstFreeId(hdb, IDG_DCI_SUMMARY_TABLE, L"SELECT max(id) FROM dci_summary_tables"))
      success = false;

   // Get first available alarm category id
   if (!UpdateFirstFreeId(hdb, IDG_ALARM_CATEGORY, L"SELECT max(id) FROM alarm_categories"))
      success = false;

   // Get first available user agent message id
   if (!UpdateFirstFreeId(hdb, IDG_UA_MESSAGE, L"SELECT max(id) FROM user_agent_notifications"))
      success = false;

   // Get first available rack passive element id
   if (!UpdateFirstFreeId(hdb, IDG_RACK_ELEMENT, L"SELECT max(id) FROM rack_passive_elements"))
      success = false;

   // Get first available room passive element id
   if (!UpdateFirstFreeId(hdb, IDG_ROOM_ELEMENT, L"SELECT max(id) FROM room_passive_elements"))
      success = false;

   // Get first available physical link id
   if (!UpdateFirstFreeId(hdb, IDG_PHYSICAL_LINK, L"SELECT max(id) FROM physical_links"))
      success = false;

   // Get first available web service definition id
   if (!UpdateFirstFreeId(hdb, IDG_WEBSVC_DEFINITION, L"SELECT max(id) FROM websvc_definitions"))
      success = false;

   // Get first available NETCONF query definition id
   if (!UpdateFirstFreeId(hdb, IDG_NETCONF_QUERY, L"SELECT max(id) FROM netconf_queries"))
      success = false;

   // Get first available DCI retention policy id
   if (!UpdateFirstFreeId(hdb, IDG_RETENTION_POLICY, L"SELECT max(id) FROM dci_retention_policies"))
      success = false;

   // Get first available object category id
   if (!UpdateFirstFreeId(hdb, IDG_OBJECT_CATEGORY, L"SELECT max(id) FROM object_categories"))
      success = false;

   // Get first available geo area id
   if (!UpdateFirstFreeId(hdb, IDG_GEO_AREA, L"SELECT max(id) FROM geo_areas"))
      success = false;

   // Get first available SSH key id
   if (!UpdateFirstFreeId(hdb, IDG_SSH_KEY, L"SELECT max(id) FROM ssh_keys"))
      success = false;

   // Get first available object query id
   if (!UpdateFirstFreeId(hdb, IDG_OBJECT_QUERY, L"SELECT max(id) FROM object_queries"))
      success = false;

   // Get first available object in business service checks
   if (!UpdateFirstFreeId(hdb, IDG_BUSINESS_SERVICE_CHECK, L"SELECT max(id) FROM business_service_checks"))
      success = false;

   // Get first available object in business service downtime records
   if (!UpdateFirstFreeId(hdb, IDG_BUSINESS_SERVICE_RECORD, L"SELECT max(record_id) FROM business_service_downtime"))
      success = false;

   // Get first available object in maintenance journal entries
   if (!UpdateFirstFreeId(hdb, IDG_MAINTENANCE_JOURNAL, L"SELECT max(record_id) FROM maintenance_journal"))
      success = false;

   // Get first available authentication token id
   if (!UpdateFirstFreeId(hdb, IDG_AUTHTOKEN, L"SELECT max(id) FROM auth_tokens"))
      success = false;

   // Get first available package deployment job id
   id = ConfigReadULong(_T("FirstFreeDeploymentJobId"), s_freeIdTable[IDG_PACKAGE_DEPLOYMENT_JOB]);
   if (id > s_freeIdTable[IDG_PACKAGE_DEPLOYMENT_JOB])
      s_freeIdTable[IDG_PACKAGE_DEPLOYMENT_JOB] = id;
   if (!UpdateFirstFreeId(hdb, IDG_PACKAGE_DEPLOYMENT_JOB, L"SELECT max(id) FROM package_deployment_jobs"))
      success = false;

   // Get first available incident id
   if (!UpdateFirstFreeId(hdb, IDG_INCIDENT, L"SELECT max(id) FROM incidents"))
      success = false;

   // Get first available incident comment id
   if (!UpdateFirstFreeId(hdb, IDG_INCIDENT_COMMENT, L"SELECT max(id) FROM incident_comments"))
      success = false;

   // Get first available incident activity record id
   if (!UpdateFirstFreeId(hdb, IDG_INCIDENT_ACTIVITY, L"SELECT max(id) FROM incident_activity_log"))
      success = false;

   // Get first available storage class migration task id
   if (g_dbSyntax == DB_SYNTAX_TSDB)
   {
      if (!UpdateFirstFreeId(hdb, IDG_SC_MIGRATION_TASK, L"SELECT max(id) FROM dc_storage_class_migrations"))
         success = false;
   }

   // Get first available trusted device id
   if (!UpdateFirstFreeId(hdb, IDG_TRUSTED_DEVICE, L"SELECT max(id) FROM trusted_devices"))
      success = false;

   // Get first available connection history record id
   if (!UpdateFirstFreeId(hdb, IDG_CONNECTION_HISTORY, L"SELECT max(record_id) FROM connection_history"))
      success = false;

   // Get first available AI saved prompt id
   if (!UpdateFirstFreeId(hdb, IDG_AI_SAVED_PROMPT, L"SELECT max(id) FROM ai_saved_prompts"))
      success = false;

   // Get first available AI chat id. IDs of chats that were not saved are not reused after normal restart (clients
   // may still hold them) and while they are recorded as origin of AI memory entries and AI messages.
   id = ConfigReadULong(L"FirstFreeAIChatId", s_freeIdTable[IDG_AI_CHAT]);
   if (id > s_freeIdTable[IDG_AI_CHAT])
      s_freeIdTable[IDG_AI_CHAT] = id;
   if (!UpdateFirstFreeId(hdb, IDG_AI_CHAT, L"SELECT max(id) FROM ai_chats"))
      success = false;
   if (!UpdateFirstFreeId(hdb, IDG_AI_CHAT, L"SELECT max(source_id) FROM ai_memory WHERE source_type='C'"))
      success = false;
   if (!UpdateFirstFreeId(hdb, IDG_AI_CHAT, L"SELECT max(origin_id) FROM ai_messages WHERE origin_type='C'"))
      success = false;

   if (!LoadLastEventId(hdb))
      success = false;

   // ID groups for append-only log tables must start above records the
   // predecessor may still commit after this node has taken over the cluster
   // lease (see HAGetRecordIdGap)
   uint32_t recordIdGap = HAGetRecordIdGap();
   s_freeIdTable[IDG_ALARM] += recordIdGap;   // alarm rows are inserted by the lazy alarm writer, so they are in flight like log records
   s_freeIdTable[IDG_BUSINESS_SERVICE_RECORD] += recordIdGap;
   s_freeIdTable[IDG_MAINTENANCE_JOURNAL] += recordIdGap;
   s_freeIdTable[IDG_INCIDENT_ACTIVITY] += recordIdGap;
   s_freeIdTable[IDG_CONNECTION_HISTORY] += recordIdGap;

   DBConnectionPoolReleaseConnection(hdb);
   return success;
}

/**
 * Create unique ID
 */
uint32_t NXCORE_EXPORTABLE CreateUniqueId(int group)
{
   uint32_t id;
   s_mutexTableAccess.lock();
   if (s_freeIdTable[group] == s_idLimits[group])
   {
      id = 0;   // ID zero means _T("no unique ID available")
      nxlog_write(NXLOG_ERROR, L"Unable to assign unique ID to object in group \"%s\". You should perform database optimization to fix that.", s_groupNames[group]);
   }
   else
   {
      id = s_freeIdTable[group];
      s_freeIdTable[group]++;
   }
   s_mutexTableAccess.unlock();
   return id;
}

/**
 * Save first free data collection object ID using given database connection
 * (so it can be part of an ongoing transaction)
 */
bool SaveFirstFreeDCIId(DB_HANDLE hdb)
{
   s_mutexTableAccess.lock();
   uint32_t dciId = s_freeIdTable[IDG_ITEM];
   s_mutexTableAccess.unlock();
   return ConfigWriteUInt32(hdb, _T("FirstFreeDCIId"), dciId, true, false, true);
}

/**
 * Save current first free IDs
 */
void SaveCurrentFreeId()
{
   s_mutexTableAccess.lock();
   uint32_t objectId = s_freeIdTable[IDG_NETWORK_OBJECT];
   uint32_t dciId = s_freeIdTable[IDG_ITEM];
   uint32_t alarmId = s_freeIdTable[IDG_ALARM];
   uint32_t deploymentJobId = s_freeIdTable[IDG_PACKAGE_DEPLOYMENT_JOB];
   uint32_t aiChatId = s_freeIdTable[IDG_AI_CHAT];
   s_mutexTableAccess.unlock();

   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
   if (DBBegin(hdb))
   {
      ConfigWriteUInt32(hdb, _T("FirstFreeObjectId"), objectId, true, false, true);
      ConfigWriteUInt32(hdb, _T("FirstFreeDCIId"), dciId, true, false, true);
      ConfigWriteUInt32(hdb, _T("FirstFreeAlarmId"), alarmId, true, false, true);
      ConfigWriteUInt32(hdb, _T("FirstFreeDeploymentJobId"), deploymentJobId, true, false, true);
      ConfigWriteUInt32(hdb, L"FirstFreeAIChatId", aiChatId, true, false, true);
      ConfigWriteInt(hdb, _T("LastAuditRecordId"), GetLastAuditRecordId(), true, false, true);
      ConfigWriteInt64(hdb, _T("LastEventId"), GetLastEventId(), true, false, true);
      ConfigWriteInt64(hdb, _T("LastSNMPTrapId"), GetLastSnmpTrapId(), true, false, true);
      ConfigWriteUInt64(hdb, _T("FirstFreeSyslogId"), GetNextSyslogId(), true, false, true);
      ConfigWriteUInt64(hdb, _T("FirstFreeWinEventId"), GetNextWinEventId(), true, false, true);
      ConfigWriteUInt64(hdb, _T("FirstFreeOtelLogId"), GetNextOtelLogId(), true, false, true);
      ConfigWriteInt64(hdb, _T("LastActionExecutionLogRecordId"), GetLastActionExecutionLogId(), true, false, true);
      ConfigWriteInt64(hdb, _T("LastNotificationId"), GetLastNotificationId(), true, false, true);
      ConfigWriteUInt64(hdb, _T("LastAssetChangeLogRecordId"), GetLastAssetChangeLogId(), true, false, true);
      ConfigWriteInt64(hdb, _T("AITask.LastLogRecordId"), GetLastAITaskLogRecordId(), true, false, true);
      DBCommit(hdb);
   }
   DBConnectionPoolReleaseConnection(hdb);
}
