# Split session.cpp into per-domain files

## Overview

`src/server/core/session.cpp` has about 23,160 lines on master: 471 `ClientSession` methods and 36 other definitions (helpers, structs, members of other classes). On `stable-7.0` it has about 22,850 lines, 459 methods and 33 other definitions. The file is too large to read, review or edit as one unit.

This plan moves the method bodies, unchanged, into `session.cpp` plus 15 `session_<domain>.cpp` files and one private header. No file is larger than about 2,460 lines. The change has no effect on behaviour, on the NXCP protocol or on the `ClientSession` class.

Layer: server core only (`src/server/core`). No client library, UI, NXSL, WebAPI or schema change.

## Decisions

- **Move-only.** `ClientSession` stays one class. Its declaration in `nms_core.h` is not restructured. The `processRequest()` switch stays whole in `session.cpp`. The moved code gets no cleanup, no reformatting and no renames.
- **Branches: master, then `stable-7.0`.** The same script and the same map run on both, so a later cherry-pick of a handler change applies in both directions. `stable-6.2` and older keep the single file; backports there are ported by hand.
- **A cherry-pick of the split commit is not possible.** The branches differ by 620 and 287 commits, and about 30 items have other names or exist on one branch only. The split is made again on `stable-7.0` from that branch's own file.
- **Scripted.** A one-shot script cuts the file at top level by brace depth (comments and string literals ignored) and writes each item to the file that the map names. The script stops on a top-level item without a map entry. The script is not committed. The map is in this plan.
- **Order.** Items keep their original relative order inside each new file. Each item moves together with its leading doc comment.
- **Helpers.** Each static helper, struct and class moves with the one domain that uses it. The items in the next point are the only ones used by two files.
- **Shared items go to a new core-private header `src/server/core/session.h`**, listed in `noinst_HEADERS` (see the note in task 1), and included only by the session files that need it:
  - `struct LoginInfo`. `nms_core.h` has only its forward declaration. `~ClientSession` (in `session.cpp`) deletes `m_loginInfo`, and `login()` and the `authenticateUserBy*` methods (in `session_auth.cpp`) create and fill it. With the definition in `session_auth.cpp` only, the destructor deletes an incomplete type: this compiles with a warning, `~LoginInfo` does not run, and the 2FA token leaks.
  - `TRAP_CREATE` / `TRAP_UPDATE` / `TRAP_DELETE`, used by the dispatcher and by `editTrap`.
  - `MAX_DCI_LIST_REQUEST_SIZE`, on both branches. On master it is used by `copyDCI` (`session_dc.cpp`) and `getLastValuesByDciId` (`session_dc_data.cpp`). On `stable-7.0` it has only the second user, but the access-check fix that added the first one (`508c971cb3`) is not yet on `stable-7.0`. With the same place on both branches, a backport of that fix needs no change to `session.h`. The backport itself does not apply as a patch after the split (see Post-Completion).
  - On `stable-7.0` only: `extern ThreadPool *g_dataCollectorThreadPool`, used by `sendServerStats` and `recalculateDCIValues`. On master it has one user and goes to that file.
- **`DEBUG_TAG`** (`client.session`) is defined in `session.cpp` and in `session_tools.cpp` (for `WaitForExecutorCompletion`).
- **Forward declarations** at the top of the file (function prototypes and `extern g_dataCollectorThreadPool`) each move to the file of their one user; the exception on `stable-7.0` is in the point above. `MAX_EPP_SAVE_RULE_COUNT` moves with its single user. `g_maxClientMessageSize`, `g_clientFirstPacketTimeout` and (master only) `g_clientLoginTimeout` stay in `session.cpp`.
- **Includes.** Each new file gets the licence header, `#include "nxcore.h"` and only the other includes it needs. A full copy of the original include block in each file was considered and not chosen. Accepted risk: a header that clang gets through another include can be absent on a compiler that is built only after the push. The full include block of the original file is the fallback for a file where that occurs.
- **Build.** The new names are added to the source list in `src/server/core/Makefile.am`. `Makefile.w32` takes `*.cpp` by wildcard and needs no change.
- **Commits.** One commit per branch that holds the move and nothing else. No issue reference: the change is not visible to users and must not show in the changelog. Subject: `split session.cpp into per-domain files (no functional changes)`. No push.
- **New handlers after the split** go into the file of their domain; a new domain gets a new file.
- Ruled out: `nms_core.h` for the shared items (installed header, the names would reach every module); `nxcore.h` for them (every core file would get `LoginInfo` and its two includes); a finer split of the configuration group than `session_config.cpp`, `session_definitions.cpp` and `session_tools.cpp`; per-domain dispatch functions or a command table (a rewrite of code that carries behaviour, not fit for `stable-7.0`); separate handler classes (touches private modules, large risk); the split on `stable-6.2`; a committed script.

