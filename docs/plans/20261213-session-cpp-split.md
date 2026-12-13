# Split session.cpp into per-domain files

## Overview

`src/server/core/session.cpp` has about 22,750 lines: 463 `ClientSession` methods and 35 helper definitions. The file is too large to read, review or edit as one unit.

This plan moves the method bodies, unchanged, into `session.cpp` plus 15 `session_<domain>.cpp` files and one private header. No file is larger than about 2,400 lines. The change has no effect on behaviour, on the NXCP protocol or on the `ClientSession` class.

Layer: server core only (`src/server/core`). No client library, UI, NXSL, WebAPI or schema change.

## Decisions

- **Move-only.** `ClientSession` stays one class. Its declaration in `nms_core.h` is not restructured. The `processRequest()` switch stays whole in `session.cpp`. The moved code gets no cleanup, no reformatting and no renames.
- **Branches: master, then `stable-7.0`.** The same script and the same map run on both, so a later cherry-pick of a handler change applies in both directions. `stable-6.2` and older keep the single file; backports there are ported by hand.
- **A cherry-pick of the split commit is not possible.** The branches differ by 620 and 287 commits, and about 30 items have other names or exist on one branch only. The split is made again on `stable-7.0` from that branch's own file.
- **Scripted.** A one-shot script cuts the file at top level by brace depth (comments and string literals ignored) and writes each item to the file that the map names. The script stops on a top-level item without a map entry. The script is not committed. The map is in this plan.
- **Order.** Items keep their original relative order inside each new file. Each item moves together with its leading doc comment.
- **Helpers.** Each static helper, struct and class moves with the one domain that uses it. The items in the next point are the only ones used by two files.
- **Shared items go to a new core-private header `src/server/core/session.h`**, listed in `EXTRA_DIST` like `nxcore.h` and `radius.h`, and included only by the session files that need it:
  - `struct LoginInfo`. `nms_core.h` has only its forward declaration. `~ClientSession` (in `session.cpp`) deletes `m_loginInfo`, and `login()` and the `authenticateUserBy*` methods (in `session_auth.cpp`) create and fill it. With the definition in `session_auth.cpp` only, the destructor deletes an incomplete type: this compiles with a warning, `~LoginInfo` does not run, and the 2FA token leaks.
  - `TRAP_CREATE` / `TRAP_UPDATE` / `TRAP_DELETE`, used by the dispatcher and by `editTrap`.
  - On `stable-7.0` only: `extern ThreadPool *g_dataCollectorThreadPool`, used by `sendServerStats` and `recalculateDCIValues`. On master it has one user and goes to that file.
- **`DEBUG_TAG`** (`client.session`) is defined in `session.cpp` and in `session_tools.cpp` (for `WaitForExecutorCompletion`).
- **Forward declarations** at the top of the file (function prototypes and `extern g_dataCollectorThreadPool`) each move to the file of their one user; the exception on `stable-7.0` is in the point above. `MAX_DCI_LIST_REQUEST_SIZE` and `MAX_EPP_SAVE_RULE_COUNT` move with their single users. `g_maxClientMessageSize` and `g_clientFirstPacketTimeout` stay in `session.cpp`.
- **Includes.** Each new file gets the licence header, `#include "nxcore.h"` and only the other includes it needs. A full copy of the original include block in each file was considered and not chosen. Accepted risk: a header that clang gets through another include can be absent on a compiler that is built only after the push. The full include block of the original file is the fallback for a file where that occurs.
- **Build.** The new names are added to the source list in `src/server/core/Makefile.am`. `Makefile.w32` takes `*.cpp` by wildcard and needs no change.
- **Commits.** One commit per branch that holds the move and nothing else. No issue reference: the change is not visible to users and must not show in the changelog. Subject: `split session.cpp into per-domain files (no functional changes)`. No push.
- **New handlers after the split** go into the file of their domain; a new domain gets a new file.
- Ruled out: `nms_core.h` for the shared items (installed header, the names would reach every module); `nxcore.h` for them (every core file would get `LoginInfo` and its two includes); a finer split of the configuration group than `session_config.cpp`, `session_definitions.cpp` and `session_tools.cpp`; per-domain dispatch functions or a command table (a rewrite of code that carries behaviour, not fit for `stable-7.0`); separate handler classes (touches private modules, large risk); the split on `stable-6.2`; a committed script.

