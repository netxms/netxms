/*
** NetXMS - Network Management System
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
** File: main.cpp
**
**/

#include "aitools.h"
#include <netxms-version.h>

AIToolResult F_AcknowledgeAlarm(json_t *arguments, uint32_t userId);
AIToolResult F_AddAlarmComment(json_t *arguments, uint32_t userId);
AIToolResult F_AddIncidentComment(json_t *arguments, uint32_t userId);
AIToolResult F_AlarmList(json_t *arguments, uint32_t userId);
AIToolResult F_GetAlarmDetails(json_t *arguments, uint32_t userId);
AIToolResult F_ResolveAlarm(json_t *arguments, uint32_t userId);
AIToolResult F_TerminateAlarm(json_t *arguments, uint32_t userId);
AIToolResult F_AssignIncident(json_t *arguments, uint32_t userId);
AIToolResult F_ClearNotificationChannelQueue(json_t *arguments, uint32_t userId);
AIToolResult F_CreateIncident(json_t *arguments, uint32_t userId);
AIToolResult F_CreateIncidentFromAlarms(json_t *arguments, uint32_t userId);
AIToolResult F_CreateMetric(json_t *arguments, uint32_t userId);
AIToolResult F_EditMetric(json_t *arguments, uint32_t userId);
AIToolResult F_DeleteMetric(json_t *arguments, uint32_t userId);
AIToolResult F_GetMetricDetails(json_t *arguments, uint32_t userId);
AIToolResult F_GetRetentionPolicies(json_t *arguments, uint32_t userId);
AIToolResult F_GetThresholds(json_t *arguments, uint32_t userId);
AIToolResult F_GetObjectThresholds(json_t *arguments, uint32_t userId);
AIToolResult F_AddThreshold(json_t *arguments, uint32_t userId);
AIToolResult F_EditThreshold(json_t *arguments, uint32_t userId);
AIToolResult F_DeleteThreshold(json_t *arguments, uint32_t userId);
AIToolResult F_EndMaintenance(json_t *arguments, uint32_t userId);
AIToolResult F_ExplainObjectStatus(json_t *arguments, uint32_t userId);
AIToolResult F_FindObjects(json_t *arguments, uint32_t userId);
AIToolResult F_ForcePoll(json_t *arguments, uint32_t userId);
AIToolResult F_ManageObject(json_t *arguments, uint32_t userId);
AIToolResult F_CreateEppRule(json_t *arguments, uint32_t userId);
AIToolResult F_CreateEventTemplate(json_t *arguments, uint32_t userId);
AIToolResult F_CreateServerAction(json_t *arguments, uint32_t userId);
AIToolResult F_DeleteEppRule(json_t *arguments, uint32_t userId);
AIToolResult F_DeleteEventTemplate(json_t *arguments, uint32_t userId);
AIToolResult F_DeleteServerAction(json_t *arguments, uint32_t userId);
AIToolResult F_DisableEppRule(json_t *arguments, uint32_t userId);
AIToolResult F_EnableEppRule(json_t *arguments, uint32_t userId);
AIToolResult F_GetEventProcessingAction(json_t *arguments, uint32_t userId);
AIToolResult F_GetEventProcessingActions(json_t *arguments, uint32_t userId);
AIToolResult F_GetEventProcessingPolicy(json_t *arguments, uint32_t userId);
AIToolResult F_GetEventTemplate(json_t *arguments, uint32_t userId);
AIToolResult F_ModifyEppRule(json_t *arguments, uint32_t userId);
AIToolResult F_ModifyEventTemplate(json_t *arguments, uint32_t userId);
AIToolResult F_ModifyServerAction(json_t *arguments, uint32_t userId);
AIToolResult F_MoveEppRule(json_t *arguments, uint32_t userId);
AIToolResult F_GetHistoricalData(json_t *arguments, uint32_t userId);
AIToolResult F_GetIncidentDetails(json_t *arguments, uint32_t userId);
AIToolResult F_GetIncidentHistory(json_t *arguments, uint32_t userId);
AIToolResult F_GetIncidentRelatedEvents(json_t *arguments, uint32_t userId);
AIToolResult F_GetIncidentTopologyContext(json_t *arguments, uint32_t userId);
AIToolResult F_GetOpenIncidents(json_t *arguments, uint32_t userId);
AIToolResult F_LinkAlarmToIncident(json_t *arguments, uint32_t userId);
AIToolResult F_LinkAlarmsToIncident(json_t *arguments, uint32_t userId);
AIToolResult F_GetMetrics(json_t *arguments, uint32_t userId);
AIToolResult F_GetNodeHardwareComponents(json_t *arguments, uint32_t userId);
AIToolResult F_GetNodeInterfaces(json_t *arguments, uint32_t userId);
AIToolResult F_GetNodeSoftwarePackages(json_t *arguments, uint32_t userId);
AIToolResult F_GetNotificationChannels(json_t *arguments, uint32_t userId);
AIToolResult F_GetNodeTrafficContext(json_t *arguments, uint32_t userId);
AIToolResult F_GetNodeTrafficL7Breakdown(json_t *arguments, uint32_t userId);
AIToolResult F_GetNodeTrafficPeers(json_t *arguments, uint32_t userId);
AIToolResult F_GetObservationPointActiveHosts(json_t *arguments, uint32_t userId);
AIToolResult F_GetObservationPointDSCPBreakdown(json_t *arguments, uint32_t userId);
AIToolResult F_GetObservationPointL7Breakdown(json_t *arguments, uint32_t userId);
AIToolResult F_GetObservationPointStatistics(json_t *arguments, uint32_t userId);
AIToolResult F_GetObservationPointTopTalkers(json_t *arguments, uint32_t userId);
AIToolResult F_GetObservationPoints(json_t *arguments, uint32_t userId);
AIToolResult F_GetTrafficObservers(json_t *arguments, uint32_t userId);
AIToolResult F_GetObject(json_t *arguments, uint32_t userId);
AIToolResult F_GetObjectTimeline(json_t *arguments, uint32_t userId);
AIToolResult F_GetFacilityKpi(json_t *arguments, uint32_t userId);
AIToolResult F_GetKpiGapMap(json_t *arguments, uint32_t userId);
AIToolResult F_GetKpiConfiguration(json_t *arguments, uint32_t userId);
AIToolResult F_FindKpiMeterCandidates(json_t *arguments, uint32_t userId);
AIToolResult F_BindKpiMeters(json_t *arguments, uint32_t userId);
AIToolResult F_SetKpiMeteringProfile(json_t *arguments, uint32_t userId);
AIToolResult F_SetKpiDeclaration(json_t *arguments, uint32_t userId);
AIToolResult F_AddKpiProxy(json_t *arguments, uint32_t userId);
AIToolResult F_SupersedeKpiProxy(json_t *arguments, uint32_t userId);
AIToolResult F_EndKpiProxy(json_t *arguments, uint32_t userId);
AIToolResult F_SetKpiComputationProvider(json_t *arguments, uint32_t userId);
AIToolResult F_ComputeKpiDays(json_t *arguments, uint32_t userId);
AIToolResult F_RecomputeKpiDays(json_t *arguments, uint32_t userId);
AIToolResult F_GetNodeHealth(json_t *arguments, uint32_t userId);
AIToolResult F_CheckConnectivity(json_t *arguments, uint32_t userId);
AIToolResult F_SendNotification(json_t *arguments, uint32_t userId);
AIToolResult F_SetInterfaceExpectedState(json_t *arguments, uint32_t userId);
AIToolResult F_SNMPWalk(json_t *arguments, uint32_t userId);
AIToolResult F_SNMPRead(json_t *arguments, uint32_t userId);
AIToolResult F_StartMaintenance(json_t *arguments, uint32_t userId);
AIToolResult F_SuggestIncidentAssignee(json_t *arguments, uint32_t userId);
AIToolResult F_UnmanageObject(json_t *arguments, uint32_t userId);
AIToolResult F_ListLogs(json_t *arguments, uint32_t userId);
AIToolResult F_GetLogSchema(json_t *arguments, uint32_t userId);
AIToolResult F_SearchLog(json_t *arguments, uint32_t userId);
AIToolResult F_SearchSyslog(json_t *arguments, uint32_t userId);
AIToolResult F_SearchWindowsEvents(json_t *arguments, uint32_t userId);
AIToolResult F_SearchSnmpTraps(json_t *arguments, uint32_t userId);
AIToolResult F_SearchEvents(json_t *arguments, uint32_t userId);
AIToolResult F_GetLogStatistics(json_t *arguments, uint32_t userId);
AIToolResult F_CorrelateLogs(json_t *arguments, uint32_t userId);
AIToolResult F_AnalyzeLogPatterns(json_t *arguments, uint32_t userId);
AIToolResult F_GetBackupStatus(json_t *arguments, uint32_t userId);
AIToolResult F_GetBackupList(json_t *arguments, uint32_t userId);
AIToolResult F_GetBackupContent(json_t *arguments, uint32_t userId);
AIToolResult F_StartBackup(json_t *arguments, uint32_t userId);
AIToolResult F_CompareBackups(json_t *arguments, uint32_t userId);
AIToolResult F_ListDashboardElementTypes(json_t *arguments, uint32_t userId);
AIToolResult F_DescribeDashboardElementType(json_t *arguments, uint32_t userId);
AIToolResult F_ListObjectTools(json_t *arguments, uint32_t userId);
AIToolResult F_CreateDashboard(json_t *arguments, uint32_t userId);
AIToolResult F_GetDashboard(json_t *arguments, uint32_t userId);
AIToolResult F_UpdateDashboard(json_t *arguments, uint32_t userId);
AIToolResult F_AddDashboardElement(json_t *arguments, uint32_t userId);
AIToolResult F_UpdateDashboardElement(json_t *arguments, uint32_t userId);
AIToolResult F_RemoveDashboardElement(json_t *arguments, uint32_t userId);
AIToolResult F_MoveDashboardElement(json_t *arguments, uint32_t userId);
AIToolResult F_ListWebServices(json_t *arguments, uint32_t userId);
AIToolResult F_GetWebService(json_t *arguments, uint32_t userId);
AIToolResult F_QueryWebService(json_t *arguments, uint32_t userId);
AIToolResult F_TestWebServicePath(json_t *arguments, uint32_t userId);
AIToolResult F_CreateWebService(json_t *arguments, uint32_t userId);
AIToolResult F_UpdateWebService(json_t *arguments, uint32_t userId);

/**
 * Module metadata
 */
DEFINE_MODULE_METADATA("AITOOLS", "Raden Solutions", NETXMS_VERSION_STRING_A, NETXMS_BUILD_TAG_A)

/**
 * Create tool list
 */