## Facts from discovery

- The top level of the file is clean on both branches: brace depth returns to zero between all items, and all `#if` blocks that are not at the top of the file are inside function bodies. There is no `#undef`, `#pragma`, `using`, `typedef`, template or `inline` definition at top level.
- The file has no file-scope objects with constructors, so the split cannot change static initialisation order.
- Some names occur more than once at top level (overloads such as `terminate`, `sendFile`, `writeAuditLogWithValues`, `ScheduledTaskAuditDescription`). The map is keyed by name, so all items with one name go to one file. The key of a method of another class is the class name: `ClientSessionConsole`, `ClientSessionPollOutputWriter` and `GenericClientSession` in the map stand for the class and all its out-of-class members in this file.
- No `ClientSession` method is defined in `private/` modules. `market.cpp` already defines four `ClientSession` methods, so methods outside `session.cpp` are an existing pattern.
- No CI configuration, semgrep rule or CLAUDE.md names `session.cpp`.
- One visible effect is accepted: diagnostics that record `__FILE__` and `__LINE__` (for example `DBConnectionPoolAcquireConnection()`, used in many handlers) name the new files after the split.
- `stable-7.0` has one more top-level include block (`psapi.h` on Windows) and one helper that master does not have (`DciCountCallback`, used by `sendServerStats`).
- Sizes, counts and the "one branch only" marks are from `origin/master` (`5d11fa8ff3`) and `origin/stable-7.0` (`f4298b1ca3`) on 2026-12-17.
- Three master commits that change `session.cpp` are not on `stable-7.0` (`508c971cb3`, `6ace545341`, `88d9919da9`). They add `checkDelegatedDciAccess`, `GenericClientSession::checkBackgroundTaskAccess` and the second user of `MAX_DCI_LIST_REQUEST_SIZE`. If they are backported before the split, the map is still correct; only the "master only" marks become wrong.
- With the map below, each static helper is in the same file as all its users on both branches, and no top-level item is without a map entry. A prototype parser, the plan-review agent and Codex each checked this against both trees. The parser checked it again on 2026-12-17.

## File map

`(master only)` and `(7.0 only)` mark names that exist on one branch. Sizes are estimates without headers and includes: each item is counted with the comments and blank lines before it. `struct LoginInfo`, the `TRAP_*` defines and `MAX_DCI_LIST_REQUEST_SIZE` are not in the lists: they go to `session.h`.

**`session.cpp`** (master ~2459 lines, stable-7.0 ~2446):
`ClientSessionConsole`, `socketPollerCallback`, `terminate`, `ClientSession`, `~ClientSession`, `start`, `checkFileTransfer`, `runHousekeeper`, `debugPrintf`, `writeAuditLog`, `writeAuditLogWithValues`, `isSubscribedTo`, `CloseDataCollectionConfiguration`, `readSocket`, `readSocketAndWait`, `waitForSocketData` (master only), `readMessage`, `finalize`, `processRequest`, `sendMessage`, `sendRawMessage`, `sendRawMessageAndDelete`, `postRawMessageAndDelete`, `sendFile`, `sendServerInfo`, `onNewEvent`, `notify`, `setupEncryption`, `changeSubscription`, `GenericClientSession` (master only), `getBackgroundTaskState`, `openConsole`, `closeConsole`, `processConsoleCommand`, `getUserSessions`, `DciCountCallback` (7.0 only), `sendServerStats` (7.0 only)