## Facts from discovery

- The top level of the file is clean on both branches: brace depth returns to zero between all items, and all `#if` blocks that are not at the top of the file are inside function bodies. There is no `#undef`, `#pragma`, `using`, `typedef`, template or `inline` definition at top level.
- The file has no file-scope objects with constructors, so the split cannot change static initialisation order.
- Some names occur more than once at top level (overloads such as `terminate`, `sendFile`, `writeAuditLogWithValues`, `ScheduledTaskAuditDescription`). The map is keyed by name, so all items with one name go to one file. The key of a method of another class is the class name: `ClientSessionConsole` and `ClientSessionPollOutputWriter` in the map stand for the class and all its out-of-class members.
- No `ClientSession` method is defined in `private/` modules. `market.cpp` already defines four `ClientSession` methods, so methods outside `session.cpp` are an existing pattern.
- No CI configuration, semgrep rule or CLAUDE.md names `session.cpp`.
- One visible effect is accepted: diagnostics that record `__FILE__` and `__LINE__` (for example `DBConnectionPoolAcquireConnection()`, used in many handlers) name the new files after the split.
- `stable-7.0` has one more top-level include block (`psapi.h` on Windows) and one helper that master does not have (`DciCountCallback`, used by `sendServerStats`).
- Local `master` and `stable-7.0` were behind `origin` when the plan was written. Sizes and the "one branch only" marks below are from the local branches.
- With the map below, each static helper is in the same file as all its users on both branches, and no top-level item is without a map entry. A prototype parser, the plan-review agent and Codex each checked this against both trees.

## File map

`(master only)` and `(7.0 only)` mark names that exist on one branch. Sizes are estimates without headers and includes. `struct LoginInfo` and the `TRAP_*` defines are not in the lists: they go to `session.h`.

**`session.cpp`** (master ~2317 lines, stable-7.0 ~2364):
`ClientSessionConsole`, `socketPollerCallback`, `terminate`, `ClientSession`, `~ClientSession`, `start`, `checkFileTransfer`, `runHousekeeper`, `debugPrintf`, `writeAuditLog`, `writeAuditLogWithValues`, `isSubscribedTo`, `CloseDataCollectionConfiguration`, `readSocket`, `readMessage`, `finalize`, `processRequest`, `sendMessage`, `sendRawMessage`, `sendRawMessageAndDelete`, `postRawMessageAndDelete`, `sendFile`, `sendServerInfo`, `onNewEvent`, `notify`, `setupEncryption`, `changeSubscription`, `getBackgroundTaskState`, `openConsole`, `closeConsole`, `processConsoleCommand`, `getUserSessions`, `DciCountCallback` (7.0 only), `sendServerStats` (7.0 only)

**`session_ai.cpp`** (master ~786 lines, stable-7.0 ~786):
`queryAiAssistant`, `createAiAssistantChat`, `clearAiAssistantChat`, `deleteAiAssistantChat`, `requestAiAssistantComment`, `getAiSkillsAndTools` (master only), `modifyAiDisabledList`, `getAiTasks` (master only), `deleteAiTask` (master only), `addAiTask` (master only), `handleAiQuestionResponse`, `getAIMessages`, `setAIMessageStatus`, `deleteAIMessage`, `getAiMemory`, `modifyAiMemoryEntry`, `deleteAiMemoryEntry`, `getAiOperators`, `modifyAiOperator`, `deleteAiOperator`, `resetAiOperator`, `setAiObservationState`, `getAiOperatorChecks`, `modifyAiOperatorCheck`, `deleteAiOperatorCheck`, `getAiOperatorInstructionsHistory`, `getAiSkillsAndFunctions` (7.0 only), `getAiAgentTasks` (7.0 only), `deleteAiAgentTask` (7.0 only), `addAiAgentTask` (7.0 only)

