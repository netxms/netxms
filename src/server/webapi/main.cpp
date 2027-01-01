/*
** NetXMS - Network Management System
** Copyright (C) 2023-2026 Raden Solutions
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

#include "webapi.h"
#include <netxms-version.h>

/**
 * Module metadata
 */
DEFINE_MODULE_METADATA("WEBAPI", "Raden Solutions", NETXMS_VERSION_STRING_A, NETXMS_BUILD_TAG_A)

/**
 * Cleanup expired TCP proxy sessions
 */
void CleanupExpiredTcpProxySessions();

/**
 * Cleanup expired SSH terminal sessions
 */
void CleanupExpiredSshTerminalSessions();
void InitObjectChangeSessions();
void OnObjectChange(const NetObj& object, bool accessChange);

/**
 * Cleanup expired server console sessions
 */
void CleanupExpiredServerConsoleSessions();

/**
 * Handlers
 */
int H_2FADrivers(Context *context);
int H_2FAMethodCreate(Context *context);
int H_2FAMethodDelete(Context *context);
int H_2FAMethodDetails(Context *context);
int H_2FAMethods(Context *context);
int H_2FAMethodUpdate(Context *context);
int H_AgentPolicies(Context *context);
int H_AgentPolicyCreate(Context *context);
int H_AgentPolicyDelete(Context *context);
int H_AgentPolicyDeploy(Context *context);
int H_AgentPolicyDetails(Context *context);
int H_AgentPolicyFileDownload(Context *context);
int H_AgentPolicyFileUpload(Context *context);
int H_AgentPolicyUpdate(Context *context);
int H_AgentTunnelBind(Context *context);
int H_AgentTunnels(Context *context);
int H_AiChatAnswerQuestion(Context *context);
int H_AiChatClear(Context *context);
int H_AiChatCreate(Context *context);
int H_AiChatDelete(Context *context);
int H_AiChatDetails(Context *context);
int H_AiChatGetStatus(Context *context);
int H_AiChatSendMessage(Context *context);
int H_AiChatUpdate(Context *context);
int H_AiChats(Context *context);
int H_AiCharPollQuestion(Context *context);
int H_AiDisabledItemCreate(Context *context);
int H_AiDisabledItemDelete(Context *context);
int H_AiMemoryEntries(Context *context);
int H_AiMemoryEntryCreate(Context *context);
int H_AiMemoryEntryDetails(Context *context);
int H_AiMemoryEntryUpdate(Context *context);
int H_AiMemoryEntryDelete(Context *context);
int H_AiMessageDelete(Context *context);
int H_AiMessageDetails(Context *context);
int H_AiMessages(Context *context);
int H_AiMessageStatusUpdate(Context *context);
int H_AiObservations(Context *context);
int H_AiObservationStateUpdate(Context *context);
int H_AiOperators(Context *context);
int H_AiOperatorCheckCreate(Context *context);
int H_AiOperatorCheckDelete(Context *context);
int H_AiOperatorCheckDetails(Context *context);
int H_AiOperatorChecks(Context *context);
int H_AiOperatorCheckUpdate(Context *context);
int H_AiOperatorCreate(Context *context);
int H_AiOperatorDelete(Context *context);
int H_AiOperatorDetails(Context *context);
int H_AiOperatorInstructionsHistory(Context *context);
int H_AiOperatorResetMemento(Context *context);
int H_AiOperatorUpdate(Context *context);
int H_AiSavedPrompts(Context *context);
int H_AiSavedPromptDetails(Context *context);
int H_AiSavedPromptCreate(Context *context);
int H_AiSavedPromptUpdate(Context *context);
int H_AiSavedPromptDelete(Context *context);
int H_AiSkillsAndTools(Context *context);
int H_ServerActions(Context *context);
int H_ServerActionDetails(Context *context);
int H_ServerActionCreate(Context *context);
int H_ServerActionUpdate(Context *context);
int H_ServerActionDelete(Context *context);
int H_AlarmAcknowledge(Context *context);
int H_AlarmAiComment(Context *context);
int H_AlarmCategories(Context *context);
int H_AlarmCategoryCreate(Context *context);
int H_AlarmCategoryDelete(Context *context);
int H_AlarmCategoryDetails(Context *context);
int H_AlarmCategoryUpdate(Context *context);
int H_AlarmCommentCreate(Context *context);
int H_AlarmCommentDelete(Context *context);
int H_AlarmCommentUpdate(Context *context);
int H_AlarmComments(Context *context);
int H_AlarmDetails(Context *context);
int H_AlarmEvents(Context *context);
int H_AlarmResolve(Context *context);
int H_AlarmTerminate(Context *context);
int H_Alarms(Context *context);
int H_AssetManagementSchema(Context *context);
int H_AssetAttributeDetails(Context *context);
int H_AssetAttributeCreate(Context *context);
int H_AssetAttributeUpdate(Context *context);
int H_AssetAttributeDelete(Context *context);
int H_BackgroundTaskDetails(Context *context);
int H_BusinessServiceAvailability(Context *context);
int H_BusinessServiceCheckCreate(Context *context);
int H_BusinessServiceCheckDelete(Context *context);
int H_BusinessServiceCheckDetails(Context *context);
int H_BusinessServiceChecks(Context *context);
int H_BusinessServiceCheckUpdate(Context *context);
int H_CloudConnectors(Context *context);
int H_TrafficActiveHosts(Context *context);
int H_TrafficConnectors(Context *context);
int H_TrafficHostPeers(Context *context);
int H_TrafficTimeseries(Context *context);
int H_GetConnectionHistory(Context *context);
int H_DataCollectionCurrentValues(Context *context);
int H_DataCollectionCurrentValuesBulk(Context *context);
int H_DeviceConfigBackups(Context *context);
int H_DeviceConfigBackupDetails(Context *context);
int H_DeviceConfigBackupStart(Context *context);
int H_DeviceConfigRestore(Context *context);
int H_DataCollectionHistory(Context *context);
int H_DataExportFile(Context *context);
int H_DataExportMetrics(Context *context);
int H_DataExportStart(Context *context);
int H_DataExportState(Context *context);
int H_DataCollectionTableValue(Context *context);
int H_PerformanceViewDCIs(Context *context);
int H_AvailableAgentMetrics(Context *context);
int H_AvailableBACnetMetrics(Context *context);
int H_AvailableDeviceDriverMetrics(Context *context);
int H_QueryMetric(Context *context);
int H_QueryTable(Context *context);
int H_DataCollectionConfigList(Context *context);
int H_DataCollectionConfigGet(Context *context);
int H_DataCollectionConfigCreate(Context *context);
int H_DataCollectionConfigUpdate(Context *context);
int H_DataCollectionConfigDelete(Context *context);
int H_DataCollectionRegenerateAnomalyProfile(Context *context);
int H_PushData(Context *context);
int H_NotificationChannelClearQueue(Context *context);
int H_NotificationChannelCreate(Context *context);
int H_NotificationChannelDelete(Context *context);
int H_NotificationChannelDetails(Context *context);
int H_NotificationChannelRename(Context *context);
int H_NotificationChannels(Context *context);
int H_NotificationChannelSend(Context *context);
int H_NotificationChannelUpdate(Context *context);
int H_NotificationDrivers(Context *context);
int H_GeoAreas(Context *context);
int H_GeoAreaDetails(Context *context);
int H_GeoAreaCreate(Context *context);
int H_GeoAreaUpdate(Context *context);
int H_GeoAreaDelete(Context *context);
int H_ObjectCategories(Context *context);
int H_ObjectCategoryDetails(Context *context);
int H_ObjectCategoryCreate(Context *context);
int H_ObjectCategoryUpdate(Context *context);
int H_ObjectCategoryDelete(Context *context);
int H_GrafanaDciList(Context *context);
int H_ImageLibrary(Context *context);
int H_ImageLibraryDetails(Context *context);
int H_ImageLibraryData(Context *context);
int H_ImageLibraryCreate(Context *context);
int H_ImageLibraryUpdate(Context *context);
int H_ImageLibraryDelete(Context *context);
int H_Incidents(Context *context);
int H_IncidentCreate(Context *context);
int H_IncidentDetails(Context *context);
int H_IncidentUpdate(Context *context);
int H_IncidentChangeState(Context *context);
int H_IncidentAssign(Context *context);
int H_IncidentAddComment(Context *context);
int H_IncidentLinkAlarm(Context *context);
int H_IncidentUnlinkAlarm(Context *context);
int H_IncidentActivity(Context *context);
int H_KpiCatalog(Context *context);
int H_KpiCompute(Context *context);
int H_KpiDailyRecords(Context *context);
int H_KpiDeclarationCreate(Context *context);
int H_KpiDeclarations(Context *context);
int H_KpiGapMap(Context *context);
int H_KpiLedger(Context *context);
int H_KpiLedgerEntryCreate(Context *context);
int H_KpiLedgerEntrySupersede(Context *context);
int H_KpiLedgerQualification(Context *context);
int H_KpiMeteringProfile(Context *context);
int H_KpiMeteringProfileRecordDelete(Context *context);
int H_KpiMeteringProfileRecordUpdate(Context *context);
int H_KpiModelParameterSetCreate(Context *context);
int H_KpiModelParameterSets(Context *context);
int H_KpiModelParameterSetSupersede(Context *context);
int H_KpiProxies(Context *context);
int H_KpiProxyCreate(Context *context);
int H_KpiProxyEnd(Context *context);
int H_KpiProxySupersede(Context *context);
int H_KpiRecompute(Context *context);
int H_KpiResync(Context *context);
int H_KpiSnapshotContent(Context *context);
int H_KpiSnapshotFreeze(Context *context);
int H_KpiSnapshots(Context *context);
int H_KpiStatus(Context *context);
int H_KpiWindow(Context *context);
int H_Logs(Context *context);
int H_MappingTables(Context *context);
int H_MappingTableCreate(Context *context);
int H_MappingTableDelete(Context *context);
int H_MappingTableDetails(Context *context);
int H_MappingTableUpdate(Context *context);
int H_RetentionPolicies(Context *context);
int H_RetentionPolicyCreate(Context *context);
int H_RetentionPolicyDelete(Context *context);
int H_RetentionPolicyDetails(Context *context);
int H_RetentionPolicyUpdate(Context *context);
int H_PersistentStorage(Context *context);
int H_PersistentStorageEntry(Context *context);
int H_PersistentStorageEntryDelete(Context *context);
int H_PersistentStorageEntryUpdate(Context *context);
int H_SnmpTrapMappings(Context *context);
int H_SnmpTrapMappingCreate(Context *context);
int H_SnmpTrapMappingDelete(Context *context);
int H_SnmpTrapMappingDetails(Context *context);
int H_SnmpTrapMappingUpdate(Context *context);
int H_LogDetails(Context *context);
int H_LogQuery(Context *context);
int H_LogQuerySql(Context *context);
int H_LogRecord(Context *context);
int H_FindIpAddress(Context *context);
int H_FindMacAddress(Context *context);
int H_GrafanaGetAlarms(Context *context);
int H_GrafanaGetSummaryTable(Context *context);
int H_GrafanaObjectList(Context *context);
int H_GrafanaGetObjectQuery(Context *context);
int H_GrafanaGetObjectsStatus(Context *context);
int H_MobileAgentReport(Context *context);
int H_MobileDeviceTokenIssue(Context *context);
int H_MobileDeviceTokenRevoke(Context *context);
int H_ObjectChangeZone(Context *context);
int H_ObjectChanges(Context *context);
int H_ObjectChangeStreamCreate(Context *context);
int H_ObjectChildren(Context *context);
int H_ObjectBindChild(Context *context);
int H_ObjectUnbindChild(Context *context);
int H_ObjectMove(Context *context);
int H_ObjectCustomAttributes(Context *context);
int H_ObjectCustomAttributeUpdate(Context *context);
int H_ObjectCustomAttributeDelete(Context *context);
int H_ObjectAssetProperties(Context *context);
int H_ObjectAssetPropertyUpdate(Context *context);
int H_ObjectAssetPropertyDelete(Context *context);
int H_ObjectAssetLink(Context *context);
int H_ObjectAssetUnlink(Context *context);
int H_ObjectAgentGet(Context *context);
int H_ObjectAgentLog(Context *context);
int H_ObjectAgentUpdate(Context *context);
int H_ObjectAutoBindUpdate(Context *context);
int H_ObjectCreate(Context *context);
int H_ObjectDelete(Context *context);
int H_ObjectAccessRights(Context *context);
int H_ObjectAccessRightsUpdate(Context *context);
int H_ObjectDashboard(Context *context);
int H_ObjectDashboardUpdate(Context *context);
int H_ObjectDashboards(Context *context);
int H_ObjectNetworkMap(Context *context);
int H_ObjectNetworkMapUpdate(Context *context);
int H_ObjectCoolingZoneGet(Context *context);
int H_ObjectCoolingZoneUpdate(Context *context);
int H_ObjectRoomGet(Context *context);
int H_ObjectRoomUpdate(Context *context);
int H_ObjectRoomPlacementGet(Context *context);
int H_ObjectRoomPlacementUpdate(Context *context);
int H_ObjectDetails(Context *context);
int H_ObjectDetailsBulk(Context *context);
int H_ObjectFacilityGet(Context *context);
int H_ObjectFacilityUpdate(Context *context);
int H_ObjectLocationUpdate(Context *context);
int H_ObjectPhysicalPlacementUpdate(Context *context);
int H_ObjectPoll(Context *context);
int H_ObjectPollingGet(Context *context);
int H_ObjectPowerDomainGet(Context *context);
int H_ObjectPowerDomainUpdate(Context *context);
int H_ObjectPollingUpdate(Context *context);
int H_ObjectPropertiesUpdate(Context *context);
int H_ObjectResponsibleUsers(Context *context);
int H_ObjectResponsibleUserUpdate(Context *context);
int H_ObjectResponsibleUserDelete(Context *context);
int H_ObjectSNMPGet(Context *context);
int H_ObjectSNMPUpdate(Context *context);
int H_ObjectSnmpWalk(Context *context);
int H_ObjectStatusCalculationUpdate(Context *context);
int H_ObjectTrustedObjects(Context *context);
int H_ObjectUrls(Context *context);
int H_ObjectUrlCreate(Context *context);
int H_ObjectUrlUpdate(Context *context);
int H_ObjectUrlDelete(Context *context);
int H_ObjectSubTree(Context *context);
int H_ObjectExecuteAgentCommand(Context *context);
int H_ObjectExecuteDashboardScript(Context *context);
int H_ObjectExecuteScript(Context *context);
int H_ObjectExpandText(Context *context);
int H_ObjectQuery(Context *context);
int H_ObjectRemoteControl(Context *context);
int H_ObjectSshTerminalCreate(Context *context);
int H_ChassisLayout(Context *context);
int H_RackLayout(Context *context);
int H_RackPassiveElementCreate(Context *context);
int H_RackPassiveElementUpdate(Context *context);
int H_RackPassiveElementDelete(Context *context);
int H_RoomFloorPlan(Context *context);
int H_RoomPassiveElementCreate(Context *context);
int H_RoomPassiveElementUpdate(Context *context);
int H_RoomPassiveElementDelete(Context *context);
int H_ObjectDecommission(Context *context);
int H_ObjectRecommission(Context *context);
int H_ObjectSetMaintenance(Context *context);
int H_ObjectSetManaged(Context *context);
int H_ObjectStatusExplanation(Context *context);
int H_Objects(Context *context);
int H_ObjectSearch(Context *context);
int H_ObjectToolCreate(Context *context);
int H_ObjectToolDelete(Context *context);
int H_ObjectToolDisable(Context *context);
int H_ObjectToolEnable(Context *context);
int H_ObjectToolExecute(Context *context);
int H_ObjectTools(Context *context);
int H_ObjectToolDetails(Context *context);
int H_ObjectToolsForObject(Context *context);
int H_ObjectToolUpdate(Context *context);
int H_ObjectUnbindAgentTunnel(Context *context);
int H_ObjectWakeUp(Context *context);
int H_ScheduledTaskCreate(Context *context);
int H_ScheduledTaskDelete(Context *context);
int H_ScheduledTaskDetails(Context *context);
int H_ScheduledTaskHandlers(Context *context);
int H_ScheduledTasks(Context *context);
int H_ScheduledTaskUpdate(Context *context);
int H_ExecuteScript(Context *context);
int H_ScriptExecutionStop(Context *context);
int H_ScriptLibrary(Context *context);
int H_ScriptDetails(Context *context);
int H_ScriptCreate(Context *context);
int H_ScriptCompile(Context *context);
int H_ScriptUpdate(Context *context);
int H_ScriptDelete(Context *context);
int H_SshKeys(Context *context);
int H_SshKeyDetails(Context *context);
int H_SshKeyCreate(Context *context);
int H_SshKeyUpdate(Context *context);
int H_SshKeyDelete(Context *context);
int H_WebServiceDefinitions(Context *context);
int H_WebServiceDefinitionDetails(Context *context);
int H_WebServiceDefinitionCreate(Context *context);
int H_WebServiceDefinitionUpdate(Context *context);
int H_WebServiceDefinitionDelete(Context *context);
int H_GrafanaObjectQueryList(Context *context);
int H_QueryAdHocSummaryTable(Context *context);
int H_QuerySummaryTable(Context *context);
int H_ServerConfigVariables(Context *context);
int H_ServerConfigVariableDetails(Context *context);
int H_ServerConfigVariableUpdate(Context *context);
int H_ServerConfigVariableDelete(Context *context);
int H_ServerConfigVariableReset(Context *context);
int H_ServerConsoleExecute(Context *context);
int H_ServerFileDelete(Context *context);
int H_ServerFileDownload(Context *context);
int H_ServerFileRename(Context *context);
int H_ServerFiles(Context *context);
int H_ServerFileUpload(Context *context);
int H_ServerConsoleSessionCreate(Context *context);
int H_ServerInfo(Context *context);
int H_Status(Context *context);
int H_GetMibNode(Context *context);
int H_SearchMib(Context *context);
int H_EventPost(Context *context);
int H_EventProcessingPolicyChain(Context *context);
int H_EventProcessingPolicyChainCallers(Context *context);
int H_EventProcessingPolicyChainCreate(Context *context);
int H_EventProcessingPolicyChainDelete(Context *context);
int H_EventProcessingPolicyChainRulesMerge(Context *context);
int H_EventProcessingPolicyChainRulesUpdate(Context *context);
int H_EventProcessingPolicyChains(Context *context);
int H_EventProcessingPolicyChainUpdate(Context *context);
int H_EventProcessingPolicyRule(Context *context);
int H_EventTemplates(Context *context);
int H_EventTemplateDetails(Context *context);
int H_EventTemplateCreate(Context *context);
int H_EventTemplateUpdate(Context *context);
int H_EventTemplateDelete(Context *context);
int H_EventForwarders(Context *context);
int H_EventForwarderDetails(Context *context);
int H_EventForwarderCreate(Context *context);
int H_EventForwarderUpdate(Context *context);
int H_EventForwarderDelete(Context *context);
int H_EventForwarderRename(Context *context);
int H_EventForwarderDrivers(Context *context);
int H_ChatBots(Context *context);
int H_ChatBotDetails(Context *context);
int H_ChatBotCreate(Context *context);
int H_ChatBotUpdate(Context *context);
int H_ChatBotDelete(Context *context);
int H_ChatBotRename(Context *context);
int H_ChatBotDrivers(Context *context);
int H_LogParser(Context *context);
int H_LogParserUpdate(Context *context);
int H_SummaryTables(Context *context);
int H_SummaryTableDetails(Context *context);
int H_SummaryTableCreate(Context *context);
int H_SummaryTableUpdate(Context *context);
int H_SummaryTableDelete(Context *context);
int H_GrafanaSummaryTablesList(Context *context);
int H_TakeScreenshot(Context *context);
int H_TcpProxyCreate(Context *context);
int H_NetworkPathIP(Context *context);
int H_NetworkPathL2(Context *context);
int H_TopologyL2(Context *context);
int H_TopologyIP(Context *context);
int H_TopologyOSPF(Context *context);
int H_TopologyInternal(Context *context);
int H_WirelessRadios(Context *context);
int H_WirelessStations(Context *context);
int H_DhcpLeases(Context *context);
int H_DhcpScopes(Context *context);
int H_ArpCache(Context *context);
int H_HardwareInventory(Context *context);
int H_PhysicalComponents(Context *context);
int H_SoftwareInventory(Context *context);
int H_UserSessions(Context *context);
int H_RoutingTable(Context *context);
int H_SwitchForwardingDatabase(Context *context);
int H_LinkLayerNeighbors(Context *context);
int H_Users(Context *context);
int H_UserDetails(Context *context);
int H_UserCreate(Context *context);
int H_UserUpdate(Context *context);
int H_UserDelete(Context *context);
int H_UserSetPassword(Context *context);
int H_UserTokens(Context *context);
int H_UserTokenCreate(Context *context);
int H_UserTokenDelete(Context *context);
int H_TokenScopes(Context *context);
int H_UserVariable(Context *context);
int H_UserVariableDelete(Context *context);
int H_UserVariables(Context *context);
int H_UserVariableUpdate(Context *context);
int H_UserDirectory(Context *context);
int H_UserGroups(Context *context);
int H_UserGroupDetails(Context *context);
int H_UserGroupCreate(Context *context);
int H_UserGroupUpdate(Context *context);
int H_UserGroupDelete(Context *context);
int H_User2FABindingDelete(Context *context);
int H_User2FABindings(Context *context);
int H_User2FABindingUpdate(Context *context);