**`session_ai.cpp`** (master ~1088 lines, stable-7.0 ~965):
`queryAiAssistant`, `createAiAssistantChat`, `clearAiAssistantChat`, `deleteAiAssistantChat`, `getAiAssistantChats` (master only), `getAiAssistantChatHistory` (master only), `updateAiAssistantChat` (master only), `requestAiAssistantComment`, `getAiSkillsAndTools` (master only), `modifyAiDisabledList`, `getAiTasks` (master only), `deleteAiTask` (master only), `addAiTask` (master only), `handleAiQuestionResponse`, `getAIMessages`, `setAIMessageStatus`, `deleteAIMessage`, `getAiMemory`, `modifyAiMemoryEntry`, `deleteAiMemoryEntry`, `getAiOperators`, `modifyAiOperator`, `deleteAiOperator`, `resetAiOperator`, `setAiObservationState`, `getAiOperatorChecks`, `modifyAiOperatorCheck`, `deleteAiOperatorCheck`, `getAiOperatorInstructionsHistory`, `getAiSkillsAndFunctions` (7.0 only), `getAiAgentTasks` (7.0 only), `deleteAiAgentTask` (7.0 only), `addAiAgentTask` (7.0 only)

**`session_auth.cpp`** (master ~1376 lines, stable-7.0 ~1446):
`authenticateUserByPassword`, `authenticateUserByCertificate`, `authenticateUserBySSOTicket`, `authenticateUserByToken`, `ParseVersionToInt`, `login`, `prepare2FAChallenge`, `validate2FAResponse`, `finalizeLogin`, `issueAuthToken`, `revokeAuthToken`, `getAuthTokens`, `getAuthTokenScopes` (master only), `updateSystemAccessRights`, `sendUserDB`, `getSelectedUsers`, `createUser`, `updateUser`, `detachLdapUser`, `deleteUser`, `validatePassword`, `setPassword`, `getUserVariable`, `setUserVariable`, `enumUserVariables`, `deleteUserVariable`, `getEffectiveRights`, `get2FADrivers`, `get2FAMethods`, `modify2FAMethod`, `rename2FAMethod`, `delete2FAMethod`, `getUser2FABindings`, `modifyUser2FABinding`, `deleteUser2FABinding`, `copyUserVariable` (7.0 only)

**`session_backup.cpp`** (master ~259 lines, stable-7.0 ~259):
`DeviceBackupApiStatusToRCC`, `FillBackupMessage`, `startDeviceConfigBackup`, `getLastDeviceConfigBackup`, `getDeviceConfigBackups`, `getDeviceConfigBackup`, `restoreDeviceConfig`

**`session_dc_data.cpp`** (master ~1751 lines, stable-7.0 ~1750):
`recalculateDCIValues`, `clearDCIData`, `deleteDCIEntry`, `forceDCIPoll`, `ProcessAggregatedDataSelectResults`, `ProcessTieredDataSelectResults`, `ProcessDataSelectResults`, `ProcessTableDataSelectResults`, `getCollectedDataFromDB`, `getCollectedData`, `getTableCollectedData`, `getDataCollectionSummary`, `getLastValuesByDciId`, `getTooltipLastValues`, `getTableLastValue`, `getLastValue`, `getReconciliationStatus`, `ClientDataPushElement`, `pushDCIData`, `getPerfTabDCIList`, `getThresholdSummary`, `querySummaryTable`, `queryAdHocSummaryTable`, `startRealTimeDciRead`, `stopRealTimeDciRead`, `exportDciData`, `getDciDataExportMetrics`, `getDciDataExportFile`, `GetInterfaceTrafficDcis`, `getInterfaceTrafficDcis`

**`session_dc.cpp`** (master ~1145 lines, stable-7.0 ~1084):
`openNodeDCIList`, `closeNodeDCIList`, `getDCObject`, `modifyNodeDCI`, `changeDCIStatus`, `regenerateAnomalyProfile` (master only), `copyDCI`, `bulkDCIUpdate`, `checkDelegatedDciAccess` (master only), `sendDCIThresholds`, `resolveDCIName`, `resolveDCINames`, `testDCITransformation`, `getSummaryTables`, `getSummaryTableDetails`, `modifySummaryTable`, `deleteSummaryTable`, `cleanAgentDciConfiguration`, `resyncAgentDciConfiguration`, `resolveDCOsByRegex`, `getMatchingDCI`, `findDci`