**`session_auth.cpp`** (master ~1379 lines, stable-7.0 ~1478):
`authenticateUserByPassword`, `authenticateUserByCertificate`, `authenticateUserBySSOTicket`, `authenticateUserByToken`, `ParseVersionToInt`, `login`, `prepare2FAChallenge`, `validate2FAResponse`, `finalizeLogin`, `issueAuthToken`, `revokeAuthToken`, `getAuthTokens`, `updateSystemAccessRights`, `sendUserDB`, `getSelectedUsers`, `createUser`, `updateUser`, `detachLdapUser`, `deleteUser`, `validatePassword`, `setPassword`, `getUserVariable`, `setUserVariable`, `enumUserVariables`, `deleteUserVariable`, `getEffectiveRights`, `get2FADrivers`, `get2FAMethods`, `modify2FAMethod`, `rename2FAMethod`, `delete2FAMethod`, `getUser2FABindings`, `modifyUser2FABinding`, `deleteUser2FABinding`, `copyUserVariable` (7.0 only)

**`session_backup.cpp`** (master ~256 lines, stable-7.0 ~256):
`DeviceBackupApiStatusToRCC`, `FillBackupMessage`, `startDeviceConfigBackup`, `getLastDeviceConfigBackup`, `getDeviceConfigBackups`, `getDeviceConfigBackup`, `restoreDeviceConfig`

**`session_dc_data.cpp`** (master ~1729 lines, stable-7.0 ~1729):
`recalculateDCIValues`, `clearDCIData`, `deleteDCIEntry`, `forceDCIPoll`, `ProcessAggregatedDataSelectResults`, `ProcessTieredDataSelectResults`, `ProcessDataSelectResults`, `ProcessTableDataSelectResults`, `getCollectedDataFromDB`, `getCollectedData`, `getTableCollectedData`, `getDataCollectionSummary`, `getLastValuesByDciId`, `getTooltipLastValues`, `getTableLastValue`, `getLastValue`, `getReconciliationStatus`, `ClientDataPushElement`, `pushDCIData`, `getPerfTabDCIList`, `getThresholdSummary`, `querySummaryTable`, `queryAdHocSummaryTable`, `startRealTimeDciRead`, `stopRealTimeDciRead`, `exportDciData`, `getDciDataExportMetrics`, `getDciDataExportFile`, `GetInterfaceTrafficDcis`, `getInterfaceTrafficDcis`

**`session_dc.cpp`** (master ~1112 lines, stable-7.0 ~1067):
`openNodeDCIList`, `closeNodeDCIList`, `getDCObject`, `modifyNodeDCI`, `changeDCIStatus`, `regenerateAnomalyProfile` (master only), `copyDCI`, `bulkDCIUpdate`, `sendDCIThresholds`, `resolveDCIName`, `resolveDCINames`, `testDCITransformation`, `getSummaryTables`, `getSummaryTableDetails`, `modifySummaryTable`, `deleteSummaryTable`, `cleanAgentDciConfiguration`, `resyncAgentDciConfiguration`, `resolveDCOsByRegex`, `getMatchingDCI`, `findDci`

**`session_alarms.cpp`** (master ~847 lines, stable-7.0 ~883):
`getAlarmCategories`, `modifyAlarmCategory`, `deleteAlarmCategory`, `alarmUpdateWorker`, `onAlarmUpdate`, `getAlarms`, `getAlarm`, `getAlarmEvents`, `acknowledgeAlarm`, `bulkResolveAlarms`, `resolveAlarm`, `openHelpdeskIssue`, `getHelpdeskUrl`, `unlinkHelpdeskIssue`, `getIncidents`, `getIncidentDetails`, `createIncident`, `updateIncident`, `changeIncidentState`, `assignIncident`, `linkAlarmToIncident`, `unlinkAlarmFromIncident`, `addIncidentComment`, `getIncidentActivity`, `getAlarmComments`, `updateAlarmComment`, `deleteAlarmComment`, `deleteAlarm` (7.0 only)