/**
 * WebSocket upgrade handlers
 */
void WS_TcpProxyConnect(void *cls, MHD_Connection *connection, void *con_cls,
                        const char *extra_in, size_t extra_in_size, MHD_socket sock,
                        MHD_UpgradeResponseHandle *urh);
void WS_SshTerminalConnect(void *cls, MHD_Connection *connection, void *con_cls,
                        const char *extra_in, size_t extra_in_size, MHD_socket sock,
                        MHD_UpgradeResponseHandle *urh);
void WS_ToolOutputConnect(void *cls, MHD_Connection *connection, void *con_cls,
                          const char *extra_in, size_t extra_in_size, MHD_socket sock,
                          MHD_UpgradeResponseHandle *urh);
void WS_ServerConsoleConnect(void *cls, MHD_Connection *connection, void *con_cls,
                             const char *extra_in, size_t extra_in_size, MHD_socket sock,
                             MHD_UpgradeResponseHandle *urh);
void WS_ScriptOutputConnect(void *cls, MHD_Connection *connection, void *con_cls,
                            const char *extra_in, size_t extra_in_size, MHD_socket sock,
                            MHD_UpgradeResponseHandle *urh);
void WS_PollOutputConnect(void *cls, MHD_Connection *connection, void *con_cls,
                          const char *extra_in, size_t extra_in_size, MHD_socket sock,
                          MHD_UpgradeResponseHandle *urh);