**`session_alarms.cpp`** (master ~857 lines, stable-7.0 ~893):
`getAlarmCategories`, `modifyAlarmCategory`, `deleteAlarmCategory`, `alarmUpdateWorker`, `onAlarmUpdate`, `getAlarms`, `getAlarm`, `getAlarmEvents`, `acknowledgeAlarm`, `bulkResolveAlarms`, `resolveAlarm`, `openHelpdeskIssue`, `getHelpdeskUrl`, `unlinkHelpdeskIssue`, `getIncidents`, `getIncidentDetails`, `createIncident`, `updateIncident`, `changeIncidentState`, `assignIncident`, `linkAlarmToIncident`, `unlinkAlarmFromIncident`, `addIncidentComment`, `getIncidentActivity`, `getAlarmComments`, `updateAlarmComment`, `deleteAlarmComment`, `deleteAlarm` (7.0 only)

**`session_events.cpp`** (master ~1005 lines, stable-7.0 ~1022):
`getEventTemplates`, `modifyEventTemplate`, `deleteEventTemplate`, `getEventProcessingPolicy`, `saveEventProcessingPolicy`, `processEventProcessingPolicyRecord`, `finishEPPSave`, `ReadEppChainAcl`, `createEppChain`, `modifyEppChain`, `deleteEppChain`, `getEppChainCallers`, `explainEventProcessingPolicyRule`, `createAction`, `updateAction`, `deleteAction`, `sendActionDBUpdateMessage`, `onActionDBUpdate`, `sendAllActions`, `onTrap`, `editTrap`, `sendAllTraps`, `sendAllTraps2`, `onSyslogMessage`, `getEventForwarders`, `addEventForwarder`, `updateEventForwarder`, `removeEventForwarder`, `renameEventForwarder`, `getEventForwarderDrivers`, `getEventRefences`, `generateEventCode` (7.0 only)

**`session_scripts.cpp`** (master ~737 lines, stable-7.0 ~732):
`sendScriptList`, `sendScript`, `updateScript`, `renameScript`, `deleteScript`, `getScriptDependencies`, `compileScript`, `executeScript`, `executeLibraryScript`, `executeDashboardScript`, `stopScript`

**`session_files.cpp`** (master ~2106 lines, stable-7.0 ~1988):
`ImageLibraryDeleteCallback`, `finalizeFileTransferToAgent`, `processFileTransferMessage`, `sendAgentFileTransferMessage`, `sendDataFromCacheFile`, `agentFileTransferFromFile`, `getInstalledPackages`, `installPackage`, `updatePackageMetadata`, `removePackage`, `deployPackage`, `getPackageDeploymentJobs`, `cancelPackageDeploymentJob`, `getServerFile`, `getPolicyFile`, `getAgentFile`, `getAgentLogFile` (master only), `cancelFileMonitoring`, `sendImage` (master only), `onLibraryImageChange`, `updateImage` (master only), `deleteImage` (master only), `listImages` (master only), `uploadFileToAgent`, `listServerFileStore`, `receiveFile`, `renameFile`, `deleteFile`, `fileManagerControl`, `uploadUserFileToAgent`, `getScreenshot`, `sendLibraryImage` (7.0 only), `updateLibraryImage` (7.0 only), `deleteLibraryImage` (7.0 only), `listLibraryImages` (7.0 only)

**`session_agent.cpp`** (master ~2358 lines, stable-7.0 ~2350):
`queryMetric`, `queryList`, `queryTable`, `getParametersList`, `getListsList`, `readAgentConfiguration`, `writeAgentConfigFile`, `ActionExecutionData`, `ActionExecuteCallback`, `executeAction`, `SNMP_WalkerThreadArgs`, `SNMP_WalkerContext`, `WalkerCallback`, `SNMP_WalkerThread`, `startSnmpWalk`, `WebServiceQueryArgs`, `WebServiceQueryThread`, `queryWebService`, `getAgentConfigurationList`, `getAgentConfiguration`, `updateAgentConfiguration`, `deleteAgentConfiguration`, `swapAgentConfigurations`, `sendConfigForAgent`, `registerAgent`, `getWinPerfObjects`, `getAgentTunnels`, `bindAgentTunnel`, `unbindAgentTunnel`, `setupTcpProxy`, `setupSshTerminal`, `resizeSshTerminal`, `closeTcpProxy`, `onTcpProxyData`, `onSshTerminalData`, `sendTcpProxyDataToClient`, `onTcpProxyAgentDisconnect`, `updatePolicy`, `deletePolicy`, `getPolicyList`, `getPolicy`, `onPolicyEditorClose`, `forceApplyPolicy`, `getUserAgentNotification`, `addUserAgentNotification`, `recallUserAgentNotification`, `executeSshCommand`, `getSmclpProperties`