**`session_events.cpp`** (master ~1001 lines, stable-7.0 ~1018):
`getEventTemplates`, `modifyEventTemplate`, `deleteEventTemplate`, `getEventProcessingPolicy`, `saveEventProcessingPolicy`, `processEventProcessingPolicyRecord`, `finishEPPSave`, `ReadEppChainAcl`, `createEppChain`, `modifyEppChain`, `deleteEppChain`, `getEppChainCallers`, `explainEventProcessingPolicyRule`, `createAction`, `updateAction`, `deleteAction`, `sendActionDBUpdateMessage`, `onActionDBUpdate`, `sendAllActions`, `onTrap`, `editTrap`, `sendAllTraps`, `sendAllTraps2`, `onSyslogMessage`, `getEventForwarders`, `addEventForwarder`, `updateEventForwarder`, `removeEventForwarder`, `renameEventForwarder`, `getEventForwarderDrivers`, `getEventRefences`, `generateEventCode` (7.0 only)

**`session_scripts.cpp`** (master ~730 lines, stable-7.0 ~732):
`sendScriptList`, `sendScript`, `updateScript`, `renameScript`, `deleteScript`, `getScriptDependencies`, `compileScript`, `executeScript`, `executeLibraryScript`, `executeDashboardScript`, `stopScript`

**`session_files.cpp`** (master ~2082 lines, stable-7.0 ~1988):
`ImageLibraryDeleteCallback`, `finalizeFileTransferToAgent`, `processFileTransferMessage`, `sendAgentFileTransferMessage`, `sendDataFromCacheFile`, `agentFileTransferFromFile`, `getInstalledPackages`, `installPackage`, `updatePackageMetadata`, `removePackage`, `deployPackage`, `getPackageDeploymentJobs`, `cancelPackageDeploymentJob`, `getServerFile`, `getPolicyFile`, `getAgentFile`, `getAgentLogFile` (master only), `cancelFileMonitoring`, `sendImage` (master only), `onLibraryImageChange`, `updateImage` (master only), `deleteImage` (master only), `listImages` (master only), `uploadFileToAgent`, `listServerFileStore`, `receiveFile`, `renameFile`, `deleteFile`, `fileManagerControl`, `uploadUserFileToAgent`, `getScreenshot`, `sendLibraryImage` (7.0 only), `updateLibraryImage` (7.0 only), `deleteLibraryImage` (7.0 only), `listLibraryImages` (7.0 only)

**`session_agent.cpp`** (master ~2314 lines, stable-7.0 ~2314):
`queryMetric`, `queryList`, `queryTable`, `getParametersList`, `getListsList`, `readAgentConfiguration`, `writeAgentConfigFile`, `ActionExecutionData`, `ActionExecuteCallback`, `executeAction`, `SNMP_WalkerThreadArgs`, `SNMP_WalkerContext`, `WalkerCallback`, `SNMP_WalkerThread`, `startSnmpWalk`, `WebServiceQueryArgs`, `WebServiceQueryThread`, `queryWebService`, `getAgentConfigurationList`, `getAgentConfiguration`, `updateAgentConfiguration`, `deleteAgentConfiguration`, `swapAgentConfigurations`, `sendConfigForAgent`, `registerAgent`, `getWinPerfObjects`, `getAgentTunnels`, `bindAgentTunnel`, `unbindAgentTunnel`, `setupTcpProxy`, `setupSshTerminal`, `resizeSshTerminal`, `closeTcpProxy`, `onTcpProxyData`, `onSshTerminalData`, `sendTcpProxyDataToClient`, `onTcpProxyAgentDisconnect`, `updatePolicy`, `deletePolicy`, `getPolicyList`, `getPolicy`, `onPolicyEditorClose`, `forceApplyPolicy`, `getUserAgentNotification`, `addUserAgentNotification`, `recallUserAgentNotification`, `executeSshCommand`, `getSmclpProperties`