static void CreateAIToolList()
{
   RegisterAITool(
      "alarm-list",
      "Get list of active alarms (alerts) for monitored devices, including each alarm's numeric ID (needed by the alarm-management skill to act on it). Each alarm represents an outstanding problem or condition worth operator attention. Device in this context could mean anything related to IT infrastructure: switch, router, server, workstation, ATM, POS, terminal, printer, scanner, UPS, sensor of any kind.",
      {
         { "object", "optional name or ID of node, device, server, workstation, or container or group of them" },
         { "state", "optional state filter: 'active' (outstanding + acknowledged, the default), 'outstanding', 'acknowledged', 'resolved', or 'all'" }
      },
      F_AlarmList, AI_TOOL_READ_ONLY);
   RegisterAITool(
      "clear-notification-queue",
      "Clear notification channel's queue",
      {
         { "channel", "notification channel name (mandatory)" }
      },
      F_ClearNotificationChannelQueue, AI_TOOL_DESTRUCTIVE);
   RegisterAITool(
      "explain-object-status",
      "Get detailed list of factors that contributed to the current status of an object (node, device, server, workstation, container, etc.).",
      {
         { "object", "mandatory name or ID of an object" }
      },
      F_ExplainObjectStatus, AI_TOOL_READ_ONLY);
   RegisterAITool(
      "find-objects",
      "Find objects by name, IP address, class, parent object, or zone. At least one search criteria should be set.",
      {
         { "name", "optional part of object name or alias" },
         { "ipAddress", "optional IP address assigned to object" },
         { "classes", "optional array of object classes to search (node, interface, container, etc.)", "array", "string" },
         { "parentId", "optional ID of parent object (container or group)", "integer" },
         { "zoneUIN", "optional zone UIN", "integer" }
      },
      F_FindObjects, AI_TOOL_READ_ONLY);
   RegisterAITool(
      "force-poll",
      "Trigger an immediate poll on a monitored object instead of waiting for the next scheduled poll. "
      "Use when fresh state is needed right now — e.g. after a device was fixed or reconfigured, to "
      "refresh status, capabilities, interfaces, or topology. Polls run asynchronously by default; set "
      "wait=true to block until the poll completes (or timeoutSeconds elapses) and receive the poll's "
      "diagnostic output. The poll type must match the object class: 'status'/'configuration' work for "
      "most monitored objects, 'configuration-full' (configuration poll with full capability re-check, "
      "requires modify access), 'interface-names', 'topology', 'routing-table' and 'discovery' for nodes, "
      "'autobind' for containers/templates/maps/network maps, 'instance-discovery' for data collection "
      "owners, 'map-update' for network maps.",
      {
         { "object", "name or ID of the object to poll (mandatory)" },
         { "pollType", "one of: status, configuration, configuration-full, instance-discovery, interface-names, topology, routing-table, discovery, autobind, map-update (mandatory)" },
         { "wait", "if true, block until the poll completes or timeoutSeconds elapses, returning captured poller output (default: false)", "boolean" },
         { "timeoutSeconds", "max seconds to wait when wait=true; clamped to [1, 300] (default: 30)", "integer" }
      },
      F_ForcePoll);
   RegisterAITool(
      "get-notification-channels",
      "Get list of configured notification channels",
      {},
      F_GetNotificationChannels, AI_TOOL_READ_ONLY);
   RegisterAITool(
      "get-object",
      "Find object by its name or ID",
      {
         { "object", "mandatory name or ID of an object (node, device, server, workstation, container, etc.)" }
      },
      F_GetObject, AI_TOOL_READ_ONLY);
   RegisterAITool(
      "get-object-timeline",
      "Get one chronological stream of everything that happened to a single object (node, device, sensor, etc.) within a time window. "
      "Use this as the first step when investigating what happened to a specific object, e.g. 'why did this node go down', "
      "'what changed before the problem started', or when building an incident narrative. "
      "Categories: 'event' (other logged events), 'threshold' (DCI threshold activation/deactivation), "
      "'reachability' (agent/SNMP/ICMP/SSH/Modbus/BACnet/EtherNet-IP unreachable/OK, node down/up/unreachable), "
      "'maintenance' (maintenance mode entered/left, maintenance journal entries), "
      "'software' (installed/updated/removed packages as detected by configuration poll - timestamp is when the change was detected, not when it happened), "
      "'alarm' (alarm creation and state changes), 'audit' (configuration changes made to the object), "
      "'deployment' (package deployment jobs started from NetXMS); server modules can add more categories - "
      "every available category is listed in the 'categories' section of the result. "
      "Each category is limited separately; when a category is truncated, the most recent records are kept and 'completeFrom' "
      "tells from which time that category is complete - narrow the window or filter categories to see older records. "
      "Categories where some or all sources were hidden because the user lacks access rights are marked with 'accessDenied'; "
      "records returned in such a category come from the sources the user can see. "
      "Limitations: alarm history is only available until terminated alarms are removed by housekeeping, "
      "and events configured not to be written to the event log never appear.",
      {
         { "object", "mandatory name or ID of an object" },
         { "time_from", "start of the window: ISO 8601 timestamp, UNIX time, or relative like '-6h', '-2d' (default: 24 hours before time_to)" },
         { "time_to", "end of the window, same formats as time_from (default: now)" },
         { "categories", "optional list of categories to include (default: all)", "array", "string" },
         { "min_severity", "minimum severity for the generic 'event' category only: normal, warning, minor, major, critical (default: normal)" },
         { "limit_per_category", "maximum number of records per category, 1-200 (default: 50)", "integer" }
      },
      F_GetObjectTimeline, AI_TOOL_READ_ONLY);
   RegisterAITool(
      "get-facility-kpi",
      "Get energy KPIs of a data centre facility (EED indicators PUE, WUE, ERF, REF, LEEF) for a window of facility-local days: "
      "state of the KPI engine (selected computation provider, reason the facility is not processed, last computed and settled days, "
      "annual snapshot state of each reporting year) and the window derived from stored daily records and the energy attribute ledger - "
      "component totals with quality and completeness, regulatory quantities, KPIs with bounds or the reason they are undefined, "
      "indicative PUE/WUE rating classes, IT energy measurement basis, ledger contributions, and carbon emissions with "
      "carbon usage effectiveness (CUE) derived with emission factors declared for the facility. "
      "Days before entry of the facility into operation are left out. Use get-kpi-gap-map to find out why data is missing.",
      {
         { "object", "mandatory name or ID of a facility" },
         { "from", "first facility-local day as YYYY-MM-DD (default: January 1 of the year of the last day)" },
         { "to", "last facility-local day as YYYY-MM-DD (default: yesterday); the window is at most one year" },
         { "definitionSet", "ID of regulatory definition set (default: set in force for the year of the last day)" }
      },
      F_GetFacilityKpi, AI_TOOL_READ_ONLY);
   RegisterAITool(
      "get-kpi-gap-map",
      "Get gap map of a data centre facility for a window of facility-local days: what energy KPI computation has and lacks. "
      "Includes engine state and per-day record quality with computation diagnostics, every slot of the metering profile with "
      "its stored and effective state and summing level, bound DCIs with sample presence and warnings, rejected DCI bindings with reasons, "
      "static proxy declarations in force, context slots and model parameters needed by the computation provider, "
      "achieved IT energy measurement basis, energy attribute ledger entries with qualification, "
      "reportable data points of the definition set and whether each is satisfied, annual snapshot state and missing facility declarations. "
      "Bindings on objects the user cannot read are reduced to IDs.",
      {
         { "object", "mandatory name or ID of a facility" },
         { "from", "first facility-local day as YYYY-MM-DD (default: January 1 of the year of the last day)" },
         { "to", "last facility-local day as YYYY-MM-DD (default: yesterday); the window is at most one year and must not start in the future" }
      },
      F_GetKpiGapMap, AI_TOOL_READ_ONLY);
   RegisterAITool(
      "get-node-health",
      "Get one-call OS-level health snapshot of a node (server, workstation, VM) with pre-evaluated findings. "
      "Use this to answer 'is this host itself healthy?' - before drilling into individual metrics. "
      "The 'findings' array lists detected problems (e.g. filesystem almost full, swap in use, failed service, clock offset, "
      "recent reboot, interface errors, agent problems) with severity 'critical', 'warning' or 'info'; an empty array means no problems were detected. "
      "Raw sections follow: cpu, memory, disks, uptime, services (failed or automatic-but-stopped), topProcesses (by memory and by CPU), "
      "interfaces (error and drop counters), clock (offset from server time), agentProblems. "
      "Data is read live from the NetXMS agent, or from SNMP HOST-RESOURCES-MIB and IF-MIB for nodes without agent "
      "or when the agent is not reachable (services, processes, clock and agent problems are then not available). "
      "Interface error rates come from existing error/discard DCIs when they are collected, otherwise from two live samples a few seconds apart; "
      "the call therefore takes at least 3 seconds. "
      "Sections that could not be read contain 'error' with data collection error name (e.g. NOT_SUPPORTED, COMM_ERROR). "
      "If the node cannot be reached at all, last collected values of OS health DCIs are returned in 'dciLastValues' instead. "
      "Not for status calculation (use explain-object-status), DCI values (use get-metrics) or interface link state (use get-node-interfaces).",
      {
         { "object", "mandatory name or ID of a node" },
         { "top", "number of top processes to return in each ranking, 1-50 (default: 5)", "integer" }
      },
      F_GetNodeHealth, AI_TOOL_READ_ONLY);
   RegisterAITool(
      "check-connectivity",
      "Run live reachability test to a single target host from a node with NetXMS agent or from the NetXMS server itself, "
      "and report DNS resolution, ICMP ping and TCP connect or protocol check results in one call. "
      "Use this to answer 'is it the network, DNS or the service?' - it sends real packets, unlike topology-based path analysis. "
      "Run once without 'from' and once with 'from' to compare server-origin and node-origin results. "
      "Host name targets are resolved both at server and at source ('resolvedAtServer', 'resolvedAtSource'); address resolved at source is tested. "
      "Object targets are tested on their primary IP address. "
      "Protocol checks other than plain TCP connect are performed only from nodes (netsvc subagent); from server only TCP connect is done. "
      "Field 'verdict' is one of: reachable, host-unreachable, port-closed, protocol-error (port open but TLS handshake or protocol response failed), "
      "dns-failure, source-cannot-test (source agent not reachable or ping/netsvc subagent not loaded - this says nothing about the target). "
      "ICMP may be filtered, so host-unreachable with only ICMP tested is not conclusive.",
      {
         { "target", "mandatory target: object name or ID, host name, or IP address" },
         { "from", "name or ID of a node with NetXMS agent to run checks from (default: NetXMS server)" },
         { "port", "TCP port to test (default: protocol's well-known port; mandatory for protocol tcp)", "integer" },
         { "protocol", "protocol check: tcp (default when port is given), ssh, telnet, http, https, tls; without port and protocol only ICMP is tested" }
      },
      F_CheckConnectivity, AI_TOOL_READ_ONLY);
   RegisterAITool(
      "send-notification",
      "Send notification to given recipient using one of configured notification channels.",
      {
         { "channel", "notification channel name (mandatory)" },
         { "message", "notification message text (mandatory)" },
         { "recipient", "recipient address (mandatory)" },
         { "subject", "notification subject (optional)" }
      },
      F_SendNotification);
   RegisterAITool(
      "operational-status",
      "Composite triage view of what is currently broken in the monitored infrastructure: down/critical nodes, "
      "active alarms grouped by source object, recent critical events, and DCIs with detected anomalies — all in a single call. "
      "Use this when the operator asks 'what's broken', 'anything on fire', 'how does it look', or starts "
      "shift/incident triage. Defaults exclude objects in maintenance mode and administratively unmanaged objects. "
      "With the 'since' parameter the view becomes a delta: only nodes that went down, alarms created or changed, "
      "and events raised since that time are reported (anomalies always reflect current state) — use this for "
      "periodic re-checks to see what changed since the previous check. "
      "To act on a specific alarm afterwards, use the alarm-management skill with the alarm IDs returned by this tool.",
      {
         { "detail", "response detail level: 'summary' (counts plus a few representative samples per section) or 'full' (per-section structured list, capped). Default: 'summary'" },
         { "min_severity", "minimum severity to include: 'critical', 'major', 'minor', 'warning'. Default: 'major' (i.e. critical + major)" },
         { "scope", "optional name or ID of an object (container, zone, single device) to limit the view to that subtree. Default: whole infrastructure visible to user" },
         { "since", "optional timestamp; report only changes at or after this time (delta mode). Also sets the start of the 'recent events' window, overriding event_window_minutes" },
         { "event_window_minutes", "time window for the 'recent events' section, in minutes. Clamped to [5, 1440]. Default: 60. Ignored when 'since' is set", "integer" },
         { "dci_tag", "optional glob pattern; limit the DCI anomalies section to DCIs whose user tag matches the pattern" },
         { "include_quiet", "if true, also include objects in maintenance mode and administratively unmanaged objects. Default: false", "boolean" }
      },
      F_OperationalStatus, AI_TOOL_READ_ONLY);
   RegisterAITool(
      "server-stats",
      "Get stats (basic internal performance metrics like number of objects, nodes, sensors, interfaces, metrics, data collection items) of NetXMS server itself.",
      {},
      [] (json_t *arguments, uint32_t userId) -> AIToolResult
      {
         return JsonToString(GetServerStats());
      }, AI_TOOL_READ_ONLY);
   RegisterAITool(
      "snmp-read",
      "Read SNMP variable from given node",
      {
         { "object", "name or ID of a node" },
         { "oid", "SNMP OID of the variable to read" },
         { "snmp_agent", "optional name of additional SNMP agent configured on the node (primary SNMP agent is used if omitted)" }
      },
      F_SNMPRead, AI_TOOL_READ_ONLY);
   RegisterAITool(
      "snmp-walk",
      "Walk SNMP MIB from given node. Returns walked variables and flag indicating that walk was stopped because the limit was reached.",
      {
          { "object", "name or ID of a node" },
          { "oid", "SNMP OID to start walk from" },
          { "limit", "maximum number of variables to return (default: 1000)", "integer" },
          { "snmp_agent", "optional name of additional SNMP agent configured on the node (primary SNMP agent is used if omitted)" }
      },
      F_SNMPWalk, AI_TOOL_READ_ONLY);
}