**`session_topology.cpp`** (master ~1787 lines, stable-7.0 ~1643):
`queryL2Topology`, `queryIPTopology`, `queryInternalCommunicationTopology`, `queryOSPFTopology`, `getDependentNodes`, `findNodeConnection`, `findMacAddress`, `findIpAddress`, `findHostname`, `getVlans`, `getNetworkPath`, `getL2NetworkPath`, `getWirelessStations`, `RCCFromDhcpReadError` (master only), `findDhcpServerNode` (master only), `getDhcpScopes` (master only), `getDhcpLeases` (master only), `getSubnetAddressMap`, `getSwitchForwardingDatabase`, `getLinkLayerNeighbors` (master only), `getRoutingTable`, `getArpCache`, `startActiveDiscovery`, `scanNetworkRange`, `getPhysicalLinks`, `updatePhysicalLink`, `deletePhysicalLink`, `findProxyForNode`, `cloneNetworkMap`, `findVendorByMac`, `getOspfData`, `updateNetworkMapElementLocaiton`, `updatePeerInterface`, `clearPeerInterface`, `autoConnectNetworkMapNodes`, `getTrafficConnectors`, `getTrafficMetricDefinitions`, `queryTrafficData`, `getConnectionHistory`

**`session_config.cpp`** (master ~1999 lines, stable-7.0 ~1956):
`getConfigurationVariables`, `getPublicConfigurationVariable`, `setConfigurationVariable`, `setDefaultConfigurationVariableValues`, `deleteConfigurationVariable`, `setConfigCLOB`, `getConfigCLOB`, `getMIBFile`, `getMIBTimestamp`, `getAddrList`, `setAddrList`, `resetComponent`, `getRelatedEventList`, `getDCIScriptList`, `getEPPScriptList`, `getSummaryTableScriptList`, `exportConfiguration`, `importConfiguration`, `importConfigurationFromFile`, `finalizeConfigurationImport`, `getPersistantStorage`, `setPstorageValue`, `deletePstorageValue`, `openServerLog`, `closeServerLog`, `queryServerLog`, `getServerLogQueryData`, `getServerLogRecordDetails`, `getServerLogQuerySql`, `uploadReportDefinition`, `getFirmwarePlatforms` (master only), `forwardToReportingServer`, `getSchedulerTaskHandlers`, `getScheduledTasks`, `ScheduledTaskAuditDescription`, `addScheduledTask`, `updateScheduledTask`, `removeScheduledTask`, `ReportingScheduledTaskFilter`, `getScheduledReportingTasks`, `getNetworkCredentials`, `updateCommunityList`, `updateUsmCredentials`, `updateSharedSecretList`, `updateSshCredentials`, `updateWellKnownPortList`, `getSshKeys`, `deleteSshKey`, `updateSshKey`, `generateSshKey`, `compileMibs`, `getCloudConnectorNames`

**`session_definitions.cpp`** (master ~1494 lines, stable-7.0 ~1593):
`getObjectQueries`, `modifyObjectQuery`, `deleteObjectQuery`, `getGraph`, `getGraphList`, `saveGraph`, `deleteGraph`, `sendNotification`, `listMappingTables`, `getMappingTable`, `updateMappingTable`, `deleteMappingTable`, `getNotificationChannels`, `addNotificationChannel`, `updateNotificationChannel`, `removeNotificationChannel`, `renameNotificationChannel`, `clearNotificationChannelQueue`, `getNotificationDrivers`, `ReadChatBotUserMappings`, `getChatBots`, `createChatBot`, `updateChatBot`, `deleteChatBot`, `renameChatBot`, `getChatBotDrivers`, `getWebServices`, `modifyWebService`, `deleteWebService`, `getNetconfQueries`, `modifyNetconfQuery`, `deleteNetconfQuery`, `getObjectCategories`, `modifyObjectCategory`, `deleteObjectCategory`, `getGeoAreas`, `modifyGeoArea`, `deleteGeoArea`, `readMaintenanceJournal`, `writeMaintenanceJournal`, `updateMaintenanceJournal`, `getAssetManagementSchema`, `createAssetAttribute`, `updateAssetAttribute`, `deleteAssetAttribute`, `setAssetProperty`, `deleteAssetProperty`, `linkAsset`, `unlinkAsset`