**`session_topology.cpp`** (master ~1742 lines, stable-7.0 ~1605):
`queryL2Topology`, `queryIPTopology`, `queryInternalCommunicationTopology`, `queryOSPFTopology`, `getDependentNodes`, `findNodeConnection`, `findMacAddress`, `findIpAddress`, `findHostname`, `getVlans`, `getNetworkPath`, `getL2NetworkPath`, `getWirelessStations`, `RCCFromDhcpReadError` (master only), `findDhcpServerNode` (master only), `getDhcpScopes` (master only), `getDhcpLeases` (master only), `getSubnetAddressMap`, `getSwitchForwardingDatabase`, `getLinkLayerNeighbors` (master only), `getRoutingTable`, `getArpCache`, `startActiveDiscovery`, `scanNetworkRange`, `getPhysicalLinks`, `updatePhysicalLink`, `deletePhysicalLink`, `findProxyForNode`, `cloneNetworkMap`, `findVendorByMac`, `getOspfData`, `updateNetworkMapElementLocaiton`, `updatePeerInterface`, `clearPeerInterface`, `autoConnectNetworkMapNodes`, `getTrafficConnectors`, `getTrafficMetricDefinitions`, `queryTrafficData`, `getConnectionHistory`

**`session_config.cpp`** (master ~1975 lines, stable-7.0 ~1932):
`getConfigurationVariables`, `getPublicConfigurationVariable`, `setConfigurationVariable`, `setDefaultConfigurationVariableValues`, `deleteConfigurationVariable`, `setConfigCLOB`, `getConfigCLOB`, `getMIBFile`, `getMIBTimestamp`, `getAddrList`, `setAddrList`, `resetComponent`, `getRelatedEventList`, `getDCIScriptList`, `getEPPScriptList`, `getSummaryTableScriptList`, `exportConfiguration`, `importConfiguration`, `importConfigurationFromFile`, `finalizeConfigurationImport`, `getPersistantStorage`, `setPstorageValue`, `deletePstorageValue`, `openServerLog`, `closeServerLog`, `queryServerLog`, `getServerLogQueryData`, `getServerLogRecordDetails`, `getServerLogQuerySql`, `uploadReportDefinition`, `getFirmwarePlatforms` (master only), `forwardToReportingServer`, `getSchedulerTaskHandlers`, `getScheduledTasks`, `ScheduledTaskAuditDescription`, `addScheduledTask`, `updateScheduledTask`, `removeScheduledTask`, `ReportingScheduledTaskFilter`, `getScheduledReportingTasks`, `getNetworkCredentials`, `updateCommunityList`, `updateUsmCredentials`, `updateSharedSecretList`, `updateSshCredentials`, `updateWellKnownPortList`, `getSshKeys`, `deleteSshKey`, `updateSshKey`, `generateSshKey`, `compileMibs`, `getCloudConnectorNames`

**`session_definitions.cpp`** (master ~1336 lines, stable-7.0 ~1435):
`getObjectQueries`, `modifyObjectQuery`, `deleteObjectQuery`, `getGraph`, `getGraphList`, `saveGraph`, `deleteGraph`, `sendNotification`, `listMappingTables`, `getMappingTable`, `updateMappingTable`, `deleteMappingTable`, `getNotificationChannels`, `addNotificationChannel`, `updateNotificationChannel`, `removeNotificationChannel`, `renameNotificationChannel`, `clearNotificationChannelQueue`, `getNotificationDrivers`, `ReadChatBotUserMappings`, `getChatBots`, `createChatBot`, `updateChatBot`, `deleteChatBot`, `renameChatBot`, `getChatBotDrivers`, `getWebServices`, `modifyWebService`, `deleteWebService`, `getNetconfQueries`, `modifyNetconfQuery`, `deleteNetconfQuery`, `getObjectCategories`, `modifyObjectCategory`, `deleteObjectCategory`, `getGeoAreas`, `modifyGeoArea`, `deleteGeoArea`, `readMaintenanceJournal`, `writeMaintenanceJournal`, `updateMaintenanceJournal`, `getAssetManagementSchema`, `createAssetAttribute`, `updateAssetAttribute`, `deleteAssetAttribute`, `setAssetProperty`, `deleteAssetProperty`, `linkAsset`, `unlinkAsset`

**`session_tools.cpp`** (master ~315 lines, stable-7.0 ~315):
`getObjectTools`, `getObjectToolDetails`, `updateObjectTool`, `deleteObjectTool`, `changeObjectToolStatus`, `generateObjectToolId`, `execTableTool`, `executeServerCommand`, `stopServerCommand`, `WaitForExecutorCompletion`, `unregisterServerCommand`, `expandMacros`