void WS_SnmpWalkOutputConnect(void *cls, MHD_Connection *connection, void *con_cls,
                              const char *extra_in, size_t extra_in_size, MHD_socket sock,
                              MHD_UpgradeResponseHandle *urh);
void WS_ObjectChangeStreamConnect(void *cls, MHD_Connection *connection, void *con_cls,
                                  const char *extra_in, size_t extra_in_size, MHD_socket sock,
                                  MHD_UpgradeResponseHandle *urh);

/**
 * Initialize module
 */
static bool InitModule(Config *config)
{
   RouteBuilder("v1/2fa/drivers")
      .GET(H_2FADrivers)
      .build();
   RouteBuilder("v1/2fa/methods")
      .GET(H_2FAMethods)
      .POST(H_2FAMethodCreate)
      .build();
   RouteBuilder("v1/2fa/methods/:method-name")
      .GET(H_2FAMethodDetails)
      .PUT(H_2FAMethodUpdate)
      .DELETE(H_2FAMethodDelete)
      .build();
   RouteBuilder("v1/agent-tunnels")
      .GET(H_AgentTunnels)
      .build();
   RouteBuilder("v1/agent-tunnels/:tunnel-id/bind")
      .POST(H_AgentTunnelBind)
      .build();
   RouteBuilder("v1/ai/chat")
      .GET(H_AiChats)
      .POST(H_AiChatCreate)
      .build();
   RouteBuilder("v1/ai/chat/:chat-id/message")
      .POST(H_AiChatSendMessage)
      .build();
   RouteBuilder("v1/ai/chat/:chat-id/question")
      .GET(H_AiCharPollQuestion)
      .build();
   RouteBuilder("v1/ai/chat/:chat-id/status")
      .GET(H_AiChatGetStatus)
      .build();
   RouteBuilder("v1/ai/chat/:chat-id/answer")
      .POST(H_AiChatAnswerQuestion)
      .build();
   RouteBuilder("v1/ai/chat/:chat-id/clear")
      .POST(H_AiChatClear)
      .build();
   RouteBuilder("v1/ai/chat/:chat-id")
      .GET(H_AiChatDetails)
      .PATCH(H_AiChatUpdate)
      .DELETE(H_AiChatDelete)
      .build();
   RouteBuilder("v1/ai/disabled-items")
      .POST(H_AiDisabledItemCreate)
      .build();
   RouteBuilder("v1/ai/disabled-items/:item-type/:item-name")
      .DELETE(H_AiDisabledItemDelete)
      .build();
   RouteBuilder("v1/ai/memory")
      .GET(H_AiMemoryEntries)
      .POST(H_AiMemoryEntryCreate)
      .build();
   RouteBuilder("v1/ai/memory/:memory-id")
      .GET(H_AiMemoryEntryDetails)
      .PATCH(H_AiMemoryEntryUpdate)
      .DELETE(H_AiMemoryEntryDelete)
      .build();
   RouteBuilder("v1/ai/messages")
      .GET(H_AiMessages)
      .build();
   RouteBuilder("v1/ai/messages/:message-id")
      .GET(H_AiMessageDetails)
      .DELETE(H_AiMessageDelete)
      .build();
   RouteBuilder("v1/ai/messages/:message-id/status")
      .PUT(H_AiMessageStatusUpdate)
      .build();
   RouteBuilder("v1/ai/observations")
      .GET(H_AiObservations)
      .build();
   RouteBuilder("v1/ai/observations/:observation-id/state")
      .PUT(H_AiObservationStateUpdate)
      .build();
   RouteBuilder("v1/ai/operators")
      .GET(H_AiOperators)
      .POST(H_AiOperatorCreate)
      .build();
   RouteBuilder("v1/ai/operators/:operator-id")
      .GET(H_AiOperatorDetails)
      .PATCH(H_AiOperatorUpdate)
      .DELETE(H_AiOperatorDelete)
      .build();
   RouteBuilder("v1/ai/operators/:operator-id/checks")
      .GET(H_AiOperatorChecks)
      .POST(H_AiOperatorCheckCreate)
      .build();
   RouteBuilder("v1/ai/operators/:operator-id/checks/:check-id")
      .GET(H_AiOperatorCheckDetails)
      .PATCH(H_AiOperatorCheckUpdate)
      .DELETE(H_AiOperatorCheckDelete)
      .build();
   RouteBuilder("v1/ai/operators/:operator-id/instructions-history")
      .GET(H_AiOperatorInstructionsHistory)
      .build();
   RouteBuilder("v1/ai/operators/:operator-id/reset-memento")
      .POST(H_AiOperatorResetMemento)
      .build();
   RouteBuilder("v1/ai/saved-prompts")
      .GET(H_AiSavedPrompts)
      .POST(H_AiSavedPromptCreate)
      .build();
   RouteBuilder("v1/ai/saved-prompts/:prompt-id")
      .GET(H_AiSavedPromptDetails)
      .PUT(H_AiSavedPromptUpdate)
      .DELETE(H_AiSavedPromptDelete)
      .build();
   RouteBuilder("v1/ai/skills-and-tools")
      .GET(H_AiSkillsAndTools)
      .build();
   RouteBuilder("v1/background-tasks/:task-id")
      .GET(H_BackgroundTaskDetails)
      .build();
   RouteBuilder("v1/data-export")
      .POST(H_DataExportStart)
      .build();
   RouteBuilder("v1/data-export/metrics")
      .POST(H_DataExportMetrics)
      .build();
   RouteBuilder("v1/data-export/:task-id")
      .GET(H_DataExportState)
      .build();
   RouteBuilder("v1/data-export/:task-id/file")
      .GET(H_DataExportFile)
      .build();
   RouteBuilder("v1/alarm-categories")
      .GET(H_AlarmCategories)
      .POST(H_AlarmCategoryCreate)
      .build();
   RouteBuilder("v1/alarm-categories/:category-id")
      .GET(H_AlarmCategoryDetails)
      .PUT(H_AlarmCategoryUpdate)
      .DELETE(H_AlarmCategoryDelete)
      .build();
   RouteBuilder("v1/alarms")
      .GET(H_Alarms)
      .build();
   RouteBuilder("v1/alarms/:alarm-id")
      .GET(H_AlarmDetails)
      .build();
   RouteBuilder("v1/alarms/:alarm-id/acknowledge")
      .POST(H_AlarmAcknowledge)
      .build();
   RouteBuilder("v1/alarms/:alarm-id/ai-comment")
      .POST(H_AlarmAiComment)
      .build();
   RouteBuilder("v1/alarms/:alarm-id/comments")
      .GET(H_AlarmComments)
      .POST(H_AlarmCommentCreate)
      .build();
   RouteBuilder("v1/alarms/:alarm-id/comments/:comment-id")
      .PUT(H_AlarmCommentUpdate)
      .DELETE(H_AlarmCommentDelete)
      .build();
   RouteBuilder("v1/alarms/:alarm-id/events")
      .GET(H_AlarmEvents)
      .build();
   RouteBuilder("v1/alarms/:alarm-id/resolve")
      .POST(H_AlarmResolve)
      .build();
   RouteBuilder("v1/alarms/:alarm-id/terminate")
      .POST(H_AlarmTerminate)
      .build();
   RouteBuilder("v1/incidents")
      .GET(H_Incidents)
      .POST(H_IncidentCreate)
      .build();
   RouteBuilder("v1/incidents/:incident-id")
      .GET(H_IncidentDetails)
      .PUT(H_IncidentUpdate)
      .build();
   RouteBuilder("v1/incidents/:incident-id/state")
      .POST(H_IncidentChangeState)
      .build();
   RouteBuilder("v1/incidents/:incident-id/assign")
      .POST(H_IncidentAssign)
      .build();
   RouteBuilder("v1/incidents/:incident-id/comments")
      .POST(H_IncidentAddComment)
      .build();
   RouteBuilder("v1/incidents/:incident-id/alarms")
      .POST(H_IncidentLinkAlarm)
      .build();
   RouteBuilder("v1/incidents/:incident-id/alarms/:alarm-id")
      .DELETE(H_IncidentUnlinkAlarm)
      .build();
   RouteBuilder("v1/incidents/:incident-id/activity")
      .GET(H_IncidentActivity)
      .build();
   RouteBuilder("v1/asset-management-schema")
      .GET(H_AssetManagementSchema)
      .POST(H_AssetAttributeCreate)
      .build();
   RouteBuilder("v1/asset-management-schema/:attribute-name")
      .GET(H_AssetAttributeDetails)
      .PUT(H_AssetAttributeUpdate)
      .DELETE(H_AssetAttributeDelete)
      .build();
   RouteBuilder("v1/cloud-connectors")
      .GET(H_CloudConnectors)
      .build();
   RouteBuilder("v1/traffic-connectors")
      .GET(H_TrafficConnectors)
      .build();
   RouteBuilder("v1/event-processing-policy/chains")
      .GET(H_EventProcessingPolicyChains)
      .POST(H_EventProcessingPolicyChainCreate)
      .build();
   RouteBuilder("v1/event-processing-policy/chains/:chain-id")
      .GET(H_EventProcessingPolicyChain)
      .PUT(H_EventProcessingPolicyChainUpdate)
      .DELETE(H_EventProcessingPolicyChainDelete)
      .build();
   RouteBuilder("v1/event-processing-policy/chains/:chain-id/callers")
      .GET(H_EventProcessingPolicyChainCallers)
      .build();
   RouteBuilder("v1/event-processing-policy/chains/:chain-id/rules")
      .PUT(H_EventProcessingPolicyChainRulesUpdate)
      .PATCH(H_EventProcessingPolicyChainRulesMerge)
      .build();
   RouteBuilder("v1/event-processing-policy/rules/:rule-guid")
      .GET(H_EventProcessingPolicyRule)
      .build();
   RouteBuilder("v1/events")
      .POST(H_EventPost)
      .build();
   RouteBuilder("v1/event-templates")
      .GET(H_EventTemplates)
      .POST(H_EventTemplateCreate)
      .build();
   RouteBuilder("v1/event-templates/:event-code")
      .GET(H_EventTemplateDetails)
      .PUT(H_EventTemplateUpdate)
      .DELETE(H_EventTemplateDelete)
      .build();
   RouteBuilder("v1/execute-script")
      .POST(H_ExecuteScript)
      .build();
   RouteBuilder("v1/data-collection/current-values")
      .POST(H_DataCollectionCurrentValuesBulk)
      .build();
   RouteBuilder("v1/dci-retention-policies")
      .GET(H_RetentionPolicies)
      .POST(H_RetentionPolicyCreate)
      .build();
   RouteBuilder("v1/dci-retention-policies/:policy-id")
      .GET(H_RetentionPolicyDetails)
      .PUT(H_RetentionPolicyUpdate)
      .DELETE(H_RetentionPolicyDelete)
      .build();
   RouteBuilder("v1/dci-summary-tables")
      .GET(H_SummaryTables)
      .POST(H_SummaryTableCreate)
      .build();
   RouteBuilder("v1/dci-summary-tables/:table-id")
      .GET(H_SummaryTableDetails)
      .PUT(H_SummaryTableUpdate)
      .DELETE(H_SummaryTableDelete)
      .build();
   RouteBuilder("v1/dci-summary-tables/:table-id/query")
      .POST(H_QuerySummaryTable)
      .build();
   RouteBuilder("v1/dci-summary-tables/adhoc-query")
      .POST(H_QueryAdHocSummaryTable)
      .build();
   RouteBuilder("v1/connection-history")
      .GET(H_GetConnectionHistory)
      .build();
   RouteBuilder("v1/find/ip-address")
      .GET(H_FindIpAddress)
      .build();
   RouteBuilder("v1/find/mac-address")
      .GET(H_FindMacAddress)
      .build();
   RouteBuilder("v1/geo-areas")
      .GET(H_GeoAreas)
      .POST(H_GeoAreaCreate)
      .build();
   RouteBuilder("v1/geo-areas/:area-id")
      .GET(H_GeoAreaDetails)
      .PUT(H_GeoAreaUpdate)
      .DELETE(H_GeoAreaDelete)
      .build();
   RouteBuilder("v1/object-categories")
      .GET(H_ObjectCategories)
      .POST(H_ObjectCategoryCreate)
      .build();
   RouteBuilder("v1/object-categories/:category-id")
      .GET(H_ObjectCategoryDetails)
      .PUT(H_ObjectCategoryUpdate)
      .DELETE(H_ObjectCategoryDelete)
      .build();
   RouteBuilder("v1/image-library")
      .GET(H_ImageLibrary)
      .POST(H_ImageLibraryCreate)
      .acceptImage()
      .acceptBinary()
      .acceptJson(false)
      .build();
   RouteBuilder("v1/image-library/:guid")
      .GET(H_ImageLibraryDetails)
      .PUT(H_ImageLibraryUpdate)
      .DELETE(H_ImageLibraryDelete)
      .acceptImage()
      .acceptBinary()
      .acceptJson(false)
      .build();
   RouteBuilder("v1/image-library/:guid/data")
      .GET(H_ImageLibraryData)
      .build();
   RouteBuilder("v1/notification-channels")
      .GET(H_NotificationChannels)
      .POST(H_NotificationChannelCreate)
      .build();
   RouteBuilder("v1/notification-channels/:channel-name")
      .GET(H_NotificationChannelDetails)
      .PUT(H_NotificationChannelUpdate)
      .DELETE(H_NotificationChannelDelete)
      .build();
   RouteBuilder("v1/notification-channels/:channel-name/clear-queue")
      .POST(H_NotificationChannelClearQueue)
      .build();
   RouteBuilder("v1/notification-channels/:channel-name/rename")
      .POST(H_NotificationChannelRename)
      .build();
   RouteBuilder("v1/notification-channels/:channel-name/send")
      .POST(H_NotificationChannelSend)
      .build();
   RouteBuilder("v1/notification-drivers")
      .GET(H_NotificationDrivers)
      .build();
   RouteBuilder("v1/event-forwarders")
      .GET(H_EventForwarders)
      .POST(H_EventForwarderCreate)
      .build();
   RouteBuilder("v1/event-forwarders/:forwarder-name")
      .GET(H_EventForwarderDetails)
      .PUT(H_EventForwarderUpdate)
      .DELETE(H_EventForwarderDelete)
      .build();
   RouteBuilder("v1/event-forwarders/:forwarder-name/rename")
      .POST(H_EventForwarderRename)
      .build();
   RouteBuilder("v1/event-forwarder-drivers")
      .GET(H_EventForwarderDrivers)
      .build();
   RouteBuilder("v1/chat-bots")
      .GET(H_ChatBots)
      .POST(H_ChatBotCreate)
      .build();
   RouteBuilder("v1/chat-bots/:bot-name")
      .GET(H_ChatBotDetails)
      .PUT(H_ChatBotUpdate)
      .DELETE(H_ChatBotDelete)
      .build();
   RouteBuilder("v1/chat-bots/:bot-name/rename")
      .POST(H_ChatBotRename)
      .build();
   RouteBuilder("v1/chat-bot-drivers")
      .GET(H_ChatBotDrivers)
      .build();
   RouteBuilder("v1/kpi/catalog")
      .GET(H_KpiCatalog)
      .build();
   RouteBuilder("v1/log-parsers/:parser-type")
      .GET(H_LogParser)
      .PUT(H_LogParserUpdate)
      .build();
   RouteBuilder("v1/logs")
      .GET(H_Logs)
      .build();
   RouteBuilder("v1/logs/:log-name")
      .GET(H_LogDetails)
      .build();
   RouteBuilder("v1/logs/:log-name/query")
      .POST(H_LogQuery)
      .build();
   RouteBuilder("v1/logs/:log-name/query-sql")
      .POST(H_LogQuerySql)
      .build();
   RouteBuilder("v1/logs/:log-name/records/:record-id")
      .GET(H_LogRecord)
      .build();
   RouteBuilder("v1/mapping-tables")
      .GET(H_MappingTables)
      .POST(H_MappingTableCreate)
      .build();
   RouteBuilder("v1/mapping-tables/:table-id")
      .GET(H_MappingTableDetails)
      .PUT(H_MappingTableUpdate)
      .DELETE(H_MappingTableDelete)
      .build();
   RouteBuilder("v1/mobile-agent/report")
      .POST(H_MobileAgentReport)
      .noauth()  // Authenticated by agent token of mobile device, not by user token
      .build();
   RouteBuilder("v1/persistent-storage")
      .GET(H_PersistentStorage)
      .build();
   RouteBuilder("v1/persistent-storage/:key")
      .GET(H_PersistentStorageEntry)
      .PUT(H_PersistentStorageEntryUpdate)
      .DELETE(H_PersistentStorageEntryDelete)
      .build();
   RouteBuilder("v1/grafana/infinity/alarms")
      .POST(H_GrafanaGetAlarms)
      .build();
   RouteBuilder("v1/grafana/infinity/object-query")
      .POST(H_GrafanaGetObjectQuery)
      .build();
   RouteBuilder("v1/grafana/infinity/summary-table")
      .POST(H_GrafanaGetSummaryTable)
      .build();
   RouteBuilder("v1/grafana/objects/:object-id/dci-list")
      .GET(H_GrafanaDciList)
      .build();
   RouteBuilder("v1/grafana/objects-status")
      .POST(H_GrafanaGetObjectsStatus)
      .build();
   RouteBuilder("v1/grafana/object-list")
      .GET(H_GrafanaObjectList)
      .build();
   RouteBuilder("v1/grafana/summary-table-list")
      .GET(H_GrafanaSummaryTablesList)
      .build();
   RouteBuilder("v1/grafana/query-list")
      .GET(H_GrafanaObjectQueryList)
      .build();
   RouteBuilder("v1/object-tools")
      .GET(H_ObjectTools)
      .POST(H_ObjectToolCreate)
      .build();
   RouteBuilder("v1/object-tools/:tool-id")
      .GET(H_ObjectToolDetails)
      .PUT(H_ObjectToolUpdate)
      .DELETE(H_ObjectToolDelete)
      .build();
   RouteBuilder("v1/object-tools/:tool-id/disable")
      .POST(H_ObjectToolDisable)
      .build();
   RouteBuilder("v1/object-tools/:tool-id/enable")
      .POST(H_ObjectToolEnable)
      .build();
   RouteBuilder("v1/object-tools/:tool-id/execute")
      .POST(H_ObjectToolExecute)
      .build();
   RouteBuilder("v1/object-tools/output/:token")
      .GET([](Context *context) { context->setErrorResponse("WebSocket connection required"); return 426; })
      .upgradeProtocol(WS_ToolOutputConnect)
      .noauth()  // Token-based auth
      .build();
   RouteBuilder("v1/objects")
      .GET(H_Objects)
      .POST(H_ObjectCreate)
      .build();
   RouteBuilder("v1/objects/:object-id")
      .GET(H_ObjectDetails)
      .PATCH(H_ObjectPropertiesUpdate)
      .DELETE(H_ObjectDelete)
      .build();
   RouteBuilder("v1/objects/:object-id/availability")
      .GET(H_BusinessServiceAvailability)
      .build();
   RouteBuilder("v1/objects/:object-id/business-service-checks")
      .GET(H_BusinessServiceChecks)
      .POST(H_BusinessServiceCheckCreate)
      .build();
   RouteBuilder("v1/objects/:object-id/business-service-checks/:check-id")
      .GET(H_BusinessServiceCheckDetails)
      .PATCH(H_BusinessServiceCheckUpdate)
      .DELETE(H_BusinessServiceCheckDelete)
      .build();
   RouteBuilder("v1/objects/:object-id/floor-plan")
      .GET(H_RoomFloorPlan)
      .build();
   RouteBuilder("v1/objects/:object-id/floor-plan/passive-elements")
      .POST(H_RoomPassiveElementCreate)
      .build();
   RouteBuilder("v1/objects/:object-id/floor-plan/passive-elements/:element-id")
      .PATCH(H_RoomPassiveElementUpdate)
      .DELETE(H_RoomPassiveElementDelete)
      .build();
   RouteBuilder("v1/objects/:object-id/rack-layout")
      .GET(H_RackLayout)
      .build();
   RouteBuilder("v1/objects/:object-id/rack-layout/passive-elements")
      .POST(H_RackPassiveElementCreate)
      .build();
   RouteBuilder("v1/objects/:object-id/rack-layout/passive-elements/:element-id")
      .PATCH(H_RackPassiveElementUpdate)
      .DELETE(H_RackPassiveElementDelete)
      .build();
   RouteBuilder("v1/objects/:object-id/chassis-layout")
      .GET(H_ChassisLayout)
      .build();
   RouteBuilder("v1/objects/:object-id/change-zone")
      .POST(H_ObjectChangeZone)
      .build();
   RouteBuilder("v1/objects/:object-id/children")
      .GET(H_ObjectChildren)
      .build();
   RouteBuilder("v1/objects/:object-id/children/:child-id")
      .PUT(H_ObjectBindChild)
      .DELETE(H_ObjectUnbindChild)
      .build();
   RouteBuilder("v1/objects/:object-id/mobile-device-token")
      .POST(H_MobileDeviceTokenIssue)
      .DELETE(H_MobileDeviceTokenRevoke)
      .build();
   RouteBuilder("v1/objects/:object-id/move")
      .POST(H_ObjectMove)
      .build();
   RouteBuilder("v1/objects/:object-id/custom-attributes")
      .GET(H_ObjectCustomAttributes)
      .build();
   RouteBuilder("v1/objects/:object-id/custom-attributes/:name")
      .PUT(H_ObjectCustomAttributeUpdate)
      .DELETE(H_ObjectCustomAttributeDelete)
      .build();
   RouteBuilder("v1/objects/:object-id/asset-properties")
      .GET(H_ObjectAssetProperties)
      .build();
   RouteBuilder("v1/objects/:object-id/asset-properties/:name")
      .PUT(H_ObjectAssetPropertyUpdate)
      .DELETE(H_ObjectAssetPropertyDelete)
      .build();
   RouteBuilder("v1/objects/:object-id/asset-link")
      .PUT(H_ObjectAssetLink)
      .DELETE(H_ObjectAssetUnlink)
      .build();
   RouteBuilder("v1/objects/:object-id/responsible-users")
      .GET(H_ObjectResponsibleUsers)
      .build();
   RouteBuilder("v1/objects/:object-id/responsible-users/:user-id")
      .PUT(H_ObjectResponsibleUserUpdate)
      .DELETE(H_ObjectResponsibleUserDelete)
      .build();
   RouteBuilder("v1/objects/:object-id/dashboards")
      .PUT(H_ObjectDashboards)
      .build();
   RouteBuilder("v1/objects/:object-id/trusted-objects")
      .PUT(H_ObjectTrustedObjects)
      .build();
   RouteBuilder("v1/objects/:object-id/urls")
      .GET(H_ObjectUrls)
      .POST(H_ObjectUrlCreate)
      .build();
   RouteBuilder("v1/objects/:object-id/urls/:url-id")
      .PUT(H_ObjectUrlUpdate)
      .DELETE(H_ObjectUrlDelete)
      .build();
   RouteBuilder("v1/objects/:object-id/location")
      .PATCH(H_ObjectLocationUpdate)
      .build();
   RouteBuilder("v1/objects/:object-id/physical-placement")
      .PATCH(H_ObjectPhysicalPlacementUpdate)
      .build();
   RouteBuilder("v1/objects/:object-id/status-calculation")
      .PATCH(H_ObjectStatusCalculationUpdate)
      .build();
   RouteBuilder("v1/objects/:object-id/access-rights")
      .GET(H_ObjectAccessRights)
      .PUT(H_ObjectAccessRightsUpdate)
      .build();
   RouteBuilder("v1/objects/:object-id/dashboard")
      .GET(H_ObjectDashboard)
      .PUT(H_ObjectDashboardUpdate)
      .build();
   RouteBuilder("v1/objects/:object-id/map")
      .GET(H_ObjectNetworkMap)
      .PUT(H_ObjectNetworkMapUpdate)
      .build();

   RouteBuilder("v1/objects/:object-id/poll/:poll-type")
      .POST(H_ObjectPoll)
      .build();

   RouteBuilder("v1/objects/:object-id/polling")
      .GET(H_ObjectPollingGet)
      .PATCH(H_ObjectPollingUpdate)
      .build();

   RouteBuilder("v1/objects/:object-id/auto-bind")
      .PATCH(H_ObjectAutoBindUpdate)
      .build();

   RouteBuilder("v1/objects/:object-id/facility")
      .GET(H_ObjectFacilityGet)
      .PATCH(H_ObjectFacilityUpdate)
      .build();
   RouteBuilder("v1/objects/:object-id/power-domain")
      .GET(H_ObjectPowerDomainGet)
      .PATCH(H_ObjectPowerDomainUpdate)
      .build();
   RouteBuilder("v1/objects/:object-id/cooling-zone")
      .GET(H_ObjectCoolingZoneGet)
      .PATCH(H_ObjectCoolingZoneUpdate)
      .build();
   RouteBuilder("v1/objects/:object-id/room")
      .GET(H_ObjectRoomGet)
      .PATCH(H_ObjectRoomUpdate)
      .build();
   RouteBuilder("v1/objects/:object-id/room-placement")
      .GET(H_ObjectRoomPlacementGet)
      .PATCH(H_ObjectRoomPlacementUpdate)
      .build();

   RouteBuilder("v1/objects/:object-id/snmp")
      .GET(H_ObjectSNMPGet)
      .PATCH(H_ObjectSNMPUpdate)
      .build();
   RouteBuilder("v1/objects/:object-id/snmp-walk")
      .POST(H_ObjectSnmpWalk)
      .build();
   RouteBuilder("v1/objects/:object-id/agent")
      .GET(H_ObjectAgentGet)
      .PATCH(H_ObjectAgentUpdate)
      .build();
   RouteBuilder("v1/objects/:object-id/agent-log")
      .GET(H_ObjectAgentLog)
      .build();
   RouteBuilder("v1/objects/:object-id/agent-policies")
      .GET(H_AgentPolicies)
      .POST(H_AgentPolicyCreate)
      .build();
   RouteBuilder("v1/objects/:object-id/agent-policies/deploy")
      .POST(H_AgentPolicyDeploy)
      .build();
   RouteBuilder("v1/objects/:object-id/agent-policies/:policy-guid")
      .GET(H_AgentPolicyDetails)
      .PUT(H_AgentPolicyUpdate)
      .DELETE(H_AgentPolicyDelete)
      .build();
   RouteBuilder("v1/objects/:object-id/agent-policies/:policy-guid/files/:file-guid")
      .GET(H_AgentPolicyFileDownload)
      .PUT(H_AgentPolicyFileUpload)
      .acceptBinary()
      .acceptJson(false)
      .build();
   RouteBuilder("v1/objects/:object-id/data-collection/available-metrics/agent")
      .GET(H_AvailableAgentMetrics)
      .build();
   RouteBuilder("v1/objects/:object-id/data-collection/available-metrics/bacnet")
      .GET(H_AvailableBACnetMetrics)
      .build();
   RouteBuilder("v1/objects/:object-id/data-collection/available-metrics/device-driver")
      .GET(H_AvailableDeviceDriverMetrics)
      .build();
   RouteBuilder("v1/objects/:object-id/kpi")
      .GET(H_KpiStatus)
      .build();
   RouteBuilder("v1/objects/:object-id/kpi/compute")
      .POST(H_KpiCompute)
      .build();
   RouteBuilder("v1/objects/:object-id/kpi/declarations")
      .GET(H_KpiDeclarations)
      .POST(H_KpiDeclarationCreate)
      .build();
   RouteBuilder("v1/objects/:object-id/kpi/gap-map")
      .GET(H_KpiGapMap)
      .build();
   RouteBuilder("v1/objects/:object-id/kpi/ledger")
      .GET(H_KpiLedger)
      .POST(H_KpiLedgerEntryCreate)
      .build();
   RouteBuilder("v1/objects/:object-id/kpi/ledger/qualification")
      .GET(H_KpiLedgerQualification)
      .build();
   RouteBuilder("v1/objects/:object-id/kpi/ledger/:entry-id/supersede")
      .POST(H_KpiLedgerEntrySupersede)
      .build();
   RouteBuilder("v1/objects/:object-id/kpi/metering-profile")
      .GET(H_KpiMeteringProfile)
      .build();
   RouteBuilder("v1/objects/:object-id/kpi/metering-profile/:slot")
      .PUT(H_KpiMeteringProfileRecordUpdate)
      .DELETE(H_KpiMeteringProfileRecordDelete)
      .build();
   RouteBuilder("v1/objects/:object-id/kpi/model-parameter-sets")
      .GET(H_KpiModelParameterSets)
      .POST(H_KpiModelParameterSetCreate)
      .build();
   RouteBuilder("v1/objects/:object-id/kpi/model-parameter-sets/:set-id/supersede")
      .POST(H_KpiModelParameterSetSupersede)
      .build();
   RouteBuilder("v1/objects/:object-id/kpi/proxies")
      .GET(H_KpiProxies)
      .POST(H_KpiProxyCreate)
      .build();
   RouteBuilder("v1/objects/:object-id/kpi/proxies/:proxy-id/end")
      .POST(H_KpiProxyEnd)
      .build();
   RouteBuilder("v1/objects/:object-id/kpi/proxies/:proxy-id/supersede")
      .POST(H_KpiProxySupersede)
      .build();
   RouteBuilder("v1/objects/:object-id/kpi/recompute")
      .POST(H_KpiRecompute)
      .build();
   RouteBuilder("v1/objects/:object-id/kpi/records")
      .GET(H_KpiDailyRecords)
      .build();
   RouteBuilder("v1/objects/:object-id/kpi/resync")
      .POST(H_KpiResync)
      .build();
   RouteBuilder("v1/objects/:object-id/kpi/snapshots")
      .GET(H_KpiSnapshots)
      .POST(H_KpiSnapshotFreeze)
      .build();
   RouteBuilder("v1/objects/:object-id/kpi/snapshots/:snapshot-id")
      .GET(H_KpiSnapshotContent)
      .build();
   RouteBuilder("v1/objects/:object-id/kpi/window")
      .GET(H_KpiWindow)
      .build();
   RouteBuilder("v1/objects/:object-id/data-collection/current-values")
      .GET(H_DataCollectionCurrentValues)
      .build();
   RouteBuilder("v1/objects/:object-id/data-collection/:dci-id/history")
      .GET(H_DataCollectionHistory)
      .build();
   RouteBuilder("v1/objects/:object-id/data-collection/:dci-id/table-value")
      .GET(H_DataCollectionTableValue)
      .build();
   RouteBuilder("v1/objects/:object-id/data-collection/performance-view")
      .GET(H_PerformanceViewDCIs)
      .build();
   RouteBuilder("v1/objects/:object-id/data-collection/query-metric")
      .GET(H_QueryMetric)
      .build();
   RouteBuilder("v1/objects/:object-id/data-collection/query-table")
      .GET(H_QueryTable)
      .build();
   RouteBuilder("v1/objects/:object-id/data-collection/configuration")
      .GET(H_DataCollectionConfigList)
      .POST(H_DataCollectionConfigCreate)
      .build();
   RouteBuilder("v1/objects/:object-id/data-collection/configuration/:dci-id")
      .GET(H_DataCollectionConfigGet)
      .PATCH(H_DataCollectionConfigUpdate)
      .DELETE(H_DataCollectionConfigDelete)
      .build();
   RouteBuilder("v1/objects/:object-id/data-collection/configuration/:dci-id/regenerate-anomaly-profile")
      .POST(H_DataCollectionRegenerateAnomalyProfile)
      .build();
   RouteBuilder("v1/objects/:object-id/device-config-backups")
      .GET(H_DeviceConfigBackups)
      .build();
   RouteBuilder("v1/objects/:object-id/device-config-backups/:backup-id")
      .GET(H_DeviceConfigBackupDetails)
      .build();
   RouteBuilder("v1/objects/:object-id/decommission")
      .POST(H_ObjectDecommission)
      .build();
   RouteBuilder("v1/objects/:object-id/execute-agent-command")
      .POST(H_ObjectExecuteAgentCommand)
      .build();
   RouteBuilder("v1/objects/:object-id/execute-dashboard-script")
      .POST(H_ObjectExecuteDashboardScript)
      .build();
   RouteBuilder("v1/objects/:object-id/execute-script")
      .POST(H_ObjectExecuteScript)
      .build();
   RouteBuilder("v1/objects/:object-id/expand-text")
      .POST(H_ObjectExpandText)
      .build();
   RouteBuilder("v1/objects/:object-id/remote-control")
      .POST(H_ObjectRemoteControl)
      .build();
   RouteBuilder("v1/objects/:object-id/ssh-terminal")
      .POST(H_ObjectSshTerminalCreate)  // Open SSH channel, get WebSocket token
      .build();
   RouteBuilder("v1/objects/:object-id/recommission")
      .POST(H_ObjectRecommission)
      .build();
   RouteBuilder("v1/objects/:object-id/backup-device-config")
      .POST(H_DeviceConfigBackupStart)
      .build();
   RouteBuilder("v1/objects/:object-id/restore-device-config")
      .POST(H_DeviceConfigRestore)
      .build();
   RouteBuilder("v1/objects/:object-id/set-maintenance")
      .POST(H_ObjectSetMaintenance)
      .build();
   RouteBuilder("v1/objects/:object-id/set-managed")
      .POST(H_ObjectSetManaged)
      .build();
   RouteBuilder("v1/objects/:object-id/unbind-agent-tunnel")
      .POST(H_ObjectUnbindAgentTunnel)
      .build();
   RouteBuilder("v1/objects/:object-id/wake-up")
      .POST(H_ObjectWakeUp)
      .build();
   RouteBuilder("v1/objects/:object-id/status-explanation")
      .GET(H_ObjectStatusExplanation)
      .build();
   RouteBuilder("v1/objects/:object-id/object-tools")
      .GET(H_ObjectToolsForObject)
      .build();
   RouteBuilder("v1/objects/:object-id/sub-tree")
      .GET(H_ObjectSubTree)
      .build();
   RouteBuilder("v1/objects/:object-id/take-screenshot")
      .GET(H_TakeScreenshot)
      .build();
   RouteBuilder("v1/objects/:object-id/topology/ip")
      .GET(H_TopologyIP)
      .build();
   RouteBuilder("v1/objects/:object-id/topology/internal")
      .GET(H_TopologyInternal)
      .build();
   RouteBuilder("v1/objects/:object-id/topology/l2")
      .GET(H_TopologyL2)
      .build();
   RouteBuilder("v1/objects/:object-id/topology/ospf")
      .GET(H_TopologyOSPF)
      .build();
   RouteBuilder("v1/objects/:object-id/network-path/ip")
      .GET(H_NetworkPathIP)
      .build();
   RouteBuilder("v1/objects/:object-id/network-path/l2")
      .GET(H_NetworkPathL2)
      .build();
   RouteBuilder("v1/objects/:object-id/arp-cache")
      .GET(H_ArpCache)
      .build();
   RouteBuilder("v1/objects/:object-id/routing-table")
      .GET(H_RoutingTable)
      .build();
   RouteBuilder("v1/objects/:object-id/link-layer-neighbors")
      .GET(H_LinkLayerNeighbors)
      .build();
   RouteBuilder("v1/objects/:object-id/switch-forwarding-database")
      .GET(H_SwitchForwardingDatabase)
      .build();
   RouteBuilder("v1/objects/:object-id/dhcp/leases")
      .GET(H_DhcpLeases)
      .build();
   RouteBuilder("v1/objects/:object-id/dhcp/scopes")
      .GET(H_DhcpScopes)
      .build();
   RouteBuilder("v1/objects/:object-id/wireless/radios")
      .GET(H_WirelessRadios)
      .build();
   RouteBuilder("v1/objects/:object-id/wireless/stations")
      .GET(H_WirelessStations)
      .build();
   RouteBuilder("v1/objects/:object-id/traffic/active-hosts")
      .GET(H_TrafficActiveHosts)
      .build();
   RouteBuilder("v1/objects/:object-id/traffic/peers")
      .GET(H_TrafficHostPeers)
      .build();
   RouteBuilder("v1/objects/:object-id/traffic/timeseries")
      .GET(H_TrafficTimeseries)
      .build();
   RouteBuilder("v1/objects/:object-id/hardware-inventory")
      .GET(H_HardwareInventory)
      .build();
   RouteBuilder("v1/objects/:object-id/physical-components")
      .GET(H_PhysicalComponents)
      .build();
   RouteBuilder("v1/objects/:object-id/software-inventory")
      .GET(H_SoftwareInventory)
      .build();
   RouteBuilder("v1/objects/:object-id/user-sessions")
      .GET(H_UserSessions)
      .build();
   RouteBuilder("v1/objects/details")
      .POST(H_ObjectDetailsBulk)
      .build();
   RouteBuilder("v1/objects/changes")
      .GET(H_ObjectChanges)
      .build();
   RouteBuilder("v1/objects/changes/stream")
      .POST(H_ObjectChangeStreamCreate)
      .build();
   RouteBuilder("v1/objects/changes/stream/:token")
      .GET([](Context *context) { context->setErrorResponse("WebSocket connection required"); return 426; })
      .upgradeProtocol(WS_ObjectChangeStreamConnect)
      .noauth()  // Token-based auth
      .build();
   RouteBuilder("v1/objects/query")
      .POST(H_ObjectQuery)
      .build();
   RouteBuilder("v1/objects/search")
      .POST(H_ObjectSearch)
      .build();
   RouteBuilder("v1/polls/output/:token")
      .GET([](Context *context) { context->setErrorResponse("WebSocket connection required"); return 426; })
      .upgradeProtocol(WS_PollOutputConnect)
      .noauth()  // Token-based auth
      .build();
   RouteBuilder("v1/push-data")
      .POST(H_PushData)
      .build();
   RouteBuilder("v1/scheduled-task-handlers")
      .GET(H_ScheduledTaskHandlers)
      .build();
   RouteBuilder("v1/scheduled-tasks")
      .GET(H_ScheduledTasks)
      .POST(H_ScheduledTaskCreate)
      .build();
   RouteBuilder("v1/scheduled-tasks/:task-id")
      .GET(H_ScheduledTaskDetails)
      .PUT(H_ScheduledTaskUpdate)
      .DELETE(H_ScheduledTaskDelete)
      .build();
   RouteBuilder("v1/script-executions/output/:token")
      .GET([](Context *context) { context->setErrorResponse("WebSocket connection required"); return 426; })
      .upgradeProtocol(WS_ScriptOutputConnect)
      .noauth()  // Token-based auth
      .build();
   RouteBuilder("v1/script-executions/:execution-id/stop")
      .POST(H_ScriptExecutionStop)
      .build();
   RouteBuilder("v1/script-library")
      .GET(H_ScriptLibrary)
      .POST(H_ScriptCreate)
      .build();
   RouteBuilder("v1/script-library/compile")
      .POST(H_ScriptCompile)
      .build();
   RouteBuilder("v1/script-library/:script-id")
      .GET(H_ScriptDetails)
      .PUT(H_ScriptUpdate)
      .DELETE(H_ScriptDelete)
      .build();
   RouteBuilder("v1/snmp-mib")
      .GET(H_GetMibNode)
      .build();
   RouteBuilder("v1/snmp-mib/search")
      .GET(H_SearchMib)
      .build();
   RouteBuilder("v1/snmp-mib/:oid")
      .GET(H_GetMibNode)
      .build();
   RouteBuilder("v1/snmp-walks/output/:token")
      .GET([](Context *context) { context->setErrorResponse("WebSocket connection required"); return 426; })
      .upgradeProtocol(WS_SnmpWalkOutputConnect)
      .noauth()  // Token-based auth
      .build();
   RouteBuilder("v1/snmp-trap-mappings")
      .GET(H_SnmpTrapMappings)
      .POST(H_SnmpTrapMappingCreate)
      .build();
   RouteBuilder("v1/snmp-trap-mappings/:trap-id")
      .GET(H_SnmpTrapMappingDetails)
      .PUT(H_SnmpTrapMappingUpdate)
      .DELETE(H_SnmpTrapMappingDelete)
      .build();
   RouteBuilder("v1/ssh-keys")
      .GET(H_SshKeys)
      .POST(H_SshKeyCreate)
      .build();
   RouteBuilder("v1/ssh-keys/:key-id")
      .GET(H_SshKeyDetails)
      .PUT(H_SshKeyUpdate)
      .DELETE(H_SshKeyDelete)
      .build();
   RouteBuilder("v1/server-actions")
      .GET(H_ServerActions)
      .POST(H_ServerActionCreate)
      .build();
   RouteBuilder("v1/server-actions/:action-id")
      .GET(H_ServerActionDetails)
      .PUT(H_ServerActionUpdate)
      .DELETE(H_ServerActionDelete)
      .build();
   RouteBuilder("v1/server-config")
      .GET(H_ServerConfigVariables)
      .build();
   RouteBuilder("v1/server-files")
      .GET(H_ServerFiles)
      .build();
   RouteBuilder("v1/server-files/:file-name")
      .GET(H_ServerFileDownload)
      .PUT(H_ServerFileUpload)
      .DELETE(H_ServerFileDelete)
      .acceptBinary()
      .acceptJson(false)
      .build();
   RouteBuilder("v1/server-files/:file-name/rename")
      .POST(H_ServerFileRename)
      .build();
   RouteBuilder("v1/server-config/:name")
      .GET(H_ServerConfigVariableDetails)
      .PUT(H_ServerConfigVariableUpdate)
      .DELETE(H_ServerConfigVariableDelete)
      .build();
   RouteBuilder("v1/server-config/:name/reset")
      .POST(H_ServerConfigVariableReset)
      .build();
   RouteBuilder("v1/server-console/execute")
      .POST(H_ServerConsoleExecute)
      .build();
   RouteBuilder("v1/server-console/session")
      .POST(H_ServerConsoleSessionCreate)  // Create session, get token
      .build();
   RouteBuilder("v1/server-console/session/:token")
      .GET([](Context *context) { context->setErrorResponse("WebSocket connection required"); return 426; })
      .upgradeProtocol(WS_ServerConsoleConnect)
      .noauth()  // Token-based auth
      .build();
   RouteBuilder("v1/server-info")
      .GET(H_ServerInfo)
      .build();
   RouteBuilder("v1/status")
      .GET(H_Status)
      .build();
   RouteBuilder("v1/user-directory")
      .GET(H_UserDirectory)
      .build();
   RouteBuilder("v1/user-groups")
      .GET(H_UserGroups)
      .POST(H_UserGroupCreate)
      .build();
   RouteBuilder("v1/user-groups/:group-id")
      .GET(H_UserGroupDetails)
      .PUT(H_UserGroupUpdate)
      .DELETE(H_UserGroupDelete)
      .build();
   RouteBuilder("v1/users")
      .GET(H_Users)
      .POST(H_UserCreate)
      .build();
   RouteBuilder("v1/users/:user-id")
      .GET(H_UserDetails)
      .PUT(H_UserUpdate)
      .DELETE(H_UserDelete)
      .build();
   RouteBuilder("v1/users/:user-id/password")
      .POST(H_UserSetPassword)
      .build();
   RouteBuilder("v1/users/:user-id/tokens")
      .GET(H_UserTokens)
      .POST(H_UserTokenCreate)
      .build();
   RouteBuilder("v1/users/:user-id/tokens/:token-id")
      .DELETE(H_UserTokenDelete)
      .build();
   RouteBuilder("v1/token-scopes")
      .GET(H_TokenScopes)
      .build();
   RouteBuilder("v1/users/:user-id/variables")
      .GET(H_UserVariables)
      .build();
   RouteBuilder("v1/users/:user-id/variables/:variable-name")
      .GET(H_UserVariable)
      .PUT(H_UserVariableUpdate)
      .DELETE(H_UserVariableDelete)
      .build();
   RouteBuilder("v1/users/:user-id/2fa-bindings")
      .GET(H_User2FABindings)
      .build();
   RouteBuilder("v1/users/:user-id/2fa-bindings/:method-name")
      .PUT(H_User2FABindingUpdate)
      .DELETE(H_User2FABindingDelete)
      .build();
   RouteBuilder("v1/web-service-definitions")
      .GET(H_WebServiceDefinitions)
      .POST(H_WebServiceDefinitionCreate)
      .build();
   RouteBuilder("v1/web-service-definitions/:definition-id")
      .GET(H_WebServiceDefinitionDetails)
      .PUT(H_WebServiceDefinitionUpdate)
      .DELETE(H_WebServiceDefinitionDelete)
      .build();
   RouteBuilder("v1/tcp-proxy")
      .POST(H_TcpProxyCreate)  // Create session, get token
      .build();
   RouteBuilder("v1/tcp-proxy/:token")
      .GET([](Context *context) { context->setErrorResponse("WebSocket connection required"); return 426; })
      .upgradeProtocol(WS_TcpProxyConnect)
      .noauth()  // Token-based auth, not Bearer token
      .build();
   RouteBuilder("v1/ssh-terminal/:token")
      .GET([](Context *context) { context->setErrorResponse("WebSocket connection required"); return 426; })
      .upgradeProtocol(WS_SshTerminalConnect)
      .noauth()  // Token-based auth, not Bearer token
      .build();


   ThreadPoolScheduleRelative(g_mainThreadPool, 300000, CleanupExpiredTcpProxySessions);  // In 5 minutes
   ThreadPoolScheduleRelative(g_mainThreadPool, 300000, CleanupExpiredServerConsoleSessions);  // In 5 minutes
   ThreadPoolScheduleRelative(g_mainThreadPool, 60000, CleanupExpiredSshTerminalSessions);  // In 1 minute
   InitObjectChangeSessions();
   return true;
}

/**
 * Module entry point
 */
extern "C" bool __EXPORT NXM_Register(NXMODULE *module, Config *config)
{
   module->dwSize = sizeof(NXMODULE);
   wcscpy(module->name, L"WEBAPI");
   module->pfInitialize = InitModule;
   module->pfOnObjectChange = OnObjectChange;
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