**`session_tools.cpp`** (master ~315 lines, stable-7.0 ~315):
`getObjectTools`, `getObjectToolDetails`, `updateObjectTool`, `deleteObjectTool`, `changeObjectToolStatus`, `generateObjectToolId`, `execTableTool`, `executeServerCommand`, `stopServerCommand`, `WaitForExecutorCompletion`, `unregisterServerCommand`, `expandMacros`

**`session_objects.cpp`** (master ~2259 lines, stable-7.0 ~2253):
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

## Tandem

| Task | Writer | Reviewer |
|---|---|---|
| Pre-flight (rest) + 1 | claude | codex |
| 2 | claude | codex |

The reviewer verifies with its own tools, not with the split script. The writer keeps the dry-run outputs, the libnxcore binaries before and after, the build logs and the test results, and names their paths in each review message. The `stable-7.0` commit has no `Tandem-Task` trailer; its sha is in the review message.

## Implementation Steps

### Pre-flight (gate, no commit)

Touches no tracked file. Output is the decision list and a script that passes its dry run on both branches.

Other worktrees (19 at planning time) can hold changes to `session.cpp` that are not on master or `stable-7.0`. After the split such a change must be ported by hand into the new files.

- [x] local `master` and `stable-7.0` are equal to `origin`
- [x] list of worktrees and local branches with uncommitted or unmerged changes to `session.cpp`; the user has decided for each: land first, or port later
  ➕ 2026-12-17: no worktree had such changes. The only branches besides `stable-*` were `proguard` (`cab7fb4f01`) and `backup/single-use-auth-tokens-prerebase` (`0cfc06ce30`); the user deleted both.
- [x] the script and the map give a dry run without unmapped items on both branches; names that the updated branches added are in the File map
- [x] check 1 (item identity) passes on the dry-run output of both branches
  ➕ The script is not tracked; the remaining pre-flight items were done as part of task 1.

### Task 1: Split on master

Touches: server core (`src/server/core/session.cpp`, 15 new `session_*.cpp`, new `session.h`, `Makefile.am`), `docs/plans/20260630-epp-rule-chains.md`, three files in `docs/backlog/`.

The open plan `20260630-epp-rule-chains.md` names `session.cpp` as the place of the EPP handlers in three places; these change to `session_events.cpp`. Three backlog items name `session.cpp` (`nxcp-object-tools-executed-by-text.md`, `close-other-sessions-not-applied-outside-nxcp.md`, `small-robustness-gaps-found-by-data-dictionary.md`); each reference changes to the new file and the function name. Design documents in `docs/design/` and completed plans are not edited.

- [x] from the unchanged tree: `libnxcore` symbol list, compiler warnings for `session.cpp`, results of the integration classes
- [x] 16 `.cpp` files and `session.h` written by the script; includes and forward declarations placed; `Makefile.am` edited (sources and `noinst_HEADERS`)
- [x] checks 1 to 6 pass
- [x] EPP plan and backlog references updated
- [x] one move-only commit (the plan file update can be a second commit)
  ➕ Under the tandem run the commit also holds this plan's checkbox and note changes.