**`session_objects.cpp`** (master ~2186 lines, stable-7.0 ~2184):
`MaskNodeCredentials`, `getObjects`, `getSelectedObjects`, `queryObjectDetails`, `sendObjectUpdates`, `scheduleObjectUpdatesLocked` (master only), `completeObjectSyncHandoff` (master only), `onObjectChange`, `SetNodesConflictString`, `modifyObject`, `enableAnonymousObjectAccess`, `changeObjectMgmtStatus`, `enterMaintenanceMode`, `leaveMaintenanceMode`, `createObject`, `addClusterNode`, `addWirelessDomainController`, `changeObjectBinding`, `moveObject` (master only), `DeleteObjectWorker`, `deleteObject`, `decommissionNode`, `ClientSessionPollOutputWriter` (master only), `forcedObjectPoll`, `onWakeUpNode`, `changeObjectZone`, `updateObjectComments`, `updateResponsibleUsers`, `getEffectiveResponsibleUsers` (master only), `getNodeComponents`, `getDeviceView`, `getNodeSoftware`, `getNodeHardware`, `getStatusExplanation`, `getLocationHistory`, `getBusinessServiceCheckList`, `modifyBusinessServiceCheck`, `deleteBusinessServiceCheck`, `getBusinessServiceUptime`, `getBusinessServiceTickets`, `queryObjects` (7.0 only), `sendPollerMsg` (7.0 only)

Domains in one line each:

| File | Contents |
|---|---|
| `session.cpp` | constructor, socket, read and send, dispatch, housekeeper, audit and debug helpers, subscriptions, server console, session list, background task state |
| `session_auth.cpp` | login, authentication tokens, 2FA, user database, user variables, effective rights |
| `session_objects.cpp` | object synchronization, create, modify, delete, bind, maintenance mode, polls, node inventory, business services |
| `session_dc.cpp` | DCI configuration, thresholds, summary table definitions |
| `session_dc_data.cpp` | collected data, last values, data push, real-time read, data export, summary table queries |
| `session_alarms.cpp` | alarms, alarm categories, incidents, helpdesk links |
| `session_events.cpp` | event templates, event processing policy, actions, traps, syslog, event forwarders |
| `session_scripts.cpp` | script library, script execution |
| `session_files.cpp` | file transfer, packages, image library, screenshots |
| `session_agent.cpp` | agent queries, agent configuration and policies, tunnels, TCP proxy, SSH, SNMP walk, web service query |
| `session_topology.cpp` | topology, searches, routing, ARP, FDB, DHCP, discovery, physical links, network maps, traffic |
| `session_config.cpp` | server variables, import and export, address lists, credentials, SSH keys, persistent storage, MIBs, scheduler, reporting, server logs |
| `session_definitions.cpp` | graphs, mapping tables, web services, NETCONF queries, object categories, geo areas, object queries, notification channels, chat bots, assets, maintenance journal |
| `session_tools.cpp` | object tool definitions, table tools, server command execution, macro expansion |
| `session_ai.cpp` | AI assistant, tasks, messages, memory, operators |
| `session_backup.cpp` | device configuration backup |

## Verification

The checks run on each branch. They do not use the split script, so the reviewer does not have to trust it.