/**
 * Create skill list
 */
static void CreateAISkillList()
{
   RegisterAISkill(
      "alarm-management",
      "Provides alarm lifecycle management for NetXMS. Use this skill to acknowledge, resolve, and terminate alarms (alerts), add operator comments, and inspect full alarm details including comment history and related events. Essential for alert triage, incident response, on-call workflows, and clearing stale or resolved alarms. To get a list of active alarms (with their IDs) use the alarm-list tool; this skill provides the actions you take on those alarms.",
      "@alarm-management.md",
      {
         AITool(
            "get-alarm-details",
            "Get full details of a single active alarm: state, severity, source object and its status, timestamps, repeat count, helpdesk linkage, the originating EPP rule, the complete operator comment history, and recent related events. Use this before acting on an alarm to understand its context. Terminated alarms are not retained in the active list and cannot be retrieved here.",
            {
               { "alarm", "numeric alarm ID (mandatory)", "integer" }
            },
            F_GetAlarmDetails, AI_TOOL_READ_ONLY),
         AITool(
            "acknowledge-alarm",
            "Acknowledge one or more alarms, signaling that an operator is aware of the condition. Only alarms in the outstanding state can be acknowledged. Returns a per-alarm result with success/failure for each ID.",
            {
               { "alarms", "array of alarm IDs to acknowledge (mandatory)", "array", "integer" },
               { "sticky", "if true, the alarm stays acknowledged even if the originating condition repeats (default: false)", "boolean" },
               { "timeout_minutes", "for a sticky acknowledgment, automatically revert the alarm to outstanding after this many minutes unless it was resolved (optional; ignored unless sticky is true; 0 = no timeout)", "integer" },
               { "include_subordinates", "also apply to subordinate (child) alarms grouped under each alarm (default: true)", "boolean" }
            },
            F_AcknowledgeAlarm),
         AITool(
            "resolve-alarm",
            "Resolve one or more alarms. A resolved alarm remains in the active alarm list and will be re-activated automatically if the originating condition occurs again. Use this when the underlying problem has been fixed. Returns a per-alarm result.",
            {
               { "alarms", "array of alarm IDs to resolve (mandatory)", "array", "integer" },
               { "include_subordinates", "also apply to subordinate (child) alarms grouped under each alarm (default: true)", "boolean" }
            },
            F_ResolveAlarm),
         AITool(
            "terminate-alarm",
            "Terminate one or more alarms, removing them from the active alarm list. The alarm will not reappear unless it is raised again. Use this to clear stale alarms or alarms that no longer apply. An alarm that is open in an external helpdesk system cannot be terminated until the helpdesk issue is closed. Returns a per-alarm result.",
            {
               { "alarms", "array of alarm IDs to terminate (mandatory)", "array", "integer" },
               { "include_subordinates", "also apply to subordinate (child) alarms grouped under each alarm (default: true)", "boolean" }
            },
            F_TerminateAlarm, AI_TOOL_DESTRUCTIVE),
         AITool(
            "add-alarm-comment",
            "Add an operator comment to an alarm to document analysis findings, actions taken, or context for other operators. The comment is appended to the alarm's comment history.",
            {
               { "alarm", "numeric alarm ID (mandatory)", "integer" },
               { "text", "comment text (mandatory)" }
            },
            F_AddAlarmComment)
      }
   );

   RegisterAISkill(
      "data-collection",
      "Provides comprehensive data collection management capabilities for NetXMS monitored infrastructure. Use this skill to create, edit, and delete metrics, configure thresholds, monitor current values, analyze performance data, analyze historical data, detect trends and anomalies, and optimize performance monitoring across your IT environment. Essential for performance analysis, capacity planning, resource utilization monitoring, and troubleshooting performance issues.",
      "@data-collection.md",
      {
         AITool(
            "create-metric",
            "Create new data collection item (metric) for given object (node, device, server, etc.).",
            {
               { "object", "name or ID of an object (mandatory)" },
               { "metric", "name of the metric to create (mandatory, meaning depends on the origin: metric name for agent, OID for SNMP, script name for script, \"<web service definition name>:<data extraction path>\" for websvc)" },
               { "description", "optional metric description, if not provided then name will be used" },
               { "origin", "data collection origin: agent, snmp, script, ssh, push, websvc, driver, mqtt, modbus, bacnet, internal, winperf, smclp, ethernetip, cloud, otlp, trafficobserver, netconf, computed (default: agent)" },
               { "dataType", "data type: int32, uint32, int64, uint64, counter32, counter64, float, string (default: string)" },
               { "pollingInterval", "polling interval in seconds (optional, uses system default if not specified)" },
               { "retentionTime", "custom retention time in days (optional, cannot be combined with retentionPolicy; retention policy \"default\" is used if neither is specified)" },
               { "retentionPolicy", "name of retention policy (optional, see get-retention-policies)" },
               { "deltaCalculation", "delta calculation: none, simple, averagePerSecond, averagePerMinute (default: none)" },
               { "sampleCount", "number of samples for threshold functions (default: 1)", "integer" },
               { "multiplier", "value multiplier (default: 0)", "integer" },
               { "unitName", "unit name for display (optional)" },
               { "transformationScript", "NXSL transformation script source code (optional)" },
               { "status", "status: active, disabled (default: active)" },
               { "anomalyDetection", "anomaly detection: none, enabled, tuned (enabled, with detection settings tuned by LLM) (default: none); cannot be enabled together with storeChangesOnly" },
               { "anomalyDetectionSettings", "anomaly detection settings (optional, defaults are used for omitted elements): object with any of sensitivity (allowed deviation from expected value in standard deviations, default 3.5, lower value reports more anomalies), direction (deviations to report: both, up, down; default both), mode (auto, value, rate; default auto, rate checks rate of change and is for values that only grow or only shrink), minTrainingDays (days of data needed before values are checked, 1 to 30, default 7), hardBounds ({min, max}, value outside is always an anomaly), detector ({k, h}, slack and decision threshold of level shift detection, defaults 1 and 5)", "object" },
               { "comments", "notes or comments about the metric (optional)" },
               { "userTag", "user-defined tag for categorization (optional)" },
               { "sourceNode", "name or ID of source (proxy) node or sensor for data collection (optional)" },
               { "snmpPort", "custom SNMP port (optional, uses node default if not set)", "integer" },
               { "showOnObjectTooltip", "show value in object tooltip (optional, boolean)", "boolean" },
               { "showInObjectOverview", "show value in object overview (optional, boolean)", "boolean" },
               { "calculateNodeStatus", "use for node status calculation (optional, boolean)", "boolean" },
               { "storeChangesOnly", "store only changed values (optional, boolean); cannot be used together with anomaly detection", "boolean" },
               { "hideOnLastValuesPage", "hide from last values page (optional, boolean)", "boolean" }
            },
            F_CreateMetric),
         AITool(
            "edit-metric",
            "Edit existing data collection item (metric) properties. Only specified properties are changed, others remain unchanged. Use get-metric-details first to see current configuration.",
            {
               { "object", "name or ID of an object (mandatory)" },
               { "metric", "name or ID of the metric to edit (mandatory)" },
               { "name", "new metric name (optional, renames the metric)" },
               { "description", "new metric description (optional)" },
               { "origin", "new data collection origin: agent, snmp, script, ssh, push, websvc, driver, mqtt, modbus, bacnet, internal, winperf, smclp, ethernetip, cloud, otlp, trafficobserver, netconf, computed (optional)" },
               { "dataType", "new data type: int32, uint32, int64, uint64, counter32, counter64, float, string (optional)" },
               { "pollingInterval", "new polling interval in seconds (optional)" },
               { "retentionTime", "new custom retention time in days (optional, cannot be combined with retentionPolicy)" },
               { "retentionPolicy", "name of retention policy to use instead of custom retention time (optional, see get-retention-policies)" },
               { "deltaCalculation", "new delta calculation: none, simple, averagePerSecond, averagePerMinute (optional)" },
               { "sampleCount", "new number of samples for threshold functions (optional)", "integer" },
               { "multiplier", "new value multiplier (optional)", "integer" },
               { "unitName", "new unit name for display (optional)" },
               { "transformationScript", "new NXSL transformation script source code (optional)" },
               { "status", "new status: active, disabled (optional)" },
               { "anomalyDetection", "anomaly detection: none, enabled, tuned (enabled, with detection settings tuned by LLM) (optional); cannot be enabled for metric with storeChangesOnly or without storage of collected values" },
               { "anomalyDetectionSettings", "anomaly detection settings to change (optional, omitted elements keep current values, null resets element to default): object with any of sensitivity (allowed deviation from expected value in standard deviations, default 3.5, lower value reports more anomalies), direction (deviations to report: both, up, down), mode (auto, value, rate; rate checks rate of change and is for values that only grow or only shrink), minTrainingDays (days of data needed before values are checked, 1 to 30), hardBounds ({min, max}, value outside is always an anomaly), detector ({k, h}, slack and decision threshold of level shift detection)", "object" },
               { "comments", "new notes or comments (optional)" },
               { "userTag", "new user-defined tag (optional)" },
               { "systemTag", "new system tag (optional)" },
               { "sourceNode", "name or ID of source (proxy) node or sensor, or 'none' to clear (optional)" },
               { "snmpPort", "custom SNMP port, 0 to reset to default (optional)", "integer" },
               { "showOnObjectTooltip", "show value in object tooltip (optional, boolean)", "boolean" },
               { "showInObjectOverview", "show value in object overview (optional, boolean)", "boolean" },
               { "calculateNodeStatus", "use for node status calculation (optional, boolean)", "boolean" },
               { "storeChangesOnly", "store only changed values (optional, boolean); cannot be used together with anomaly detection", "boolean" },
               { "hideOnLastValuesPage", "hide from last values page (optional, boolean)", "boolean" },
               { "aggregateOnCluster", "aggregate on cluster (optional, boolean)", "boolean" }
            },
            F_EditMetric),
         AITool(
            "delete-metric",
            "Delete a data collection item (metric) and its historical data.",
            {
               { "object", "name or ID of an object (mandatory)" },
               { "metric", "name or ID of the metric to delete (mandatory)" }
            },
            F_DeleteMetric, AI_TOOL_DESTRUCTIVE),
         AITool(
            "get-metric-details",
            "Get full configuration details of a single data collection item (metric), including all properties, flags, thresholds count, transformation script, anomaly detection settings and state (learning, training issues, result of last check, trained model), and metadata. Use this before editing a metric to see its current configuration.",
            {
               { "object", "name or ID of an object (mandatory)" },
               { "metric", "name or ID of the metric (mandatory)" }
            },
            F_GetMetricDetails, AI_TOOL_READ_ONLY),
         AITool(
            "get-metrics",
            "Get data collection items (metrics) and their current values for given object",
            {
               { "object", "name or ID of an object (node, device, server, workstation, container, etc.)" },
               { "filter", "optional filter to select specific metrics by name or description (partial match, case insensitive)" }
            },
            F_GetMetrics, AI_TOOL_READ_ONLY),
         AITool(
            "get-retention-policies",
            "Get named data retention policies with raw data, hourly aggregate and daily aggregate retention time in days. Metrics with retention policy keep data as long as their policy says; policy \"default\" is used by metrics without explicit retention settings.",
            {},
            F_GetRetentionPolicies, AI_TOOL_READ_ONLY),
         AITool(
            "get-historical-data",
            "Get historical time series data for analysis and anomaly detection. Returns data points with timestamps and values for specified time period.",
            {
               { "object", "name or ID of an object (mandatory)" },
               { "metric", "name of the metric/DCI to analyze (mandatory)" },
               { "timeFrom", "start time as string: ISO 8601 (server local time unless Z or UTC offset is given), UNIX timestamp, or relative like '-60' (minutes ago), '-2h', '-7d' (default: -1440, i.e. last 24 hours)" },
               { "timeTo", "end time as string in the same formats as timeFrom (optional, defaults to now)" },
               { "maxDataPoints", "optional maximum number of data points to return; if set, data will be aggregated into time buckets with min/max/avg values; default is 500; set to 0 for raw data", "integer" }
            },
            F_GetHistoricalData, AI_TOOL_READ_ONLY),
         AITool(
            "get-thresholds",
            "Get all thresholds configured on a data collection item (metric).",
            {
               { "object", "name or ID of an object (mandatory)" },
               { "metric", "name or ID of the metric (mandatory)" }
            },
            F_GetThresholds, AI_TOOL_READ_ONLY),
         AITool(
            "get-object-thresholds",
            "Get all thresholds configured across every data collection item and table on an object (node, device, etc.) in a single call. Returns one row per threshold with the data collection item name and ID, threshold ID, condition, and the names of the events generated on activation and deactivation. Use this to answer questions like which events can be generated from thresholds on a given node.",
            {
               { "object", "name or ID of an object (mandatory)" }
            },
            F_GetObjectThresholds, AI_TOOL_READ_ONLY),
         AITool(
            "add-threshold",
            "Add a threshold to a data collection item for alerting when values exceed limits.",
            {
               { "object", "name or ID of an object (mandatory)" },
               { "metric", "name or ID of the metric (mandatory)" },
               { "value", "threshold value (mandatory)" },
               { "function", "function: last, average, sum, meanDeviation, absoluteDeviation, diff, error, script, anomaly (default: last)" },
               { "operation", "operation: less, lessOrEqual, equal, greaterOrEqual, greater, notEqual, like, notLike, iLike, iNotLike (default: greaterOrEqual)" },
               { "sampleCount", "number of samples for the function (default: 1)", "integer" },
               { "deactivationSampleCount", "number of consecutive non-matching polls before deactivation (default: 1)", "integer" },
               { "activationEvent", "event name or numeric code generated when threshold activates (default: SYS_THRESHOLD_REACHED)" },
               { "deactivationEvent", "event name or numeric code generated when threshold deactivates (default: SYS_THRESHOLD_REARMED)" },
               { "repeatInterval", "repeat interval in seconds, -1=default, 0=off (default: -1)", "integer" },
               { "regenerateOnValueChange", "regenerate activation event when value changes while threshold stays active (optional, boolean)", "boolean" },
               { "script", "NXSL script for script function (optional)" }
            },
            F_AddThreshold),
         AITool(
            "edit-threshold",
            "Edit an existing threshold on a data collection item. Only specified properties are changed; others (including runtime state) remain unchanged. Parameters mirror add-threshold. Use get-thresholds or get-object-thresholds first to find the threshold ID.",
            {
               { "object", "name or ID of an object (mandatory)" },
               { "metric", "name or ID of the metric (mandatory)" },
               { "thresholdId", "ID of the threshold to edit (mandatory)", "integer" },
               { "value", "new threshold value (optional)" },
               { "function", "new function: last, average, sum, meanDeviation, absoluteDeviation, diff, error, script, anomaly (optional)" },
               { "operation", "new operation: less, lessOrEqual, equal, greaterOrEqual, greater, notEqual, like, notLike, iLike, iNotLike (optional)" },
               { "sampleCount", "new number of samples for the function (optional)", "integer" },
               { "deactivationSampleCount", "new number of consecutive non-matching polls before deactivation (optional)", "integer" },
               { "activationEvent", "new event name or numeric code generated when threshold activates (optional)" },
               { "deactivationEvent", "new event name or numeric code generated when threshold deactivates (optional)" },
               { "repeatInterval", "new repeat interval in seconds, -1=default, 0=off (optional)", "integer" },
               { "regenerateOnValueChange", "regenerate activation event when value changes while threshold stays active (optional, boolean)", "boolean" },
               { "disabled", "disable or enable the threshold (optional, boolean)", "boolean" },
               { "script", "new NXSL script for script function, empty string to clear (optional)" }
            },
            F_EditThreshold),
         AITool(
            "delete-threshold",
            "Delete a threshold from a data collection item.",
            {
               { "object", "name or ID of an object (mandatory)" },
               { "metric", "name or ID of the metric (mandatory)" },
               { "thresholdId", "threshold ID to delete (mandatory)", "integer" }
            },
            F_DeleteThreshold, AI_TOOL_DESTRUCTIVE)
      }
   );

   RegisterAISkill(
      "event-processing",
      "Provides comprehensive event processing management capabilities for NetXMS. Use this skill to CREATE, MODIFY, and DELETE event templates, manage event processing policy (EPP), server-side actions, and understand how events flow through the system. Event templates define the structure of events (name, severity, message format). You can create new custom event templates, modify existing user-defined templates, or delete templates that are no longer needed. Events are generated by various sources (monitoring, SNMP traps, syslog, agents) and processed according to configured rules to generate alarms, send notifications, execute actions, or correlate related events.",
      "@event-processing.md",
      {
         AITool(
            "create-event-template",
            "Create a new event template. System will auto-assign event code >= 100000.",
            {
               { "name", "event template name (mandatory, alphanumeric with underscores)" },
               { "severity", "severity: normal, warning, minor, major, critical (mandatory)" },
               { "message", "message template with %1, %2 placeholders (mandatory)" },
               { "description", "detailed description (optional)" },
               { "tags", "comma-separated tags (optional)" }
            },
            F_CreateEventTemplate),
         AITool(
            "modify-event-template",
            "Modify a user-defined event template (code >= 100000).",
            {
               { "code", "event code (provide code or name)", "integer" },
               { "name", "event name (provide code or name)" },
               { "newName", "new name (optional)" },
               { "severity", "new severity (optional)" },
               { "message", "new message template (optional)" },
               { "description", "new description (optional)" },
               { "tags", "new tags (optional)" }
            },
            F_ModifyEventTemplate),
         AITool(
            "delete-event-template",
            "Delete a user-defined event template (code >= 100000).",
            {
               { "code", "event code (provide code or name)", "integer" },
               { "name", "event name (provide code or name)" }
            },
            F_DeleteEventTemplate, AI_TOOL_DESTRUCTIVE),
         AITool(
            "get-event-processing-action",
            "Get specific server-side action used in event processing by its ID. Server-side actions define operations that can be executed in response to events, such as sending notifications, executing commands, or running scripts.",
            {
               { "id", "action ID (numeric)", "integer" }
            },
            F_GetEventProcessingAction, AI_TOOL_READ_ONLY),
         AITool(
            "get-event-processing-actions",
            "Get list of server-side actions used in event processing. Server-side actions define operations that can be executed in response to events, such as sending notifications, executing commands, or running scripts.",
            {},
            F_GetEventProcessingActions, AI_TOOL_READ_ONLY),
         AITool(
            "get-event-template",
            "Get event template definition by code or name. Event templates define the structure and properties of events that can be generated in NetXMS.",
            {
               { "code", "event template code (numeric ID)", "integer" },
               { "name", "event template name (either code or name must be provided)" }
            },
            F_GetEventTemplate, AI_TOOL_READ_ONLY),
         AITool(
            "get-event-processing-policy",
            "Get the complete event processing policy configuration. The policy defines rules for how events are processed, including conditions, actions, and correlations. Every chain with its rules is in 'chains'; the main chain (the entry point of event processing) has ID 0.",
            {},
            F_GetEventProcessingPolicy, AI_TOOL_READ_ONLY),
         AITool(
            "create-epp-rule",
            "Create a new event processing policy rule in the main chain or in the chain given by 'chain'. Returns the created rule (with its assigned GUID) and the new chain version. Position the rule with after_guid / before_guid / position (default: append at end).",
            {
               { "after_guid", "place the new rule immediately after this rule GUID (optional)" },
               { "before_guid", "place the new rule immediately before this rule GUID (optional)" },
               { "position", "explicit position: 'first' or 'last' (default: 'last' if no after/before given)" },
               { "chain", "name or ID of the chain to create the rule in (optional; default: main chain)" },
               { "comments", "human-readable comments describing the rule (optional)" },
               { "events", "array of event codes or names that the rule matches (optional; empty = match any event)", "array", "string" },
               { "sources", "array of object IDs or names; rule applies to events from these objects (optional; empty = any source)", "array", "string" },
               { "source_exclusions", "array of object IDs or names to exclude (optional)", "array", "string" },
               { "match_severities", "array of severity names to match: info, warning, minor, major, critical (optional; absent = match all severities)", "array", "string" },
               { "negated_event_match", "if true, invert the event match (match events NOT in the list) (optional, default false)", "boolean" },
               { "negated_source_match", "if true, invert the source match (optional, default false)", "boolean" },
               { "time_frames", "array of {time, date} integer pairs (optional; format documented in skill md)", "array", "object" },
               { "filter_script", "NXSL filter script (optional)" },
               { "actions", "array of {id, timer_delay?, timer_key?, blocking_timer_key?, snooze_time?, active?}; id is action ID or name (optional)", "array", "object" },
               { "action_script", "NXSL action script (optional)" },
               { "timer_cancellations", "array of timer keys to cancel (optional)", "array", "string" },
               { "chain_calls", "array of chain names or IDs entered in this order when the rule matches (optional)", "array", "string" },
               { "stop_processing", "if true, stop EPP processing after this rule matches (optional, default false)", "boolean" },
               { "generate_alarm", "if true, generate an alarm on match (optional, default false)", "boolean" },
               { "alarm_severity", "alarm severity: info, warning, minor, major, critical, normal, 'same as event', resolve, terminate (optional)" },
               { "alarm_message", "alarm message template (optional)" },
               { "alarm_impact", "alarm impact text (optional)" },
               { "alarm_key", "alarm key for deduplication and resolve/terminate matching (optional)" },
               { "alarm_timeout", "alarm acknowledgment timeout in seconds (optional, 0 = no timeout)", "integer" },
               { "alarm_timeout_event", "event code or name to generate when alarm times out (optional)" },
               { "alarm_flap_count", "number of alarm terminations within flap detection window after which new alarm with same key is marked as flapping (optional, 0 = flap detection disabled)", "integer" },
               { "alarm_flap_window", "flap detection window in seconds (optional)", "integer" },
               { "alarm_categories", "array of alarm category IDs or names (optional)", "array", "string" },
               { "alarm_category_script", "name of library script that returns alarm category name or array of names; replaces alarm_categories when set (optional)" },
               { "create_incident", "if true, create an incident on match (optional, default false)", "boolean" },
               { "incident_delay", "incident creation delay in seconds (optional, 0 = immediate)", "integer" },
               { "incident_title", "incident title template (optional; defaults to alarm message)" },
               { "incident_description", "incident description template (optional)" },
               { "ai_analyze_incident", "if true, run AI analysis on created incident (optional, default false)", "boolean" },
               { "incident_ai_analysis_depth", "AI analysis depth: quick, standard, thorough (optional)" },
               { "incident_ai_prompt", "custom AI analysis instructions (optional)" },
               { "create_ticket", "if true, create helpdesk ticket on match (optional, default false)", "boolean" },
               { "terminate_by_regexp", "if true, treat alarm_key as a regexp when resolving/terminating (optional, default false)", "boolean" },
               { "start_downtime", "if true, start a downtime period on match (optional, default false)", "boolean" },
               { "end_downtime", "if true, end a downtime period on match (optional, default false)", "boolean" },
               { "downtime_tag", "downtime tag (optional)" },
               { "request_ai_comment", "if true, request AI-generated comment on alarm (optional, default false)", "boolean" },
               { "rca_script_name", "name of library script for root cause analysis (optional)" },
               { "ai_instructions", "instructions for AI assistant processing events matched by this rule (optional)" },
               { "pstorage_set", "object map of persistent storage keys to set on match: {key: value, ...} (optional)", "object" },
               { "pstorage_delete", "array of persistent storage keys to delete on match (optional)", "array", "string" },
               { "custom_attribute_set", "object map of custom attributes to set on the source object: {key: value, ...} (optional)", "object" },
               { "custom_attribute_delete", "array of custom attribute names to delete on the source object (optional)", "array", "string" }
            },
            F_CreateEppRule),
         AITool(
            "modify-epp-rule",
            "Modify an existing event processing policy rule. Only fields actually provided are changed - any field omitted is left unchanged. Use get-event-processing-policy first to find the rule GUID and review its current settings. The rule may belong to any chain.",
            {
               { "guid", "GUID of the rule to modify (mandatory)" },
               { "comments", "new comments (optional)" },
               { "events", "new event list (optional, replaces current)", "array", "string" },
               { "sources", "new source list (optional, replaces current)", "array", "string" },
               { "source_exclusions", "new source exclusions list (optional, replaces current)", "array", "string" },
               { "match_severities", "new severity match list (optional, replaces current)", "array", "string" },
               { "negated_event_match", "new negated-event-match flag (optional)", "boolean" },
               { "negated_source_match", "new negated-source-match flag (optional)", "boolean" },
               { "time_frames", "new time frames list (optional, replaces current)", "array", "object" },
               { "filter_script", "new NXSL filter script (optional; empty string clears)" },
               { "actions", "new actions list (optional, replaces current)", "array", "object" },
               { "action_script", "new NXSL action script (optional; empty string clears)" },
               { "timer_cancellations", "new timer cancellations list (optional, replaces current)", "array", "string" },
               { "chain_calls", "new list of chain names or IDs entered when the rule matches (optional, replaces current)", "array", "string" },
               { "stop_processing", "new stop_processing flag (optional)", "boolean" },
               { "generate_alarm", "new generate_alarm flag (optional)", "boolean" },
               { "alarm_severity", "new alarm severity (optional)" },
               { "alarm_message", "new alarm message (optional)" },
               { "alarm_impact", "new alarm impact (optional)" },
               { "alarm_key", "new alarm key (optional)" },
               { "alarm_timeout", "new alarm timeout in seconds (optional)", "integer" },
               { "alarm_timeout_event", "new alarm timeout event code or name (optional)" },
               { "alarm_flap_count", "new flap detection termination count (optional, 0 disables flap detection)", "integer" },
               { "alarm_flap_window", "new flap detection window in seconds (optional)", "integer" },
               { "alarm_categories", "new alarm categories list (optional, replaces current)", "array", "string" },
               { "alarm_category_script", "new alarm category script name (optional; empty string clears)" },
               { "create_incident", "new create_incident flag (optional)", "boolean" },
               { "incident_delay", "new incident delay in seconds (optional)", "integer" },
               { "incident_title", "new incident title (optional)" },
               { "incident_description", "new incident description (optional)" },
               { "ai_analyze_incident", "new ai_analyze_incident flag (optional)", "boolean" },
               { "incident_ai_analysis_depth", "new AI analysis depth (optional)" },
               { "incident_ai_prompt", "new AI analysis prompt (optional)" },
               { "create_ticket", "new create_ticket flag (optional)", "boolean" },
               { "terminate_by_regexp", "new terminate_by_regexp flag (optional)", "boolean" },
               { "start_downtime", "new start_downtime flag (optional)", "boolean" },
               { "end_downtime", "new end_downtime flag (optional)", "boolean" },
               { "downtime_tag", "new downtime tag (optional)" },
               { "request_ai_comment", "new request_ai_comment flag (optional)", "boolean" },
               { "rca_script_name", "new RCA script name (optional)" },
               { "ai_instructions", "new AI instructions (optional)" },
               { "pstorage_set", "new persistent storage set map (optional, replaces current)", "object" },
               { "pstorage_delete", "new persistent storage delete list (optional, replaces current)", "array", "string" },
               { "custom_attribute_set", "new custom attribute set map (optional, replaces current)", "object" },
               { "custom_attribute_delete", "new custom attribute delete list (optional, replaces current)", "array", "string" }
            },
            F_ModifyEppRule),
         AITool(
            "delete-epp-rule",
            "Delete an event processing policy rule. The rule may belong to any chain.",
            {
               { "guid", "GUID of the rule to delete (mandatory)" }
            },
            F_DeleteEppRule, AI_TOOL_DESTRUCTIVE),
         AITool(
            "enable-epp-rule",
            "Enable a previously disabled event processing policy rule. The rule may belong to any chain.",
            {
               { "guid", "GUID of the rule to enable (mandatory)" }
            },
            F_EnableEppRule),
         AITool(
            "disable-epp-rule",
            "Disable an event processing policy rule. The rule remains in the policy but is skipped during event processing. The rule may belong to any chain.",
            {
               { "guid", "GUID of the rule to disable (mandatory)" }
            },
            F_DisableEppRule),
         AITool(
            "move-epp-rule",
            "Move an event processing policy rule to a new position within its chain. Rules are evaluated top-to-bottom, so order can be functionally significant (especially with stop_processing).",
            {
               { "guid", "GUID of the rule to move (mandatory)" },
               { "after_guid", "place the rule immediately after this rule GUID (optional)" },
               { "before_guid", "place the rule immediately before this rule GUID (optional)" },
               { "position", "explicit position: 'first' or 'last' (optional)" }
            },
            F_MoveEppRule),
         AITool(
            "create-server-action",
            "Create a new server-side action that can be referenced from event processing rules. Action types: local_command (run shell command on server), agent_command (run command on monitored node via agent), ssh_command (run command via SSH), notification (send via configured notification channel), forward_event (forward event to another NetXMS server), nxsl_script (execute NXSL script).",
            {
               { "name", "unique action name (mandatory)" },
               { "type", "action type: local_command, agent_command, ssh_command, notification, forward_event, nxsl_script (optional, default local_command)" },
               { "disabled", "if true, action is created in disabled state (optional, default false)", "boolean" },
               { "recipient", "recipient address for notification, or destination server name for forward_event (optional)" },
               { "email_subject", "subject line for notification (optional)" },
               { "data", "command line text, NXSL source, or notification message body depending on type (optional)" },
               { "channel", "notification channel name (notification type only) (optional)" }
            },
            F_CreateServerAction),
         AITool(
            "modify-server-action",
            "Modify an existing server-side action. Only fields actually provided are changed.",
            {
               { "id", "action ID (mandatory)", "integer" },
               { "name", "new action name (optional)" },
               { "type", "new action type (optional)" },
               { "disabled", "new disabled flag (optional)", "boolean" },
               { "recipient", "new recipient address (optional)" },
               { "email_subject", "new email subject (optional)" },
               { "data", "new command line / script / body (optional)" },
               { "channel", "new notification channel name (optional)" }
            },
            F_ModifyServerAction),
         AITool(
            "delete-server-action",
            "Delete a server-side action. Refused if any event processing rule still references it - modify those rules first.",
            {
               { "id", "action ID (mandatory)", "integer" }
            },
            F_DeleteServerAction, AI_TOOL_DESTRUCTIVE)
      }
   );

   RegisterAISkill(
      "inventory",
      "Provides comprehensive inventory management capabilities for NetXMS monitored nodes, including hardware components, software packages, and network interfaces. Use this skill for asset discovery, compliance auditing, security assessment, change management, capacity planning, and troubleshooting system configurations.",
      "@inventory.md",
      {
         AITool(
            "get-node-hardware-components",
            "Get list of hardware components for given node (servers, workstations, network devices, etc.). Returns information about physical components like CPUs, memory modules, storage devices, power supplies, fans, etc.",
            {
               { "object", "name or ID of a node" }
            },
            F_GetNodeHardwareComponents, AI_TOOL_READ_ONLY),
         AITool(
            "get-node-interfaces",
            "Get list of network interfaces for given node",
            {
               { "object", "name or ID of a node" }
            },
            F_GetNodeInterfaces, AI_TOOL_READ_ONLY),
         AITool(
            "get-node-software-packages",
            "Get list of software packages for given node (servers, workstations, network devices, etc.). Returns information about installed software packages including name, version, vendor, installation date, etc.",
            {
               { "object", "name or ID of a node" },
               { "filter", "optional filter to select specific packages by name or description (partial names allowed)" }
            },
            F_GetNodeSoftwarePackages, AI_TOOL_READ_ONLY)
      }
   );

   RegisterAISkill(
      "traffic-analysis",
      "Provides access to network traffic analyzer data collected through traffic observers (ntopng and similar backends). Use this skill to see which hosts a node communicates with, per-application (L7) traffic breakdown, top talkers, active hosts, throughput, drops and retransmits on an observed network segment. Intended for root cause analysis, anomaly investigation, and identifying unexpected traffic sources or destinations.",
      "@traffic-analysis.md",
      {
         AITool(
            "get-traffic-observers",
            "List configured traffic observers (traffic analyzer instances) with connection state, backend product and version, and supported capabilities. Call this first to check whether traffic data is available at all.",
            {},
            F_GetTrafficObservers, AI_TOOL_READ_ONLY),
         AITool(
            "get-observation-points",
            "List observation points (monitored interfaces or segments of a traffic analyzer) with state, scope, local networks, sampling rate, and number of matched nodes.",
            {
               { "observer", "optional name or ID of a traffic observer to restrict the list" }
            },
            F_GetObservationPoints, AI_TOOL_READ_ONLY),
         AITool(
            "get-node-traffic-context",
            "Check whether a node is seen by any observation point and return current host-level traffic counters (bytes, packets, active flows, TCP retransmits, backend alerts) from each point that observes it. Use this as the entry point when investigating a node.",
            {
               { "object", "name or ID of a node (mandatory)" }
            },
            F_GetNodeTrafficContext, AI_TOOL_READ_ONLY),
         AITool(
            "get-node-traffic-peers",
            "Get hosts the node is currently communicating with (conversation peers), with role (client or server), bytes sent and received, and flow count. Peers that are monitored nodes are annotated with node ID and name. Returns most active peers first.",
            {
               { "object", "name or ID of a node (mandatory)" },
               { "point", "optional name or ID of an observation point when the node is seen by several" },
               { "limit", "maximum number of peers to return per observation point (default 50)", "integer" }
            },
            F_GetNodeTrafficPeers, AI_TOOL_READ_ONLY),
         AITool(
            "get-node-traffic-l7-breakdown",
            "Get per-application (layer 7 protocol) breakdown of the node's traffic: bytes sent and received, packets, and flows per detected application.",
            {
               { "object", "name or ID of a node (mandatory)" },
               { "point", "optional name or ID of an observation point when the node is seen by several" },
               { "limit", "maximum number of applications to return (default 50)", "integer" }
            },
            F_GetNodeTrafficL7Breakdown, AI_TOOL_READ_ONLY),
         AITool(
            "get-observation-point-statistics",
            "Get current aggregate statistics of an observation point: throughput in and out, cumulative bytes and packets, active hosts and flows, dropped packets, and TCP retransmits.",
            {
               { "point", "name or ID of an observation point (mandatory)" }
            },
            F_GetObservationPointStatistics, AI_TOOL_READ_ONLY),
         AITool(
            "get-observation-point-top-talkers",
            "Get hosts generating most traffic on an observation point. Hosts that are monitored nodes are annotated with node ID and name.",
            {
               { "point", "name or ID of an observation point (mandatory)" },
               { "limit", "maximum number of hosts to return (default 50)", "integer" }
            },
            F_GetObservationPointTopTalkers, AI_TOOL_READ_ONLY),
         AITool(
            "get-observation-point-l7-breakdown",
            "Get per-application (layer 7 protocol) traffic breakdown for the whole observation point.",
            {
               { "point", "name or ID of an observation point (mandatory)" },
               { "limit", "maximum number of applications to return (default 50)", "integer" }
            },
            F_GetObservationPointL7Breakdown, AI_TOOL_READ_ONLY),
         AITool(
            "get-observation-point-dscp-breakdown",
            "Get traffic breakdown by DSCP (QoS) class for an observation point.",
            {
               { "point", "name or ID of an observation point (mandatory)" },
               { "limit", "maximum number of classes to return (default 50)", "integer" }
            },
            F_GetObservationPointDSCPBreakdown, AI_TOOL_READ_ONLY),
         AITool(
            "get-observation-point-active-hosts",
            "List hosts currently active on an observation point with IP, VLAN, MAC, name, first and last seen time, and the matched NetXMS node if any. Use the filter to narrow large host sets; unmatched hosts are devices seen on the wire that are not monitored by NetXMS.",
            {
               { "point", "name or ID of an observation point (mandatory)" },
               { "filter", "optional IP address, CIDR subnet, or substring of host or node name" },
               { "unmatched_only", "set to true to return only hosts not matched to any monitored node", "boolean" },
               { "limit", "maximum number of hosts to return (default 50)", "integer" }
            },
            F_GetObservationPointActiveHosts, AI_TOOL_READ_ONLY)
      }
   );

   RegisterAISkill(
      "maintenance",
      "Provides comprehensive maintenance management capabilities for NetXMS monitored infrastructure. Use this skill to manage planned maintenance windows, suppress alerts during maintenance activities, and ensure proper coordination of maintenance operations across your IT environment.",
      "@maintenance.md",
      {
         AITool(
            "start-maintenance",
            "Start maintenance period for given object (node, device, server, workstation, container, etc.). While in maintenance mode, object will be monitored but alerts and notifications will be suppressed.",
            {
               { "object", "name or ID of an object (mandatory)" },
               { "message", "optional maintenance message" }
            },
            F_StartMaintenance),
         AITool(
            "end-maintenance",
            "End maintenance period for given object (node, device, server, workstation, container, etc.).",
            {
               { "object", "name or ID of an object (mandatory)" }
            },
            F_EndMaintenance)
      }
   );

   RegisterAISkill(
      "object-management",
      "Provides capabilities for changing monitoring configuration of NetXMS objects. Use this skill to set expected state of network interfaces (up, down, ignore, auto) - for example to stop alerts on unused or intentionally disabled ports - and to set objects to managed or unmanaged state.",
      "@object-management.md",
      {
         AITool(
            "set-interface-expected-state",
            "Set expected state of a network interface. Interface status is calculated by comparing actual operational state with expected state: up - interface is expected to be up, down state is critical; down - interface is expected to be down, up state is critical; ignore - interface state does not affect interface or node status; auto - expected state will be set from actual state on next status poll.",
            {
               { "interface", "interface object ID, or interface name or alias when node is also provided (mandatory)" },
               { "node", "name or ID of the node the interface belongs to (mandatory when interface is given by name)" },
               { "state", "new expected state: up, down, ignore, or auto (mandatory)" }
            },
            F_SetInterfaceExpectedState),
         AITool(
            "manage-object",
            "Set object (node, interface, container, etc.) to managed state. Management status change also applies to all child objects. Status polling and data collection resume for managed objects. Decommissioned nodes cannot be set to managed state.",
            {
               { "object", "name or ID of an object (mandatory)" }
            },
            F_ManageObject),
         AITool(
            "unmanage-object",
            "Set object (node, interface, container, etc.) to unmanaged state. Management status change also applies to all child objects. Unmanaged objects are not polled, do not collect data, and do not generate events or alarms until set back to managed state.",
            {
               { "object", "name or ID of an object (mandatory)" }
            },
            F_UnmanageObject)
      }
   );

   RegisterAISkill(
      "energy-kpi",
      "Provides capabilities for setting up and troubleshooting energy KPI computation of a data centre facility (EED indicators PUE, WUE, ERF, REF, LEEF). "
      "Use this skill to find meter DCIs in a facility and bind them to KPI inputs (slots) in bulk, fill the metering profile, enter facility declarations "
      "and static proxies, select the computation provider, compute or recompute daily records, and to explain and fix what the KPI gap map reports. "
      "The spatial model (facility, power domains, cooling zones, racks) must already exist.",
      "@energy-kpi.md",
      {
         AITool(
            "get-kpi-configuration",
            "Get KPI configuration of a facility and what is needed to change it: time zone (null if not available), selected computation provider and settlement lag, "
            "whether the user can manage KPI configuration and modify the facility, state of the KPI engine, stored metering profile, facility declarations with history, "
            "static proxy declarations, sets of model parameters for computation providers, slots that are computed (tag, quantity, object classes, power domain types and generator source kinds a slot can be bound at, "
            "classes at which feed qualifier is mandatory), context slots (not part of metering profile, used only by computation providers that list them in contextSlots), "
            "catalog tags that feed nothing, registered computation providers, and declaration keys with value formats. "
            "Call this first.",
            {
               { "object", "mandatory name or ID of a facility" }
            },
            F_GetKpiConfiguration, AI_TOOL_READ_ONLY),
         AITool(
            "find-kpi-meter-candidates",
            "Find DCIs that feed or could feed KPI computation of a facility: DCIs with a KPI system tag and DCIs with unit of energy, power, volume, or flow, "
            "owned by an object within the facility or having related object within it. DCIs are grouped by owner object; each owner is listed with the facilities, "
            "power domains, cooling zones, and racks it is a direct member of (with power domain type and feed tag, and feed tags available at a rack). "
            "For each DCI: unit and quantity, delta calculation and data type when delta is used, retention time, template that controls the DCI, last value, system tag, "
            "related object, state of binding (VALID with role, REJECTED with reason, IGNORED_TAG for tag that feeds nothing, NONE for DCI without tag), "
            "and kind of series the DCI would give (RATE, COUNTER, INTERVAL) or seriesIssue that prevents binding to any slot. "
            "DCIs without unit and without KPI tag are not found - a meter that is missing from the result most likely has no unit set on its DCIs.",
            {
               { "object", "mandatory name or ID of a facility" },
               { "scope", "name or ID of object within the facility to limit the search to DCIs owned by or related to objects at and below it (optional)" },
               { "quantity", "only DCIs measuring this quantity: ENERGY, POWER, VOLUME, FLOW (optional)" },
               { "binding", "ALL, BOUND (only DCIs with valid binding), NOT_BOUND (only DCIs without valid binding) (default: ALL)" },
               { "limit", "maximum number of DCIs to return, 1-500 (default: 200); 'truncated' in the result tells that there are more - narrow the search with scope, quantity or binding", "integer" }
            },
            F_FindKpiMeterCandidates, AI_TOOL_READ_ONLY),
         AITool(
            "bind-kpi-meters",
            "Bind meter DCIs to KPI slots of a facility in bulk, or check such binding without changing anything. Each element is checked exactly as KPI computation "
            "checks bindings, with the values the DCI is going to get, and is applied only if the binding is valid: status is APPLIED, UNCHANGED, VALID (validateOnly), "
            "REJECTED with reason, or FAILED with error. An applied element reports role (PRIMARY or AUXILIARY), kind of series, measurement basis of IT energy, and warnings. "
            "When anything was changed, 'slots' gives number of valid and primary bindings of each slot against expected number from the metering profile. "
            "Delta calculation and data type of a DCI are never changed by this tool. For a DCI controlled by a template only the binding object can be set. "
            "A system tag that is not a KPI tag is never replaced or removed. "
            "Requires right to modify the object that owns each DCI.",
            {
               { "object", "mandatory name or ID of a facility" },
               { "meters", "mandatory list of up to 500 objects, each with: objectId and dciId (integers, mandatory, as returned by find-kpi-meter-candidates); "
                           "slot (slot tag like eed.eit, or 'none' to remove the tag; omit to keep the tag the DCI has); qualifier (feed qualifier like A, used with slot); "
                           "bindingObjectId (integer ID of facility, power domain, cooling zone, or rack the meter measures, set as related object of the DCI; omit to keep); "
                           "unitName (exact unit like kWh, omit to keep); retentionTime (integer days of custom retention time, omit to keep)", "array", "object" },
               { "validateOnly", "check the bindings and change nothing (default: false)", "boolean" }
            },
            F_BindKpiMeters),
         AITool(
            "set-kpi-metering-profile",
            "Set metering profile records of a facility: for each slot, whether its flow is metered, covered by proxies, exists without being metered, or does not exist at the site. "
            "A record replaces the stored record of that slot. Requires access right \"Manage energy KPI\" on the facility.",
            {
               { "object", "mandatory name or ID of a facility" },
               { "records", "mandatory list of objects, each with: slot (slot tag, mandatory); state (METERED, PROXIED, ABSENT, NOT_APPLICABLE; mandatory); "
                            "expectedBindings (integer number of meters at the summing level, mandatory for METERED); "
                            "summingLevel (object with class Facility, PowerDomain, CoolingZone, or Rack, and domainType GRID_ENTRY, GENERATOR, UPS, PDU, BUSWAY, or OTHER when class is PowerDomain; "
                            "omit to have the level inferred when all bindings sit at one level); comments (why the slot is in this state)", "array", "object" }
            },
            F_SetKpiMeteringProfile),
         AITool(
            "set-kpi-declaration",
            "Set facility declaration (regulatory fact about the facility that is not metered) effective from given day. Keys and value formats are given by get-kpi-configuration. "
            "Value for a day that already has one replaces it, unless that day belongs to a reporting year with a frozen snapshot. Requires access right \"Manage energy KPI\" on the facility.",
            {
               { "object", "mandatory name or ID of a facility" },
               { "key", "mandatory declaration key" },
               { "value", "mandatory value in the format of the key" },
               { "effectiveFrom", "first facility-local day the value is effective, YYYY-MM-DD (default: current day)" }
            },
            F_SetKpiDeclaration),
         AITool(
            "add-kpi-proxy",
            "Add static proxy declaration: constant daily quantity added to or deducted from a slot for a flow that no meter measures (ADD) or that a meter measures and that "
            "does not belong to the data centre (DEDUCT, only for metered slot). Proxy declarations are never edited or deleted, only superseded or ended. "
            "Requires access right \"Manage energy KPI\" on the facility.",
            {
               { "object", "mandatory name or ID of a facility" },
               { "slot", "mandatory slot tag" },
               { "kind", "mandatory: ADD or DEDUCT" },
               { "dailyQuantity", "mandatory quantity per day in the unit of the slot (kWh or m3)", "number" },
               { "validFrom", "mandatory first facility-local day, YYYY-MM-DD" },
               { "validTo", "last facility-local day, YYYY-MM-DD (default: no end)" },
               { "justification", "mandatory justification, in words of the user" }
            },
            F_AddKpiProxy),
         AITool(
            "supersede-kpi-proxy",
            "Replace static proxy declaration with a corrected one (slot and kind are kept, the replaced declaration stays in history). "
            "Requires access right \"Manage energy KPI\" on the facility.",
            {
               { "object", "mandatory name or ID of a facility" },
               { "id", "mandatory ID of proxy declaration in force", "integer" },
               { "dailyQuantity", "mandatory quantity per day in the unit of the slot", "number" },
               { "validFrom", "mandatory first facility-local day, YYYY-MM-DD" },
               { "validTo", "last facility-local day, YYYY-MM-DD (default: no end)" },
               { "justification", "mandatory justification, in words of the user" }
            },
            F_SupersedeKpiProxy),
         AITool(
            "end-kpi-proxy",
            "End static proxy declaration on given day. Requires access right \"Manage energy KPI\" on the facility.",
            {
               { "object", "mandatory name or ID of a facility" },
               { "id", "mandatory ID of proxy declaration in force", "integer" },
               { "lastDay", "mandatory last facility-local day the proxy is applied, YYYY-MM-DD" }
            },
            F_EndKpiProxy),
         AITool(
            "set-kpi-computation-provider",
            "Select computation provider of a facility and set its settlement lag. Selecting a provider turns KPI computation on: from then on the hourly engine cycle "
            "computes every finished facility-local day. Requires right to modify the facility.",
            {
               { "object", "mandatory name or ID of a facility" },
               { "provider", "ID of registered computation provider (see get-kpi-configuration), or 'none' to turn computation off (optional)" },
               { "settlementLag", "days a computed day stays provisional and is recomputed automatically when its inputs change, 0-365 (optional)", "integer" }
            },
            F_SetKpiComputationProvider),
         AITool(
            "compute-kpi-days",
            "Compute daily KPI records for days of a window that have no record yet; existing records are not touched. A window longer than 31 days runs as background task "
            "(result has taskId; progress is seen in engine state). Requires access right \"Manage energy KPI\" on the facility.",
            {
               { "object", "mandatory name or ID of a facility" },
               { "from", "mandatory first facility-local day, YYYY-MM-DD" },
               { "to", "mandatory last facility-local day, YYYY-MM-DD" }
            },
            F_ComputeKpiDays),
         AITool(
            "recompute-kpi-days",
            "Compute daily KPI records of a window again with current configuration, replacing existing records, settled ones included. The reason is recorded in the audit log. "
            "A window longer than 31 days runs as background task. Requires access right \"Manage energy KPI\" on the facility.",
            {
               { "object", "mandatory name or ID of a facility" },
               { "from", "mandatory first facility-local day, YYYY-MM-DD" },
               { "to", "mandatory last facility-local day, YYYY-MM-DD" },
               { "reason", "mandatory reason, in words of the user" }
            },
            F_RecomputeKpiDays, AI_TOOL_DESTRUCTIVE)
      }
   );

   RegisterAISkill(
      "incident-analysis",
      "Provides comprehensive incident management and analysis capabilities for NetXMS. Use this skill to investigate incidents, analyze root causes, correlate related alarms, review historical incidents, assess topology impact, and manage incident lifecycle including comments and assignments.",
      "@incident-analysis.md",
      {
         AITool(
            "get-incident-details",
            "Get full details of an incident including linked alarms, source object, comments, and state information.",
            {
               { "incident_id", "ID of the incident (mandatory)", "integer" }
            },
            F_GetIncidentDetails, AI_TOOL_READ_ONLY),
         AITool(
            "get-incident-related-events",
            "Get events related to an incident within a time window around its creation for correlation analysis.",
            {
               { "incident_id", "ID of the incident (mandatory)", "integer" },
               { "time_window", "Time window before and after incident creation, as duration with unit suffix (e.g. '30m', '2h', '1d'); number without unit means seconds (default: 1h)" }
            },
            F_GetIncidentRelatedEvents, AI_TOOL_READ_ONLY),
         AITool(
            "get-incident-history",
            "Get historical incidents for a specific object to identify recurring issues and patterns.",
            {
               { "object", "Name or ID of the object to get incident history for (mandatory)" },
               { "max_count", "Maximum number of historical incidents to return (default: 20)", "integer" }
            },
            F_GetIncidentHistory, AI_TOOL_READ_ONLY),
         AITool(
            "get-incident-topology-context",
            "Get topology context for an incident including upstream and downstream objects with their current status.",
            {
               { "incident_id", "ID of the incident (mandatory)", "integer" }
            },
            F_GetIncidentTopologyContext, AI_TOOL_READ_ONLY),
         AITool(
            "add-incident-comment",
            "Add a comment to an incident for documenting analysis findings, updates, or notes.",
            {
               { "incident_id", "ID of the incident (mandatory)", "integer" },
               { "text", "Comment text to add (mandatory)" }
            },
            F_AddIncidentComment),
         AITool(
            "link-alarm-to-incident",
            "Link a single alarm to an incident. Alarms can only be linked to one incident at a time.",
            {
               { "incident_id", "ID of the incident (mandatory)", "integer" },
               { "alarm_id", "ID of the alarm to link (mandatory)", "integer" }
            },
            F_LinkAlarmToIncident),
         AITool(
            "link-alarms-to-incident",
            "Link multiple alarms to an incident in a single operation.",
            {
               { "incident_id", "ID of the incident (mandatory)", "integer" },
               { "alarm_ids", "JSON array of alarm IDs to link (mandatory)", "array", "integer" }
            },
            F_LinkAlarmsToIncident),
         AITool(
            "assign-incident",
            "Assign an incident to a specific user by user ID or username.",
            {
               { "incident_id", "ID of the incident (mandatory)", "integer" },
               { "user_id", "ID of the user to assign to (provide either user_id or user_name)", "integer" },
               { "user_name", "Username to assign to (provide either user_id or user_name)" }
            },
            F_AssignIncident),
         AITool(
            "suggest-incident-assignee",
            "Get AI suggestion for incident assignment based on responsible users configured on the source object.",
            {
               { "incident_id", "ID of the incident (mandatory)", "integer" }
            },
            F_SuggestIncidentAssignee, AI_TOOL_READ_ONLY),
         AITool(
            "get-open-incidents",
            "Get all open (not closed) incidents for a specific object. Returns incidents in states: Open, In Progress, Blocked, or Resolved.",
            {
               { "object", "Name or ID of the object to get open incidents for (mandatory)" }
            },
            F_GetOpenIncidents, AI_TOOL_READ_ONLY),
         AITool(
            "create-incident",
            "Create a new incident for tracking an issue. Use when detecting patterns, anomalies, or issues that warrant unified tracking.",
            {
               { "title", "Incident title (mandatory)" },
               { "source_object", "Name or ID of the source object (mandatory)" },
               { "initial_comment", "Initial comment describing the issue (optional)" },
               { "source_alarm_id", "ID of an alarm to link (optional)", "integer" }
            },
            F_CreateIncident),
         AITool(
            "create-incident-from-alarms",
            "Create an incident linking multiple related alarms. Use when multiple alarms stem from a common root cause.",
            {
               { "title", "Incident title (mandatory)" },
               { "alarm_ids", "JSON array of alarm IDs to link (mandatory)", "array", "integer" },
               { "initial_comment", "Initial comment describing the correlation (optional)" }
            },
            F_CreateIncidentFromAlarms)
      }
   );

   RegisterAISkill(
      "log-analysis",
      "Provides comprehensive log analysis capabilities for NetXMS. Use this skill to search and analyze syslog messages, Windows events, SNMP traps, system events, and custom log tables from server modules. Essential for troubleshooting, root cause analysis, security investigation, compliance auditing, and detecting patterns or anomalies in log data across monitored infrastructure.",
      "@log-analysis.md",
      {
         AITool(
            "list-logs",
            "List all available logs that the user has permission to access. Use this to discover available log sources including custom logs from server modules.",
            {},
            F_ListLogs, AI_TOOL_READ_ONLY),
         AITool(
            "get-log-schema",
            "Get detailed schema information for a specific log including column names, types, and descriptions.",
            {
               { "log_name", "name of the log to get schema for (required)" }
            },
            F_GetLogSchema, AI_TOOL_READ_ONLY),
         AITool(
            "search-log",
            "Search any log table with flexible filtering. Works with built-in logs and custom module logs.",
            {
               { "log_name", "name of the log to search (required)" },
               { "object", "optional object name or ID to filter by source" },
               { "time_from", "start time (ISO format or relative like '-60m', default: -60m)" },
               { "time_to", "end time (ISO format, default: now)" },
               { "text_pattern", "case-insensitive text search pattern across text columns" },
               { "filters", "optional JSON object with column-specific filters", "object" },
               { "limit", "max results (default: 100, max: 1000)", "integer" }
            },
            F_SearchLog, AI_TOOL_READ_ONLY),
         AITool(
            "search-syslog",
            "Search syslog messages with flexible filtering by time, source, severity, facility, and text content.",
            {
               { "object", "optional node name or ID to filter by source" },
               { "time_from", "start time (ISO format or relative like '-60m' for 60 min ago, '-1h' for 1 hour ago)" },
               { "time_to", "end time (ISO format, defaults to now)" },
               { "severity", "syslog severity (0-7) or array of severities", "array", "integer" },
               { "facility", "syslog facility (0-23) or array", "array", "integer" },
               { "text_pattern", "case-insensitive text search pattern" },
               { "tag", "syslog tag filter" },
               { "limit", "max results (default: 100, max: 1000)", "integer" }
            },
            F_SearchSyslog, AI_TOOL_READ_ONLY),
         AITool(
            "search-windows-events",
            "Search Windows event log entries collected from monitored Windows hosts.",
            {
               { "object", "optional node name or ID" },
               { "time_from", "start time (default: -60m)" },
               { "time_to", "end time (default: now)" },
               { "log_name", "log name (System, Application, Security, etc.)" },
               { "event_source", "event source filter" },
               { "event_code", "event ID or array of event IDs", "array", "integer" },
               { "severity", "severity (1=Error, 2=Warning, 4=Info, 8=AuditSuccess, 16=AuditFailure)" },
               { "text_pattern", "text search pattern" },
               { "limit", "max results (default: 100)", "integer" }
            },
            F_SearchWindowsEvents, AI_TOOL_READ_ONLY),
         AITool(
            "search-snmp-traps",
            "Search SNMP traps received from network devices.",
            {
               { "object", "optional node name or ID" },
               { "time_from", "start time (default: -60m)" },
               { "time_to", "end time (default: now)" },
               { "trap_oid", "trap OID or OID prefix filter" },
               { "ip_address", "source IP address filter" },
               { "varbind_pattern", "text search in varbind data" },
               { "limit", "max results (default: 100)", "integer" }
            },
            F_SearchSnmpTraps, AI_TOOL_READ_ONLY),
         AITool(
            "search-events",
            "Search NetXMS system events generated by thresholds, polling, and scripts.",
            {
               { "object", "optional source object name or ID" },
               { "time_from", "start time (default: -60m)" },
               { "time_to", "end time (default: now)" },
               { "event_code", "event code or name" },
               { "severity", "severity (0=Normal to 4=Critical) or array", "array", "integer" },
               { "origin", "event origin (SYSTEM, AGENT, CLIENT, SYSLOG, SNMP, NXSL, REMOTE_SERVER, WINDOWS_EVENT, OPENTELEMETRY)" },
               { "tags", "event tags filter" },
               { "text_pattern", "text search in message" },
               { "limit", "max results (default: 100)", "integer" }
            },
            F_SearchEvents, AI_TOOL_READ_ONLY),
         AITool(
            "get-log-statistics",
            "Get log volume statistics for capacity planning and trend analysis.",
            {
               { "log_type", "log type: syslog, windows_events, snmp_traps, events (required)" },
               { "object", "optional object to filter" },
               { "time_from", "start time (default: -24h)" },
               { "time_to", "end time (default: now)" },
               { "group_by", "grouping: hour, day, source, severity (default: hour)" }
            },
            F_GetLogStatistics, AI_TOOL_READ_ONLY),
         AITool(
            "correlate-logs",
            "Cross-correlate log entries across multiple sources within a time window for root cause analysis.",
            {
               { "object", "primary object for correlation (required)" },
               { "time_from", "correlation window start (required)" },
               { "time_to", "correlation window end (required)" },
               { "include_neighbors", "include L2 neighbors (default: true)", "boolean" },
               { "log_types", "array of log types to include (default: all)", "array", "string" },
               { "limit_per_source", "max entries per source (default: 50)", "integer" }
            },
            F_CorrelateLogs, AI_TOOL_READ_ONLY),
         AITool(
            "analyze-log-patterns",
            "Analyze log patterns for anomaly detection, burst identification, recurring patterns, and new message detection.",
            {
               { "object", "optional object to analyze" },
               { "log_type", "log type to analyze: syslog, windows_events, snmp_traps, events (required)" },
               { "time_from", "analysis start (default: -24h)" },
               { "time_to", "analysis end (default: now)" },
               { "pattern_type", "pattern type: frequency, burst, recurring, new, all (default: all)" }
            },
            F_AnalyzeLogPatterns, AI_TOOL_READ_ONLY)
      }
   );

   RegisterAISkill(
      "device-backup",
      "Provides device configuration backup management capabilities for NetXMS monitored network devices. Use this skill to check backup registration status, list available backups, retrieve configuration content, trigger on-demand backups, and compare configurations across backup versions for change analysis, compliance auditing, and troubleshooting.",
      "@device-backup.md",
      {
         AITool(
            "get-backup-status",
            "Check if a device is registered for configuration backup and get last backup job status.",
            {
               { "object", "name or ID of a node (mandatory)" }
            },
            F_GetBackupStatus, AI_TOOL_READ_ONLY),
         AITool(
            "get-backup-list",
            "Get list of available configuration backups for a device with timestamps, sizes, and SHA-256 hashes.",
            {
               { "object", "name or ID of a node (mandatory)" }
            },
            F_GetBackupList, AI_TOOL_READ_ONLY),
         AITool(
            "get-backup-content",
            "Get full configuration content from a specific backup or the latest backup. Returns both running and startup configs.",
            {
               { "object", "name or ID of a node (mandatory)" },
               { "backupId", "backup ID to retrieve (optional, defaults to latest backup)", "integer" }
            },
            F_GetBackupContent, AI_TOOL_READ_ONLY),
         AITool(
            "start-backup",
            "Trigger an immediate device configuration backup job. Device must be registered for backup.",
            {
               { "object", "name or ID of a node (mandatory)" }
            },
            F_StartBackup),
         AITool(
            "compare-backups",
            "Get two backup configurations side by side for diff comparison.",
            {
               { "object", "name or ID of a node (mandatory)" },
               { "backupId1", "first backup ID (mandatory)" },
               { "backupId2", "second backup ID (mandatory)" },
               { "configType", "config type to compare: running or startup (default: running)" }
            },
            F_CompareBackups, AI_TOOL_READ_ONLY)
      }
   );

   RegisterAISkill(
      "dashboard-building",
      "Provides capabilities for building and editing NetXMS dashboards from natural-language requests. Use this skill to create a new dashboard and incrementally add, configure, reorder, or remove visualization elements such as charts, network maps, alarm viewers, status maps, and status indicators. The dashboard is built one element at a time with per-element validation. Discover supported element types with list-dashboard-element-types and their configuration schemas with describe-dashboard-element-type before adding elements. Use the existing data collection tools (e.g. get-metrics) to resolve node and DCI identifiers for chart elements.",
      "@dashboard-building.md",
      {
         AITool(
            "list-dashboard-element-types",
            "List all supported dashboard element types with a one-line description of each. Call this first to discover what can be placed on a dashboard.",
            {},
            F_ListDashboardElementTypes, AI_TOOL_READ_ONLY),
         AITool(
            "describe-dashboard-element-type",
            "Get the full configuration schema and a filled example for one dashboard element type.",
            {
               { "type", "element type name as returned by list-dashboard-element-types (mandatory)" }
            },
            F_DescribeDashboardElementType, AI_TOOL_READ_ONLY),
         AITool(
            "list-object-tools",
            "List object tools available to the user, with their IDs, for buttons of object-tools dashboard element. "
            "Tool name is a menu path: \"->\" separates submenus and \"&\" marks a keyboard shortcut.",
            {
               { "filter", "optional text to search for in tool names (case insensitive)" }
            },
            F_ListObjectTools, AI_TOOL_READ_ONLY),
         AITool(
            "create-dashboard",
            "Create a new empty dashboard. Returns the new dashboard ID used by the other dashboard tools.",
            {
               { "name", "name of the dashboard (mandatory)" },
               { "columns", "number of layout columns, 1-12 (default 2)", "integer" },
               { "scrollable", "make the dashboard scrollable vertically instead of squeezing all rows into the visible area (default false); set true when the dashboard has many rows of charts (default false)", "boolean" },
               { "group", "name or ID of a dashboard group to place the dashboard in (default: top-level Dashboards)" },
               { "associateWith", "name or ID of an object to associate the dashboard with (optional)" }
            },
            F_CreateDashboard),
         AITool(
            "get-dashboard",
            "Read back a dashboard: its column count and ordered list of elements, each with its stable GUID, type, layout, and configuration. Use the GUIDs to target update/remove/move operations.",
            {
               { "dashboard", "name or ID of the dashboard (mandatory)" }
            },
            F_GetDashboard, AI_TOOL_READ_ONLY),
         AITool(
            "update-dashboard",
            "Update dashboard-level properties. Only the properties supplied are changed; omitted ones are left as-is.",
            {
               { "dashboard", "name or ID of the dashboard to update (mandatory)" },
               { "name", "new dashboard name (optional)" },
               { "columns", "new number of layout columns, 1-12 (optional)", "integer" },
               { "scrollable", "whether the dashboard is scrollable vertically; set true for dashboards with many rows of charts so they are not squeezed into the visible area (optional)", "boolean" }
            },
            F_UpdateDashboard),
         AITool(
            "add-dashboard-element",
            "Add a configured element to a dashboard. References to non-existent or inaccessible objects/DCIs are rejected and the element is not added.",
            {
               { "dashboard", "name or ID of the dashboard (mandatory)" },
               { "type", "element type name as returned by list-dashboard-element-types (mandatory)" },
               { "config", "element configuration as a JSON object matching the type's schema (mandatory)", "object" },
               { "width", "layout width: full, half, third, quarter, or number of dashboard columns to span (for example 2); default is full" },
               { "height", "optional fixed element height in pixels", "integer" },
               { "grabVerticalSpace", "whether the element grabs extra vertical space (default true); set false for labels so they take only their natural height", "boolean" },
               { "position", "optional zero-based position in the element list (default is to add to the end)", "integer" }
            },
            F_AddDashboardElement),
         AITool(
            "update-dashboard-element",
            "Update configuration and/or layout of an existing element identified by its GUID. Only the properties supplied are changed; omitted ones are left as-is. Returns the updated element.",
            {
               { "dashboard", "name or ID of the dashboard (mandatory)" },
               { "guid", "GUID of the element to update (mandatory)" },
               { "config", "JSON object with configuration fields to change, matching the type's schema (optional). Omitted fields keep their values, null resets a field to its default, an array (for example elements or dciList) replaces the existing array completely. Title fields (title, titleForeground, titleBackground, titleFontSize, titleFontName) can be changed for any element type", "object" },
               { "width", "optional new layout width: full, half, third, quarter, or number of dashboard columns to span (for example 2)" },
               { "height", "optional new fixed element height in pixels, -1 to remove fixed height", "integer" },
               { "grabVerticalSpace", "optional: whether the element grabs extra vertical space; set false for labels so they take only their natural height", "boolean" }
            },
            F_UpdateDashboardElement),
         AITool(
            "remove-dashboard-element",
            "Remove an element from a dashboard by its GUID.",
            {
               { "dashboard", "name or ID of the dashboard (mandatory)" },
               { "guid", "GUID of the element to remove (mandatory)" }
            },
            F_RemoveDashboardElement, AI_TOOL_DESTRUCTIVE),
         AITool(
            "move-dashboard-element",
            "Move an element to a new position in the dashboard's element order. The element GUID is preserved.",
            {
               { "dashboard", "name or ID of the dashboard (mandatory)" },
               { "guid", "GUID of the element to move (mandatory)" },
               { "position", "new zero-based position in the element list (mandatory)", "integer" }
            },
            F_MoveDashboardElement)
      }
   );

   RegisterAISkill(
      "web-services",
      "Provides access to NetXMS web service definitions and the ability to actually call them. Use this skill to inspect configured web services, retrieve a live response document from a REST or HTTP API and analyze its structure, verify that a JSON or XML data extraction path resolves to the expected value, and create or update web service definitions. Essential when setting up web service based data collection (data collection items with origin websvc) and when troubleshooting web service metrics that return no data or wrong values.",
      "@web-services.md",
      {
         AITool(
            "list-web-services",
            "Get list of configured web service definitions with their URL, HTTP method, authentication type, timeouts, and headers. Credentials are never returned. Use this to find out which web services are already configured before creating a new one.",
            {
               { "filter", "optional filter to select definitions by name, description, or URL (partial match, case insensitive)" }
            },
            F_ListWebServices, AI_TOOL_READ_ONLY),
         AITool(
            "get-web-service",
            "Get full configuration of a single web service definition, including the metric name template to use when creating a data collection item based on it. Credentials are never returned.",
            {
               { "service", "name or ID of the web service definition (mandatory)" }
            },
            F_GetWebService, AI_TOOL_READ_ONLY),
         AITool(
            "query-web-service",
            "Call a web service against a monitored object and return the raw response document, HTTP response code, and the actual URL that was called. The request is sent by the agent on the object's effective web service proxy, exactly as it would be during data collection, and always hits the live service rather than the agent response cache. Use this to see what an API actually returns before proposing data extraction paths, and to diagnose failing web service metrics. Large documents are truncated.",
            {
               { "object", "name or ID of the object the web service is queried for, used as context for macro expansion in URL and headers (mandatory)" },
               { "service", "name or ID of the web service definition (mandatory)" },
               { "args", "optional array of string arguments substituted into URL and headers as macros $1, $2, and so on", "array", "string" }
            },
            F_QueryWebService),
         AITool(
            "test-web-service-path",
            "Resolve a data extraction path against a web service response and return the extracted value or list of values. Path syntax is JSONPath for JSON responses and XPath for XML responses. Use this to confirm that a path proposed from the response document actually works before creating a data collection item; on success the exact metric name for that item is returned. Note that the response may come from the agent response cache according to the definition's cache retention time.",
            {
               { "object", "name or ID of the object the web service is queried for (mandatory)" },
               { "service", "name or ID of the web service definition (mandatory)" },
               { "path", "data extraction path to resolve, for example /data/cpu/load or //sensor[@id='1']/value (mandatory)" },
               { "type", "what the path is expected to produce: 'value' for a single value used by a normal metric, or 'list' for a list of values used for instance discovery (default: value)" },
               { "args", "optional array of string arguments substituted into URL and headers as macros $1, $2, and so on", "array", "string" }
            },
            F_TestWebServicePath),
         AITool(
            "create-web-service",
            "Create new web service definition. Prefer asking the user to configure credentials in the management client instead of passing them here, because everything passed to this tool is sent to the configured AI provider.",
            {
               { "name", "definition name, used as first part of metric name in data collection items (mandatory)" },
               { "url", "service URL, may contain macros expanded in context of the queried object (mandatory)" },
               { "description", "optional description" },
               { "http_request_method", "HTTP request method: GET, POST, PUT, DELETE, PATCH (default: GET)" },
               { "request_data", "optional request body for POST, PUT, and PATCH requests" },
               { "auth_type", "authentication type: none, basic, digest, ntlm, bearer, any, anysafe (default: none)" },
               { "login", "login name, or access token for bearer authentication (optional)" },
               { "password", "password (optional)" },
               { "headers", "optional JSON object with additional HTTP headers as name/value pairs", "object" },
               { "request_timeout", "request timeout in milliseconds (default: 30000)", "integer" },
               { "cache_retention_time", "how long agent may reuse cached response for subsequent requests, in milliseconds (default: 0, no caching)", "integer" },
               { "verify_certificate", "verify peer TLS certificate (default: false)", "boolean" },
               { "verify_host", "verify that TLS certificate matches host name (default: false)", "boolean" },
               { "follow_location", "follow HTTP redirects (default: false)", "boolean" },
               { "force_plain_text_parser", "treat response as plain text instead of detecting JSON or XML (default: false)", "boolean" }
            },
            F_CreateWebService),
         AITool(
            "update-web-service",
            "Update existing web service definition. Only provided properties are changed, all others keep their current values. Credentials that are not provided are preserved.",
            {
               { "service", "name or ID of the web service definition to update (mandatory)" },
               { "name", "new definition name (optional)" },
               { "url", "new service URL (optional)" },
               { "description", "new description (optional)" },
               { "http_request_method", "new HTTP request method: GET, POST, PUT, DELETE, PATCH (optional)" },
               { "request_data", "new request body (optional)" },
               { "auth_type", "new authentication type: none, basic, digest, ntlm, bearer, any, anysafe (optional)" },
               { "login", "new login name, or access token for bearer authentication (optional)" },
               { "password", "new password (optional)" },
               { "headers", "new complete set of additional HTTP headers as a JSON object with name/value pairs, replaces existing headers (optional)", "object" },
               { "request_timeout", "new request timeout in milliseconds (optional)", "integer" },
               { "cache_retention_time", "new agent response cache retention time in milliseconds (optional)", "integer" },
               { "verify_certificate", "new value of peer TLS certificate verification flag (optional)", "boolean" },
               { "verify_host", "new value of TLS host name verification flag (optional)", "boolean" },
               { "follow_location", "new value of HTTP redirect following flag (optional)", "boolean" },
               { "force_plain_text_parser", "new value of plain text parser flag (optional)", "boolean" }
            },
            F_UpdateWebService)
      }
   );
}

/**
 * Module initialization
 */
static bool InitializeModule(Config *config)
{
   AddAIAssistantPromptFromFile(L"overview.md");
   CreateAIToolList();
   CreateAISkillList();
   nxlog_write_tag(NXLOG_INFO, DEBUG_TAG, L"AI assistant tools module version " NETXMS_VERSION_STRING L" initialized");
   return true;
}

/**
 * Module registration
 */
extern "C" bool __EXPORT NXM_Register(NXMODULE *module)
{
   module->dwSize = sizeof(NXMODULE);
   wcscpy(module->name, L"AITOOLS");
   module->pfInitialize = InitializeModule;
   return true;
}

#ifdef _WIN32

/**
 * DLL Entry point
 */
BOOL WINAPI DllMain(HINSTANCE hInstance, DWORD dwReason, LPVOID lpReserved)
{
   if (dwReason == DLL_PROCESS_ATTACH)
      DisableThreadLibraryCalls(hInstance);
   return TRUE;
}

#endif