- ⚠️ `session.h` is in `noinst_HEADERS`, not in `EXTRA_DIST`: the `check-makefile-am` pre-commit hook refuses a new header that is not in a `*_HEADERS` variable (`nxcore.h` and `radius.h` pass only because they are not new). `noinst_HEADERS` is distributed and not installed, as `EXTRA_DIST` is. Agreed with the reviewer; the same applies on `stable-7.0`.
- ➕ Includes: for each file, every include unit that the file compiles without (clang) was removed, then the result was compared with the identifiers that the file uses from each header. `nxai.h` was added back to `session_ai.cpp`, which reached it only through `ai_messages.h`. `session.h` includes `nms_users.h` and `nxcore_2fa.h`, which `LoginInfo` needs. The `#ifndef _WIN32` / `<dirent.h>` block has no user (directory access goes through `OpenDirW`, and `nms_common.h` includes `<dirent.h>` on UNIX) and is not carried over.
- ➕ Check 3: the sets of symbol names are equal. The new library has 5 more instances of internal-linkage helpers from headers (`MemCopyStringW`, thread pool wrappers), one per additional translation unit.
- ➕ Check 4: `netxms-test-suite` passes. The integration classes give 64 tests with the same 6 errors before and after the split (agent action, agent file download, three NXSL scripts that need the agent or the Internet, one NXSL request timeout).
- ⚠️ `tests/test-server` does not compile on `5d11fa8ff3`, before or after the split: `authtokens.cpp` calls the 4-argument `AuthenticationTokenDescriptor` constructor that `2642fe8ae4` removed. The test suite ran without it. This is not part of this plan.
- ⚠️ On macOS the scratch `netxmsd -q` stops at "Waiting for listener threads to stop" after SIGTERM, with the unchanged build and with the split build. The test servers were stopped with SIGKILL. This is not part of this plan.

### Task 2: Split on stable-7.0

Touches: the same source files in the `stable-7.0` checkout (`~/Development/netxms/netxms-7.0`); on master, this plan file.

The script and the map are the same as in task 1. Differences to expect: the `psapi.h` include block, the `g_dataCollectorThreadPool` declaration in `session.h`, and the names marked `(7.0 only)`.

- [x] from the unchanged branch: `libnxcore` symbol list, compiler warnings for `session.cpp`, results of the integration classes
- [x] 16 `.cpp` files and `session.h` written by the same script and map
- [x] checks 1 to 6 pass
- [x] one move-only commit with the same subject as on master
- [x] trial cherry-pick, not kept: a small change to one handler, committed on top of the split master, applies to the split `stable-7.0` without conflict (a commit from before the split still targets `session.cpp` and proves nothing)
- [x] this plan moved to `docs/plans/completed/` on master
  ➕ Done in the closing step of the tandem run, after the branch review.
- ➕ Built and tested in a scratch worktree detached at `f4298b1ca3`, with its own prefix, so the build in `~/Development/netxms/netxms-7.0` is not touched. The commit `7b25bb35c5` has `f4298b1ca3` as parent; `stable-7.0` in `~/Development/netxms/netxms-7.0` is fast-forwarded to it after the review, so the tested tree is the committed tree. It has no `Tandem-Task` trailer.
- ➕ Includes: the same method as on master. The `#ifdef _WIN32` / `<psapi.h>` / `#else` / `<dirent.h>` block goes to `session.cpp` as one unit, because only `sendServerStats` uses `psapi.h`; a compile on macOS cannot show that. On `stable-7.0`, `session.cpp` also needs `nxcore_discovery.h`, and `session_dc.cpp` does not include `session.h` (no `copyDCI` user of `MAX_DCI_LIST_REQUEST_SIZE`).
- ➕ Checks: 1 and 2 pass (526 spans, 21,124 non-blank lines). 3: the symbol name sets are equal. 5: no warning in `session*.cpp`, as before. 6: 18 files. 4: the full tree builds, `netxms-test-suite` passes (`test-server` included), and the integration classes give 57 tests with the same 6 environment errors before and after.
- ➕ Trial cherry-pick: a one-line change in `getAlarmCategories`, committed on top of the split master, applied to the split `stable-7.0` without conflict. Both commits were discarded.


## Post-Completion

- The user pushes both branches. Jenkins then builds the compilers that the local checks do not cover; an include error there is fixed with a one-line follow-up commit on the two branches.
- Open work in other worktrees that touches `session.cpp` is rebased by hand onto the new files. Pre-flight found none.
- The three master commits that are not on `stable-7.0` (`508c971cb3`, `6ace545341`, `88d9919da9`) target `session.cpp` and do not apply to the split `stable-7.0`. A backport is ported by hand into the new files. For `508c971cb3`, `session_dc.cpp` on `stable-7.0` also needs `#include "session.h"` for the new `MAX_DCI_LIST_REQUEST_SIZE` check in `copyDCI`.