1. **Item identity.** A top-level parser cuts the old file into spans (an item with its leading comment). Each span has exactly one destination, spans do not overlap, and the text between spans is only blank lines. The same parser reads the 16 `.cpp` files and `session.h`: the multiset of span hashes is equal to that of the old file, and the spans of each new file are in the same relative order as in the old file. Items are identified by span, not by name, because of overloads.
2. **Line identity.** The sorted list of non-blank lines of the old file is equal to that of the new files, after removal of the licence header and the preamble of each file (includes with their `#if` wrappers, the header guard of `session.h`) and the second `DEBUG_TAG` define.
3. **Symbols.** `nm` on `libnxcore` built before and after the change gives the same set of defined symbol names, local symbols included. Compiler-numbered symbols (`___cxx_global_var_init.N`, `_OUTLINED_FUNCTION_N` and the like) are removed before the comparison, because a split renumbers them.
4. **Build and tests.** `./configure` with `--with-sqlite --with-server --with-agent --with-tests --enable-debug` (macOS line: see memory `reference_scratch_build_macos`), `make -j`, `./tests/suite/netxms-test-suite`. Then start the server with `-q` and run these `tests/integration` classes, which reach handlers in most of the new files: `ConnectionTest`, `UserTest`, `ObjectTest`, `DataCollectionTest`, `AlarmTest`, `EventProcessingPolicyTest`, `ScriptTest`, `ServerFilesTest`, `AgentActionTest`, `TopologyTest`, `ServerConfigTest`, `ObjectToolsTest`, `AiMemoryTest`. The same classes run on the unchanged tree first; a test that fails in the same way there is not a finding.
5. **Warnings.** The build gives no compiler warning in `session*.cpp` that the build of the unchanged tree does not give. This is the check that finds a type that became incomplete in one of the files, as `LoginInfo` would without `session.h`.
6. **Scope.** `git diff --stat` shows only the new files, `session.cpp` and `Makefile.am` (on master also the documents of task 1).

Not covered locally: GCC 4.8, MSVC, Solaris Studio and AIX XL. A missing include that clang resolves through another header can fail there. Jenkins builds these platforms after the push.

## Implementation Steps

### Pre-flight (gate, no commit)

Touches no tracked file. Output is the decision list and a script that passes its dry run on both branches.

Other worktrees (19 at planning time) can hold changes to `session.cpp` that are not on master or `stable-7.0`. After the split such a change must be ported by hand into the new files.

- [ ] local `master` and `stable-7.0` are equal to `origin`
- [ ] list of worktrees and local branches with uncommitted or unmerged changes to `session.cpp`; the user has decided for each: land first, or port later
- [ ] the script and the map give a dry run without unmapped items on both branches; names that the updated branches added are in the File map
- [ ] check 1 (item identity) passes on the dry-run output of both branches

### Task 1: Split on master

Touches: server core (`src/server/core/session.cpp`, 15 new `session_*.cpp`, new `session.h`, `Makefile.am`), `docs/plans/20260630-epp-rule-chains.md`, three files in `docs/backlog/`.

The open plan `20260630-epp-rule-chains.md` names `session.cpp` as the place of the EPP handlers in three places; these change to `session_events.cpp`. Three backlog items name `session.cpp` (`nxcp-object-tools-executed-by-text.md`, `close-other-sessions-not-applied-outside-nxcp.md`, `small-robustness-gaps-found-by-data-dictionary.md`); each reference changes to the new file and the function name. Design documents in `docs/design/` and completed plans are not edited.

- [ ] from the unchanged tree: `libnxcore` symbol list, compiler warnings for `session.cpp`, results of the integration classes
- [ ] 16 `.cpp` files and `session.h` written by the script; includes and forward declarations placed; `Makefile.am` edited (sources and `EXTRA_DIST`)
- [ ] checks 1 to 6 pass
- [ ] EPP plan and backlog references updated
- [ ] one move-only commit (the plan file update can be a second commit)

### Task 2: Split on stable-7.0

Touches: the same source files in the `stable-7.0` checkout (`~/Development/netxms/netxms-7.0`); on master, this plan file.

The script and the map are the same as in task 1. Differences to expect: the `psapi.h` include block, the `g_dataCollectorThreadPool` declaration in `session.h`, and the names marked `(7.0 only)`.

- [ ] from the unchanged branch: `libnxcore` symbol list, compiler warnings for `session.cpp`, results of the integration classes
- [ ] 16 `.cpp` files and `session.h` written by the same script and map
- [ ] checks 1 to 6 pass
- [ ] one move-only commit with the same subject as on master
- [ ] trial cherry-pick, not kept: a small change to one handler, committed on top of the split master, applies to the split `stable-7.0` without conflict (a commit from before the split still targets `session.cpp` and proves nothing)
- [ ] this plan moved to `docs/plans/completed/` on master

## Post-Completion

- The user pushes both branches. Jenkins then builds the compilers that the local checks do not cover; an include error there is fixed with a one-line follow-up commit on the two branches.
- Open work in other worktrees that touches `session.cpp` is rebased by hand onto the new files (list from pre-flight).
