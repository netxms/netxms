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

#include "nxcore.h"
#include <nxcore_agent_tunnel.h>
#include <netxms-version.h>
#include <netxms_mt.h>
#include <netxmsdb.h>
#include <nms_objects.h>
#include <nxcore_2fa.h>
#include <nxcore_ha.h>
#include <nxcore_logs.h>
#include <nxcore_ps.h>
#include <nxcore_websvc.h>
#include <nxcore_netconf.h>
#include <nms_users.h>
#include <nxnet.h>
#include <nxstat.h>
#include <netxms-editline.h>
#include <nms_incident.h>
#include <nxlibcurl.h>
#include <nxbacnet.h>

#ifdef _WIN32
#include <errno.h>
#include <psapi.h>
#include <conio.h>
#else
#include <signal.h>
#include <sys/wait.h>
#endif

#ifdef CUSTOM_INIT_CODE
#include <server_custom_init.cpp>
#endif

#if defined(__FreeBSD__)
#include "../../agent/smbios/freebsd.cpp"
#elif defined(__linux__)
#include "../../agent/smbios/linux.cpp"
#elif defined(__sun)
#include "../../agent/smbios/solaris.cpp"
#elif defined(_WIN32)
#include "../../agent/smbios/windows.cpp"
#else
static BYTE *SMBIOS_Reader(size_t *size)
{
   return nullptr;
}
#endif

#define DEBUG_TAG_STARTUP  _T("startup")
#define DEBUG_TAG_SHUTDOWN _T("shutdown")

/**
 * Externals
 */
extern ThreadPool *g_fileTransferThreadPool;
extern ThreadPool *g_syncerThreadPool;
extern ThreadPool *g_discoveryThreadPool;

extern Config g_serverConfig;

extern uint32_t g_clientFirstPacketTimeout;
extern uint32_t g_clientLoginTimeout;

void InitClientListeners();
void InitMobileDeviceListeners();
void InitCertificates();
bool LoadServerCertificate(RSA_KEY *serverKey);
bool LoadInternalCACertificate();
void CleanupServerCertificates();
void LoadAuthenticationTokens();
void InitUsers();
void CleanupUsers();
void CleanupObjects();
void LoadPerfDataStorageDrivers();
void ShutdownPerfDataStorageDrivers();
void ImportLocalConfiguration(bool overwrite);
void ExecuteStartupScripts();
void CloseAgentTunnels();
void StopDataCollection();
void StopObjectMaintenanceThreads();
bool LoadPhysicalLinks();
void LoadObjectQueries();
void LoadSshKeys();
THREAD StartEventProcessor();
void StartHouseKeeper();
void StopHouseKeeper();
void InitStorageClassMigration();
void ShutdownStorageClassMigration();
void StartSNMPAgent();
void StopSNMPAgent();
void LoadTrapMappings();
void StartSnmpTrapReceiver();
void StopSnmpTrapReceiver();
void InitializeDeviceBackupInterface();
void UpdateDeviceBackupStatus();
void InitializeCloudConnectors();
void InitializeTrafficConnectors();
bool InitAIAssistant();
void ShutdownAIMessageManager();
void WakeupSyncerThread();

void CheckUserAuthenticationTokens(const shared_ptr<ScheduledTaskParameters>& parameters);
void ExecuteScheduledAction(const shared_ptr<ScheduledTaskParameters>& parameters);
void ExecuteScheduledAgentCommand(const shared_ptr<ScheduledTaskParameters>& parameters);
void ExecuteScheduledPackageDeployment(const shared_ptr<ScheduledTaskParameters>& parameters);
void ExecuteScheduledScript(const shared_ptr<ScheduledTaskParameters>& parameters);
void MaintenanceModeEnter(const shared_ptr<ScheduledTaskParameters>& parameters);
void MaintenanceModeLeave(const shared_ptr<ScheduledTaskParameters>& parameters);
void ProcessUnboundTunnels(const shared_ptr<ScheduledTaskParameters>& parameters);
void RenewAgentCertificates(const shared_ptr<ScheduledTaskParameters>& parameters);
void ReloadCRLs(const shared_ptr<ScheduledTaskParameters>& parameters);
void ExecuteReport(const shared_ptr<ScheduledTaskParameters>& parameters);
void ExpandCommentMacrosTask(const shared_ptr<ScheduledTaskParameters> &parameters);
void ScheduledFileUpload(const shared_ptr<ScheduledTaskParameters>& parameters);
void RegenerateAnomalyProfiles(const shared_ptr<ScheduledTaskParameters>& parameters);
void HourlyDataAggregationRollup(const shared_ptr<ScheduledTaskParameters>& parameters);
void KpiEngineCycleTask(const shared_ptr<ScheduledTaskParameters>& parameters);
void KpiSnapshotFreezeTask(const shared_ptr<ScheduledTaskParameters>& parameters);
void DailyDataAggregationRollup(const shared_ptr<ScheduledTaskParameters>& parameters);
void SyncTrafficObserverConfig(const shared_ptr<ScheduledTaskParameters>& parameters);

void InitCountryList();
void InitCurrencyList();

void LoadOUIDatabase();
void LoadAssetManagementSchema();

void StartPackageDeploymentManager();
void StopPackageDeploymentManager();

bool InitWebAPI();
void StartWebAPIListener();
void StartWebAPI();
void ShutdownWebAPI();

/**
 * Syslog server control
 */
void StartSyslogServer();
void StopSyslogServer();

/**
 * Windows event log server control
 */
void StartWindowsEventProcessing();
void StopWindowsEventProcessing();

/**
 * OpenTelemetry log server control
 */
void StartOtelLogProcessing();
void StopOtelLogProcessing();

/**
 * Thread functions
 */
void Syncer();
void DiscoveredAddressPoller();
void PollManager(Condition *startCondition);
void ClientListenerThread();
void MobileDeviceListenerThread();
void ISCListener();
void LocalAdminListenerThread();
void BeaconPoller();
void ReportingServerConnector();
void ServerStatCollector();
void TunnelListenerThread();
void LDAPSyncThread();
void StopLDAPSynchronization();

/**
 * Global variables
 */
NXCORE_EXPORTABLE TCHAR g_szConfigFile[MAX_PATH] = _T("{search}");
NXCORE_EXPORTABLE TCHAR g_szLogFile[MAX_PATH] = DEFAULT_LOG_FILE;
uint32_t g_logRotationMode = NXLOG_ROTATION_BY_SIZE;
uint64_t g_maxLogSize = 16384 * 1024;
uint32_t g_logHistorySize = 4;
TCHAR g_szDailyLogFileSuffix[64] = _T("");
NXCORE_EXPORTABLE TCHAR g_szDumpDir[MAX_PATH] = DEFAULT_DUMP_DIR;
char g_codePage[256] = "";
char g_curlSSLBackend[32] = "";
NXCORE_EXPORTABLE TCHAR g_szListenAddress[MAX_PATH] = _T("*");
#ifndef _WIN32
NXCORE_EXPORTABLE TCHAR g_szPIDFile[MAX_PATH] = _T("/var/run/netxmsd.pid");
#endif
uint32_t g_discoveryPollingInterval;
uint32_t g_statusPollingInterval;
uint32_t g_configurationPollingInterval;
uint32_t g_routingTableUpdateInterval;
uint32_t g_topologyPollingInterval;
uint32_t g_conditionPollingInterval;
uint32_t g_instancePollingInterval;
uint32_t g_icmpPollingInterval;
uint32_t g_autobindPollingInterval;
uint32_t g_mapUpdatePollingInterval;
NXCORE_EXPORTABLE uint32_t g_icmpPingSize;
NXCORE_EXPORTABLE uint32_t g_icmpPingTimeout = 1500;    // ICMP ping timeout (milliseconds)
uint32_t g_auditFlags;
uint32_t g_pollsBetweenPrimaryIpUpdate = 1;
int64_t g_offlineDataRelevanceTime = 86400000;  // Default offline data relevance time (milliseconds)
PrimaryIPUpdateMode g_primaryIpUpdateMode = PrimaryIPUpdateMode::NEVER;
NXCORE_EXPORTABLE TCHAR g_netxmsdDataDir[MAX_PATH] = _T("");
NXCORE_EXPORTABLE TCHAR g_netxmsdLibDir[MAX_PATH] = _T("");
NXCORE_EXPORTABLE uint32_t g_processAffinityMask = DEFAULT_AFFINITY_MASK;
NXCORE_EXPORTABLE uint64_t g_serverId = 0;
RSA_KEY g_serverKey = nullptr;
time_t g_serverStartTime = 0;
uint32_t g_agentCommandTimeout = 4000;  // Default timeout for requests to agent
uint32_t g_agentConnectionTimeout = 5000;  // Default timeout for establishing connection with agent
uint32_t g_agentConnectionRetries = 0;  // Default number of retries for establishing connection with agent
uint32_t g_agentRestartWaitTime = 0;   // Wait time for agent restart in seconds
uint32_t g_agentUploadBandwidthLimit = 0;
uint32_t g_thresholdRepeatInterval = 0;	// Disabled by default
uint32_t g_requiredPolls = 1;
int32_t g_instanceRetentionTime = 7; // Default instance retention time (in days)
SNMP_Version g_snmpMinVersion = SNMP_VERSION_1;
uint32_t g_snmpTrapStormCountThreshold = 0;
uint32_t g_snmpTrapStormDurationThreshold = 15;
DB_DRIVER g_dbDriver = nullptr;
NXCORE_EXPORTABLE ThreadPool *g_mainThreadPool = nullptr;
NXCORE_EXPORTABLE BACnetClient g_bacnetClient;
int16_t g_defaultAgentCacheMode = AGENT_CACHE_OFF;
InetAddressList g_peerNodeAddrList;
Condition g_dbPasswordReady(true);
wchar_t g_startupSqlScriptPath[MAX_PATH] = L"";
wchar_t g_dbSessionSetupSqlScriptPath[MAX_PATH] = L"";
char g_snmpCodepage[16] = "";

/**
 * Static data
 */
static THREAD s_pollManagerThread = INVALID_THREAD_HANDLE;
static THREAD s_syncerThread = INVALID_THREAD_HANDLE;
static THREAD s_clientListenerThread = INVALID_THREAD_HANDLE;
static THREAD s_mobileDeviceListenerThread = INVALID_THREAD_HANDLE;
static THREAD s_tunnelListenerThread = INVALID_THREAD_HANDLE;
static THREAD s_eventProcessorThread = INVALID_THREAD_HANDLE;
static THREAD s_statCollectorThread = INVALID_THREAD_HANDLE;
static THREAD s_ldapSyncThread = INVALID_THREAD_HANDLE;
static ShutdownReason s_shutdownReason = ShutdownReason::OTHER;
static StringSet s_components;
static ObjectArray<LicenseProblem> s_licenseProblems(0, 16, Ownership::True);
static Mutex s_licenseProblemsLock;
static uint32_t s_licenseProblemId = 1;
static Condition s_initCompletedCondition(true);
static bool s_activationStarted = false;
static int s_serverExitCode = 0;

/**
 * Set process exit code used by the shutdown path (cluster switchover sets
 * NETXMSD_EXIT_RESTART_STANDBY to request restart into standby)
 */
void NXCORE_EXPORTABLE SetServerExitCode(int exitCode)
{
   s_serverExitCode = exitCode;
}

#ifndef _WIN32
static pthread_t m_signalHandlerThread;
#endif

/**
 * Wait for server startup completion
 */
void NXCORE_EXPORTABLE WaitForServerStartupCompletion()
{
   s_initCompletedCondition.wait();
}

/**
 * Register component
 */
void NXCORE_EXPORTABLE RegisterComponent(const TCHAR *id)
{
   s_components.add(id);
}

/**
 * Check if component with given ID is registered
 */
bool NXCORE_EXPORTABLE IsComponentRegistered(const TCHAR *id)
{
   return s_components.contains(id);
}

/**
 * Fill NXCP message with components data
 */
void FillComponentsMessage(NXCPMessage *msg)
{
   s_components.fillMessage(msg, VID_COMPONENT_LIST_BASE, VID_NUM_COMPONENTS);
}

/**
 * Get registered server components as JSON array
 */
json_t NXCORE_EXPORTABLE *ComponentsToJson()
{
   json_t *json = json_array();
   s_components.forEach(
      [json] (const TCHAR *id) -> EnumerationCallbackResult
      {
         json_array_append_new(json, json_string_t(id));
         return _CONTINUE;
      });
   return json;
}

/**
 * Register license problem. Returns assigned problem ID.
 */
uint32_t NXCORE_EXPORTABLE RegisterLicenseProblem(const TCHAR *component, const TCHAR *type, const TCHAR *description)
{
   s_licenseProblemsLock.lock();
   auto p = new LicenseProblem(s_licenseProblemId++, component, type, description);
   s_licenseProblems.add(p);
   s_licenseProblemsLock.unlock();
   EventBuilder(EVENT_LICENSE_PROBLEM, GetServerEventSourceId())
      .param(_T("description"), description)
      .post();
   return p->id;
}

/**
 * Unregister license problem using problem ID.
 */
void NXCORE_EXPORTABLE UnregisterLicenseProblem(uint32_t id)
{
   s_licenseProblemsLock.lock();
   for(int i = 0; i < s_licenseProblems.size(); i++)
      if (s_licenseProblems.get(i)->id == id)
      {
         s_licenseProblems.remove(i);
         break;
      }
   s_licenseProblemsLock.unlock();
}

/**
 * Unregister license problem using component name and problem type.
 */
void NXCORE_EXPORTABLE UnregisterLicenseProblem(const TCHAR *component, const TCHAR *type)
{
   s_licenseProblemsLock.lock();
   for(int i = 0; i < s_licenseProblems.size(); i++)
   {
      LicenseProblem *p = s_licenseProblems.get(i);
      if (!_tcsicmp(p->component, component) && !_tcsicmp(p->type, type))
      {
         s_licenseProblems.remove(i);
         break;
      }
   }
   s_licenseProblemsLock.unlock();
}

/**
 * Fill NXCP message with list of license problems
 */
void NXCORE_EXPORTABLE FillLicenseProblemsMessage(NXCPMessage *msg)
{
   uint32_t fieldId = VID_LICENSE_PROBLEM_BASE;
   s_licenseProblemsLock.lock();
   for(int i = 0; i < s_licenseProblems.size(); i++)
   {
      LicenseProblem *p = s_licenseProblems.get(i);
      msg->setField(fieldId++, p->id);
      msg->setFieldFromTime(fieldId++, p->timestamp);
      msg->setField(fieldId++, p->component);
      msg->setField(fieldId++, p->type);
      msg->setField(fieldId++, p->description);
      fieldId += 5;
   }
   msg->setField(VID_LICENSE_PROBLEM_COUNT, s_licenseProblems.size());
   s_licenseProblemsLock.unlock();
}

/**
 * Get timestamp of given license problem
 */
time_t NXCORE_EXPORTABLE GetLicenseProblemTimestamp(uint32_t id)
{
   LockGuard lockGuard(s_licenseProblemsLock);
   for(int i = 0; i < s_licenseProblems.size(); i++)
      if (s_licenseProblems.get(i)->id == id)
         return s_licenseProblems.get(i)->timestamp;
   return 0;
}

/**
 * Read lock flag from database. We cannot use ConfigReadInt here because it uses cached values.
 */
static int32_t ReadLockFlag()
{
   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
   DB_RESULT hResult = DBSelect(hdb, L"SELECT var_value FROM config WHERE var_name='DBLockFlag'");
   if (hResult == nullptr)
      return -1;

   int32_t lockFlag = DBGetNumRows(hResult) > 0 ? DBGetFieldInt32(hResult, 0, 0) : 0;
   DBFreeResult(hResult);
   DBConnectionPoolReleaseConnection(hdb);
   return lockFlag;
}

/**
 * Read lock status from database. We cannot use ConfigReadStr here because it uses cached values.
 */
static void ReadLockStatus(wchar_t *buffer)
{
   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
   DB_RESULT hResult = DBSelect(hdb, L"SELECT var_value FROM config WHERE var_name='DBLockStatus'");
   if (hResult == nullptr)
   {
      wcscpy(buffer, L"ERROR");
   }
   else
   {
      if (DBGetNumRows(hResult) > 0)
      {
         DBGetField(hResult, 0, 0, buffer, 256);
      }
      else
      {
         wcscpy(buffer, L"UNLOCKED");
      }
      DBFreeResult(hResult);
   }
   DBConnectionPoolReleaseConnection(hdb);
}

/**
 * Lock entire database and clear all other locks
 * Will return FALSE if someone already locked database
 */
static bool LockDatabase(InetAddress *lockAddr, wchar_t *lockInfo)
{
   bool success = false;

   *lockAddr = InetAddress();
   lockInfo[0] = 0;

   // Check current database lock status
   int retryCount = 10;
retry:
   wchar_t buffer[256];
   ReadLockStatus(buffer);
   nxlog_debug_tag(L"db.lock", 6, L"DBLockStatus=\"%s\"", buffer);

   if (!wcscmp(buffer, L"UNLOCKED"))
   {
      if (--retryCount < 0)
      {
         wcscpy(lockInfo, L"LOCK ERROR");
         nxlog_debug_tag(L"db.lock", 1, L"Failed to acquire database lock after multiple attempts");
         return false;
      }

      if (ReadLockFlag() != 0)
      {
         nxlog_debug_tag(L"db.lock", 6, L"Another instance is in the process of acquiring lock");
         ThreadSleepMs(1000); // Wait for other instance to complete lock acquisition or exit
         goto retry;
      }

      // First phase of double lock - set temporary flag
      int32_t lockFlag;
      RAND_bytes((BYTE *)&lockFlag, sizeof(int32_t));
      lockFlag &= 0x7FFFFFFF;  // Ensure positive value
      ConfigWriteInt(L"DBLockFlag", lockFlag, true, false, false);
      ThreadSleepMs(500);  // Small delay to ensure that if other instance also writes flag, we will read updated value
      int32_t checkFlag = ReadLockFlag();
      if (checkFlag != lockFlag)
      {
         nxlog_debug_tag(L"db.lock", 6, L"Double lock first phase failed: written flag=%d, read flag=%d", lockFlag, checkFlag);
         ThreadSleepMs(1000); // Wait for other instance to complete lock acquisition or exit
         goto retry;  // Another instance is in the process of acquiring lock
      }

      nxlog_debug_tag(L"db.lock", 6, L"Double lock first phase succeeded");

      if (HAIsClusterMode())
         wcscpy(buffer, L"CLUSTER");
      else
         GetLocalIPAddress().toString(buffer);
      ConfigWriteStr(L"DBLockStatus", buffer, true, false);
      GetSysInfoStr(buffer, sizeof(buffer));
      ConfigWriteStr(L"DBLockInfo", buffer, true, false);
      ConfigWriteUInt32(L"DBLockPID", GetCurrentProcessId(), true, false);
      ConfigWriteInt(L"DBLockFlag", 0, true, false, false);
      success = true;
   }
   else if (HAIsClusterMode() && !wcscmp(buffer, L"CLUSTER"))
   {
      // Cluster members share the instance lock; the HA lease arbitrates
      // between them, and the lock only rejects non-member instances
      nxlog_debug_tag(L"db.lock", 4, L"Database lock is held by the cluster");
      success = true;
   }
   else if (!wcsncmp(buffer, L"NXDBMGR", 7))
   {
      wcslcpy(lockInfo, buffer, 256);
   }
   else if (!wcscmp(buffer, L"CLUSTER"))
   {
      wcslcpy(lockInfo, buffer, 256);
   }
   else if (wcscmp(buffer, L"ERROR"))
   {
      *lockAddr = InetAddress::parse(buffer);
      ConfigReadStr(L"DBLockInfo", lockInfo, 256, L"<error>");
   }

   return success;
}

/**
 * Unlock database
 */
void NXCORE_EXPORTABLE UnlockDatabase()
{
   if (HAIsClusterMode())
      return;  // the lock is shared by all cluster members; only nxdbmgr removes it

   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
   ConfigWriteStr(hdb, L"DBLockStatus", L"UNLOCKED", false);
   ConfigWriteStr(hdb, L"DBLockInfo", L"", false);
   ConfigWriteUInt32(hdb, L"DBLockPID", 0, false);
   ConfigWriteInt(hdb, L"DBLockFlag", 0, false);
   DBConnectionPoolReleaseConnection(hdb);
}

/**
 * Disconnect from database (exportable function for startup module)
 */
void NXCORE_EXPORTABLE ShutdownDatabase()
{
   DBConnectionPoolShutdown();
   DBUnloadDriver(g_dbDriver);
}

/**
 * Create data directory
 */
static bool CreateDataDirectory(const TCHAR *name)
{
   TCHAR path[MAX_PATH];
   _tcscpy(path, g_netxmsdDataDir);
   _tcscat(path, name);
   NX_STAT_STRUCT st;
   if (CALL_STAT_FOLLOW_SYMLINK(path, &st) == 0)
   {
      if (S_ISDIR(st.st_mode))
         return true;

      nxlog_write_tag(NXLOG_ERROR, DEBUG_TAG_STARTUP, _T("Cannot create data directory \"%s\" (file with same name already exists)"), path);
      return false;
   }

   if (!CreateDirectoryTree(path))
   {
      nxlog_write_tag(NXLOG_ERROR, DEBUG_TAG_STARTUP, _T("Error creating data directory \"%s\" (%s)"), path, _tcserror(errno));
      return false;
   }
   nxlog_write_tag(NXLOG_INFO, DEBUG_TAG_STARTUP, _T("Data directory \"%s\" successfully created"), path);
   return true;
}

/**
 * Check data directory for existence
 */
static bool CheckDataDirectory()
{
   NX_STAT_STRUCT st;
   if (CALL_STAT_FOLLOW_SYMLINK(g_netxmsdDataDir, &st) != 0)
   {
      if (!CreateDirectoryTree(g_netxmsdDataDir))
      {
         nxlog_write_tag(NXLOG_ERROR, DEBUG_TAG_STARTUP, _T("Data directory \"%s\" does not exist and cannot be created, or is inaccessible"), g_netxmsdDataDir);
         return false;
      }
      nxlog_write_tag(NXLOG_INFO, DEBUG_TAG_STARTUP, _T("Data directory \"%s\" successfully created"), g_netxmsdDataDir);
	}

   if (!CreateDataDirectory(DDIR_PACKAGES))
      return false;

   if (!CreateDataDirectory(DDIR_BACKGROUNDS))
      return false;

   if (!CreateDataDirectory(DDIR_HOUSEKEEPER))
      return false;

   if (!CreateDataDirectory(DDIR_IMAGES))
      return false;

   if (!CreateDataDirectory(DDIR_FILES))
      return false;

   if (!CreateDataDirectory(DDIR_CRL))
      return false;

   if (!CreateDataDirectory(DDIR_MIBS))
      return false;

   if (!CreateDataDirectory(DDIR_CERT))
      return false;

   return true;
}

/**
 * Load global configuration parameters
 */
static void LoadGlobalConfig()
{
   if (MetaDataReadInt32(_T("SingleTablePerfData"), 0))
   {
      nxlog_debug_tag(_T("dc"), 1, _T("Using single table for performance data storage"));
      g_flags |= AF_SINGLE_TABLE_PERF_DATA;
   }

   g_conditionPollingInterval = ConfigReadInt(_T("Objects.Conditions.PollingInterval"), 60);
   g_configurationPollingInterval = ConfigReadInt(_T("Objects.ConfigurationPollingInterval"), 3600);
   g_discoveryPollingInterval = ConfigReadInt(_T("NetworkDiscovery.PassiveDiscovery.Interval"), 900);
   g_icmpPollingInterval = ConfigReadInt(_T("ICMP.PollingInterval"), 60);
   g_instancePollingInterval = ConfigReadInt(_T("DataCollection.InstancePollingInterval"), 600);
   g_routingTableUpdateInterval = ConfigReadInt(_T("Topology.RoutingTable.UpdateInterval"), 300);
   g_statusPollingInterval = ConfigReadInt(_T("Objects.StatusPollingInterval"), 60);
   g_topologyPollingInterval = ConfigReadInt(_T("Topology.PollingInterval"), 1800);
   g_autobindPollingInterval = ConfigReadInt(_T("Objects.AutobindPollingInterval"), 3600);
   g_mapUpdatePollingInterval = ConfigReadInt(_T("Objects.NetworkMaps.UpdateInterval"), 60);
   DCObject::m_defaultPollingInterval = ConfigReadInt(_T("DataCollection.DefaultDCIPollingInterval"), 60);
   g_defaultAgentCacheMode = (INT16)ConfigReadInt(_T("Agent.DefaultCacheMode"), AGENT_CACHE_OFF);
   if ((g_defaultAgentCacheMode != AGENT_CACHE_ON) && (g_defaultAgentCacheMode != AGENT_CACHE_OFF))
   {
      nxlog_debug_tag(_T("dc"), 1, _T("Invalid value %d of Agent.DefaultCacheMode: reset to %d (OFF)"), g_defaultAgentCacheMode, AGENT_CACHE_OFF);
      if (!HAIsClusterMode())   // runs during passive bring-up on cluster nodes, which must not write configuration
         ConfigWriteInt(_T("Agent.DefaultCacheMode"), AGENT_CACHE_OFF, true, true, true);
      g_defaultAgentCacheMode = AGENT_CACHE_OFF;
   }
   if (ConfigReadBoolean(_T("Objects.Subnets.DeleteEmpty"), true))
      g_flags |= AF_DELETE_EMPTY_SUBNETS;
   if (ConfigReadBoolean(_T("SNMP.Traps.Enable"), true))
      g_flags |= AF_ENABLE_SNMP_TRAPD;
   if (ConfigReadBoolean(_T("SNMP.Traps.ProcessUnmanagedNodes"), false))
      g_flags |= AF_TRAPS_FROM_UNMANAGED_NODES;
   if (ConfigReadBoolean(_T("SNMP.Traps.LogAll"), false))
      g_flags |= AF_LOG_ALL_SNMP_TRAPS;
   if (ConfigReadBoolean(_T("SNMP.Traps.AllowVarbindsConversion"), true))
      g_flags |= AF_ALLOW_TRAP_VARBIND_CONVERSION;
   if (ConfigReadBoolean(_T("SNMP.Traps.UnmatchedTrapEvent"), true))
      g_flags |= AF_ENABLE_UNMATCHED_TRAP_EVENT;
   if (ConfigReadBoolean(_T("Objects.EnableZoning"), false))
      g_flags |= AF_ENABLE_ZONING;
   if (ConfigReadBoolean(_T("NetworkDiscovery.UseSNMPTraps"), false))
      g_flags |= AF_SNMP_TRAP_DISCOVERY;
   if (ConfigReadBoolean(_T("NetworkDiscovery.UseSyslog"), false))
      g_flags |= AF_SYSLOG_DISCOVERY;
   if (ConfigReadBoolean(_T("Objects.Interfaces.Enable8021xStatusPoll"), true))
      g_flags |= AF_ENABLE_8021X_STATUS_POLL;
   if (ConfigReadBoolean(_T("Objects.Nodes.ResolveNames"), true))
      g_flags |= AF_RESOLVE_NODE_NAMES;
   if (ConfigReadBoolean(_T("Objects.Nodes.SyncNamesWithDNS"), false))
      g_flags |= AF_SYNC_NODE_NAMES_WITH_DNS;
   if (ConfigReadBoolean(_T("Objects.Nodes.SyncNamesWithSNMPSysName"), false))
      g_flags |= AF_SYNC_NODE_NAMES_WITH_SNMP_SYSNAME;
   if (ConfigReadBoolean(_T("Objects.Security.CheckTrustedObjects"), false))
      g_flags |= AF_CHECK_TRUSTED_OBJECTS;
   if (ConfigReadBoolean(_T("Objects.AutobindOnConfigurationPoll"), true))
      g_flags |= AF_AUTOBIND_ON_CONF_POLL;
   if (ConfigReadBoolean(_T("NetworkDiscovery.MergeDuplicateNodes"), false))
      g_flags |= AF_MERGE_DUPLICATE_NODES;
   if (ConfigReadBoolean(_T("NXSL.EnableContainerFunctions"), true))
   {
      g_flags |= AF_ENABLE_NXSL_CONTAINER_FUNCTIONS;
      nxlog_debug_tag(_T("nxsl"), 3, _T("NXSL container management functions enabled"));
   }
   if (ConfigReadBoolean(_T("NXSL.EnableFileIOFunctions"), false))
   {
      g_flags |= AF_ENABLE_NXSL_FILE_IO_FUNCTIONS;
      nxlog_debug_tag(_T("nxsl"), 3, _T("NXSL file I/O functions enabled"));
   }
   LoadNXSLHttpRequestsConfiguration();
   if (ConfigReadBoolean(_T("Scripts.RestrictWriteAccess"), true))
   {
      g_flags |= AF_RESTRICT_SCRIPT_WRITES;
      nxlog_debug_tag(_T("nxsl"), 3, _T("Write access restricted for transformation, filter, and analysis scripts"));
   }
   if (ConfigReadBoolean(_T("NetworkDiscovery.UseFQDNForNodeNames"), true))
      g_flags |= AF_USE_FQDN_FOR_NODE_NAMES;
   if (ConfigReadBoolean(_T("DataCollection.ApplyDCIFromTemplateToDisabledDCI"), true))
      g_flags |= AF_APPLY_TO_DISABLED_DCI_FROM_TEMPLATE;
   if (ConfigReadBoolean(_T("Server.Security.CaseInsensitiveLoginNames"), false))
      g_flags |= AF_CASE_INSENSITIVE_LOGINS;
   if (ConfigReadBoolean(_T("SNMP.Traps.SourcesInAllZones"), false))
      g_flags |= AF_TRAP_SOURCES_IN_ALL_ZONES;
   if (ConfigReadBoolean(_T("ICMP.CollectPollStatistics"), true))
      g_flags |= AF_COLLECT_ICMP_STATISTICS;
   if (ConfigReadBoolean(_T("DataCollection.Scheduler.RequireConnectivity"), false))
      g_flags |= AF_DC_SCHEDULER_REQUIRES_CONNECTIVITY;
   if (ConfigReadBoolean(L"Events.ProcessingMetadata", false))
      g_flags |= AF_RECORD_EVENT_PROCESSING_METADATA;

   switch(ConfigReadInt(_T("NetworkDiscovery.Type"), 0))
   {
      case 1:  // Passive only
         g_flags |= AF_PASSIVE_NETWORK_DISCOVERY;
         break;
      case 2:  // Active only
         g_flags |= AF_ACTIVE_NETWORK_DISCOVERY;
         break;
      case 3:  // Active and passive
         g_flags |= AF_PASSIVE_NETWORK_DISCOVERY | AF_ACTIVE_NETWORK_DISCOVERY;
         break;
      default:
         break;
   }

   switch(ConfigReadInt(_T("DBWriter.HouseKeeperInterlock"), 0))
   {
      case 0:  // Auto
         if (g_dbSyntax == DB_SYNTAX_MSSQL)
            g_flags |= AF_DBWRITER_HK_INTERLOCK;
         else
            g_flags &= ~AF_DBWRITER_HK_INTERLOCK;
         break;
      case 1:  // Off
         g_flags &= ~AF_DBWRITER_HK_INTERLOCK;
         break;
      case 2:  // On
         g_flags |= AF_DBWRITER_HK_INTERLOCK;
         break;
      default:
         break;
   }
   nxlog_write_tag(NXLOG_INFO, _T("db.writer"), _T("DBWriter/Housekeeper interlock is %s"), (g_flags & AF_DBWRITER_HK_INTERLOCK) ? _T("ON") : _T("OFF"));

   if (g_netxmsdDataDir[0] == 0)
   {
      GetNetXMSDirectory(nxDirData, g_netxmsdDataDir);
      nxlog_debug_tag(_T("core"), 1, _T("Data directory set to %s"), g_netxmsdDataDir);
   }
   else
   {
      nxlog_debug_tag(_T("core"), 1, _T("Using data directory %s"), g_netxmsdDataDir);
      SetNetXMSDataDirectory(g_netxmsdDataDir);
   }

   g_icmpPingSize = ConfigReadInt(_T("ICMP.PingSize"), 46);
   if (g_icmpPingSize < MIN_PING_SIZE)
      g_icmpPingSize = MIN_PING_SIZE;
   else if (g_icmpPingSize > MAX_PING_SIZE)
      g_icmpPingSize = MAX_PING_SIZE;

   g_icmpPingTimeout = ConfigReadInt(_T("ICMP.PingTimeout"), 1500);
   g_agentCommandTimeout = ConfigReadInt(_T("Agent.CommandTimeout"), 4000);
   g_agentConnectionTimeout = ConfigReadInt(_T("Agent.ConnectionTimeout"), 5000);
   g_agentConnectionRetries = ConfigReadInt(_T("Agent.ConnectionRetries"), 0);
   g_agentRestartWaitTime = ConfigReadInt(_T("Agent.RestartWaitTime"), 0);
   g_agentUploadBandwidthLimit = ConfigReadInt(_T("Agent.UploadBandwidthLimit"), 0);
   UpdateAgentReverseTunnelMode();
   g_thresholdRepeatInterval = ConfigReadInt(_T("DataCollection.ThresholdRepeatInterval"), 0);
   g_requiredPolls = ConfigReadInt(_T("Objects.PollCountForStatusChange"), 1);
   g_offlineDataRelevanceTime = ConfigReadInt(_T("DataCollection.OfflineDataRelevanceTime"), 86400) * 1000L; // Config value is in seconds
   g_instanceRetentionTime = ConfigReadInt(_T("DataCollection.InstanceRetentionTime"), 7); // Config values are in days
   g_snmpMinVersion = SNMP_VersionFromInt(ConfigReadInt(_T("SNMP.MinVersion"), 0));
   g_snmpTrapStormCountThreshold = ConfigReadInt(_T("SNMP.Traps.RateLimit.Threshold"), 0);
   g_snmpTrapStormDurationThreshold = ConfigReadInt(_T("SNMP.Traps.RateLimit.Duration"), 15);
   ConfigReadStrUTF8(_T("SNMP.Codepage"), g_snmpCodepage, 16, "");

   switch(ConfigReadInt(_T("Objects.Nodes.ResolveDNSToIPOnStatusPoll"), static_cast<int>(PrimaryIPUpdateMode::NEVER)))
   {
      case static_cast<int>(PrimaryIPUpdateMode::ALWAYS):
         g_primaryIpUpdateMode = PrimaryIPUpdateMode::ALWAYS;
         break;
      case static_cast<int>(PrimaryIPUpdateMode::ON_FAILURE):
         g_primaryIpUpdateMode = PrimaryIPUpdateMode::ON_FAILURE;
         break;
      default:
         g_primaryIpUpdateMode = PrimaryIPUpdateMode::NEVER;
         break;
   }
   g_pollsBetweenPrimaryIpUpdate = ConfigReadULong(_T("Objects.Nodes.ResolveDNSToIPOnStatusPoll.Interval"), 1);

   SnmpSetDefaultTimeout(ConfigReadInt(_T("SNMP.RequestTimeout"), 1500));
   SnmpSetDefaultRetryCount(ConfigReadInt(_T("SNMP.RetryCount"), 3));

   g_clientFirstPacketTimeout = ConfigReadULong(_T("Client.FirstPacketTimeout"), 2000);
   if (g_clientFirstPacketTimeout < 100)
      g_clientFirstPacketTimeout = 100;
   nxlog_debug_tag(_T("client.session"), 2, _T("Client first packet timeout set to %u milliseconds"), g_clientFirstPacketTimeout);

   g_clientLoginTimeout = std::min(ConfigReadULong(L"Client.LoginTimeout", 180), static_cast<uint32_t>(86400));
   nxlog_debug_tag(L"client.session", 2, L"Client login timeout set to %u seconds", g_clientLoginTimeout);
}

/**
 * Initialize cryptografic functions
 */
static bool InitCryptography()
{
   nxlog_debug_tag(_T("crypto"), 4, _T("Supported ciphers: %s"), NXCPGetSupportedCiphersAsText().cstr());

   OPENSSL_init_ssl(0, nullptr);

   bool success = false;
   if (LoadServerCertificate(&g_serverKey))
   {
      nxlog_debug_tag(_T("crypto"), 1, _T("Server certificate loaded"));
   }
   LoadInternalCACertificate();

   // Auto-generate certificates if none configured
   if (!IsServerCertificateLoaded())
   {
      if (GenerateAutoSignedCertificates(&g_serverKey))
      {
         nxlog_write_tag(NXLOG_INFO, _T("crypto"), _T("Using auto-generated self-signed certificates for agent tunnels"));
      }
   }

   if (g_serverKey != nullptr)
   {
      nxlog_debug_tag(_T("crypto"), 1, _T("Using server certificate key"));
      success = true;
   }
   else
   {
      wchar_t keyFile[MAX_PATH];
      wcscpy(keyFile, g_netxmsdDataDir);
      wcscat(keyFile, DFILE_KEYS);
      g_serverKey = RSALoadKey(keyFile);
      if (g_serverKey == nullptr)
      {
         nxlog_debug_tag(_T("crypto"), 1, _T("Generating RSA key pair..."));
         g_serverKey = RSAGenerateKey(NETXMS_RSA_KEYLEN);
         if (g_serverKey != nullptr)
         {
            if (RSASaveKey(g_serverKey, keyFile))
            {
               success = true;
            }
            else
            {
               nxlog_write_tag(NXLOG_ERROR, _T("crypto"), _T("Cannot save server key to file \"%s\""), keyFile);
            }
         }
         else
         {
            nxlog_write_tag(NXLOG_ERROR, _T("crypto"), _T("Failed to generate RSA key"));
         }
      }
      else
      {
         success = true;
      }
   }

   return success;
}

/**
 * Check if process with given PID exists and is a NetXMS server process
 */
static bool IsNetxmsdProcess(uint32_t pid)
{
#ifdef _WIN32
   bool result = false;
   HANDLE hProcess = OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, FALSE, pid);
   if (hProcess != NULL)
   {
      TCHAR szExtModule[MAX_PATH], szIntModule[MAX_PATH];
      if ((GetModuleBaseName(hProcess, NULL, szExtModule, MAX_PATH) > 0) &&
          (GetModuleBaseName(GetCurrentProcess(), NULL, szIntModule, MAX_PATH) > 0))
      {
         result = (_tcsicmp(szExtModule, szIntModule) == 0);
      }
      else
      {
         // Cannot read process name, for safety assume that it's a server process
         result = true;
      }
      CloseHandle(hProcess);
   }
   return result;
#else
   return kill((pid_t)pid, 0) != -1;
#endif
}

/**
 * Check if remote netxmsd is running
 */
static bool PeerNodeIsRunning(const InetAddress& addr)
{
   // Called before InitCryptography(); server key file may not exist (server certificate key is used instead)
   wchar_t keyFile[MAX_PATH];
   wcscpy(keyFile, g_netxmsdDataDir);
   wcscat(keyFile, DFILE_KEYS);
   RSA_KEY key = RSALoadKey(keyFile);
   if (key == nullptr)
      key = RSAGenerateKey(NETXMS_RSA_KEYLEN);

   shared_ptr<AgentConnection> ac = make_shared<AgentConnection>(addr);
   if (ac->connect(key))
   {
      TCHAR result[MAX_RESULT_LENGTH];
#ifdef _WIN32
      uint32_t rcc = ac->getParameter(_T("Process.Count(netxmsd.exe)"), result, MAX_RESULT_LENGTH);
#else
      uint32_t rcc = ac->getParameter(_T("Process.Count(netxmsd)"), result, MAX_RESULT_LENGTH);
#endif
      RSAFree(key);
      if (rcc == ERR_SUCCESS)
      {
         return _tcstol(result, nullptr, 10) > 0;
      }
   }
   else
   {
      RSAFree(key);
   }

   uint16_t port = static_cast<uint16_t>(ConfigReadInt(_T("Client.ListenerPort"), SERVER_LISTEN_PORT_FOR_CLIENTS));
   return TcpPing(addr, port, 5000) == TCP_PING_SUCCESS;
}

/**
 * Database event handler
 */
static void DBEventHandler(uint32_t event, const WCHAR *arg1, const WCHAR *arg2, bool connLost, void *context)
{
	if (!(g_flags & AF_SERVER_INITIALIZED))
		return;     // Don't try to do anything if server is not ready yet

	BYTE queryHash[MD5_DIGEST_SIZE];
	TCHAR queryHashText[MD5_DIGEST_SIZE * 2 + 1];
	switch(event)
	{
		case DBEVENT_CONNECTION_LOST:
			PostSystemEvent(EVENT_DB_CONNECTION_LOST, GetServerEventSourceId());
			InterlockedOr64(&g_flags, AF_DB_CONNECTION_LOST);
			NotifyClientSessions(NX_NOTIFY_DBCONN_STATUS, FALSE);
			break;
		case DBEVENT_CONNECTION_RESTORED:
			PostSystemEvent(EVENT_DB_CONNECTION_RESTORED, GetServerEventSourceId());
			InterlockedAnd64(&g_flags, ~AF_DB_CONNECTION_LOST);
			NotifyClientSessions(NX_NOTIFY_DBCONN_STATUS, TRUE);
			break;
		case DBEVENT_QUERY_FAILED:
		   CalculateMD5Hash(arg1, wcslen(arg1) * sizeof(WCHAR), queryHash);
		   EventBuilder(EVENT_DB_QUERY_FAILED, GetServerEventSourceId())
		      .param(_T("query"), arg1)
		      .param(_T("message"), arg2)
		      .param(_T("connectionLost"), connLost ? 1 : 0)
		      .param(_T("hash"), BinToStr(queryHash, MD5_DIGEST_SIZE, queryHashText))
		      .post();
			break;
		default:
			break;
	}
}

/**
 * Send console message to session with open console
 */
static void SendConsoleMessage(ClientSession *session, TCHAR *message)
{
	if (session->isConsoleOpen())
	{
		NXCPMessage msg;
		msg.setCode(CMD_ADM_MESSAGE);
		msg.setField(VID_MESSAGE, message);
		session->postMessage(&msg);
	}
}

/**
 * Console writer
 */
static void LogConsoleWriter(const TCHAR *format, ...)
{
	TCHAR buffer[8192];
	va_list args;

	va_start(args, format);
	_vsntprintf(buffer, 8192, format, args);
	buffer[8191] = 0;
	va_end(args);

	WriteToTerminal(buffer);

	EnumerateClientSessions(SendConsoleMessage, buffer);
}

/**
 * Database session init callback
 */
static void DbSessionInitCallback(DB_HANDLE hdb)
{
   if ((g_dbSyntax == DB_SYNTAX_ORACLE) && (!strcmp(DBGetDriverName(DBGetDriver(hdb)), "ORACLE")))
   {
      DBQuery(hdb, _T("ALTER SESSION SET DDL_LOCK_TIMEOUT = 60"));
   }

   if (*g_dbSessionSetupSqlScriptPath != 0)
   {
      ExecuteSQLCommandFile(g_dbSessionSetupSqlScriptPath, hdb);
   }
}

/**
 * Get database password
 */
static void GetDatabasePassword()
{
   if (_tcscmp(g_szDbPassword, _T("?")))
      return;

   nxlog_write(NXLOG_INFO, _T("Server is waiting for database password to be supplied"));
   g_dbPasswordReady.wait(INFINITE);
   nxlog_debug(1, _T("Database password received"));
}

/**
 * Get log destination flags
 */
static inline uint32_t GetLogDestinationFlag()
{
   if (g_flags & AF_USE_SYSLOG)
      return NXLOG_USE_SYSLOG;
   if (g_flags & AF_USE_SYSTEMD_JOURNAL)
      return NXLOG_USE_SYSTEMD;
   if (g_flags & AF_LOG_TO_STDOUT)
      return NXLOG_USE_STDOUT;
   return 0;
}

/**
 * Scheduled task handler - enter maintenance mode
 */
static void DummyScheduledTaskExecutor(const shared_ptr<ScheduledTaskParameters>& parameters)
{
   nxlog_debug_tag(_T("scheduler"), 5, _T("Dummy scheduled task executed"));
}

/**
 * Regenerate maintenance mode events after monitoring state reset
 */
static void RegenerateMaintenanceModeEvents()
{
   if (!ConfigReadBoolean(L"Internal.MonitoringStateReset", false))
      return;

   nxlog_debug_tag(DEBUG_TAG_STARTUP, 1, L"Monitoring state was reset, regenerating maintenance mode events");

   auto regenerate = [](NetObj *object) -> EnumerationCallbackResult
   {
      if (object->isInMaintenanceMode())
      {
         uint32_t userId = object->getMaintenanceInitiator();
         TCHAR userName[MAX_USER_NAME];
         ResolveUserId(userId, userName, true);

         nxlog_debug_tag(DEBUG_TAG_STARTUP, 4, L"Regenerating maintenance mode event for %s [%u]", object->getName(), object->getId());

         uint64_t eventId = 0;
         EventBuilder(EVENT_MAINTENANCE_MODE_ENTERED, object->getId())
            .param(L"comments", L"Monitoring state reset - maintenance mode event regenerated")
            .param(L"userId", userId, EventBuilder::OBJECT_ID_FORMAT)
            .param(L"userName", userName)
            .storeEventId(&eventId)
            .post();

         if (eventId != 0)
            object->updateMaintenanceEventId(eventId);
      }
      return _CONTINUE;
   };

   g_idxNodeById.forEach(regenerate);
   g_idxClusterById.forEach(regenerate);
   g_idxCollectorById.forEach(regenerate);
   g_idxFacilityById.forEach(regenerate);
   g_idxPowerDomainById.forEach(regenerate);
   g_idxCoolingZoneById.forEach(regenerate);
   g_idxRoomById.forEach(regenerate);
   g_idxMobileDeviceById.forEach(regenerate);
   g_idxAccessPointById.forEach(regenerate);
   g_idxSensorById.forEach(regenerate);
   g_idxChassisById.forEach(regenerate);
   g_idxCircuitById.forEach(regenerate);
   g_idxCloudDomainById.forEach(regenerate);
   g_idxResourceById.forEach(regenerate);
   g_idxTrafficObserverById.forEach(regenerate);
   g_idxRackById.forEach(regenerate);
   g_idxObservationPointById.forEach(regenerate);

   ConfigDelete(L"Internal.MonitoringStateReset");

   nxlog_debug_tag(DEBUG_TAG_STARTUP, 1, L"Maintenance mode event regeneration completed");
}

/**
 * Server initialization
 */
bool NXCORE_EXPORTABLE Initialize()
{
	s_components.add(_T("CORE"));

	int64_t initStartTime = GetCurrentTimeMs();
	g_serverStartTime = static_cast<time_t>(initStartTime / 1000);

	if (!(g_flags & AF_USE_SYSLOG))
	{
		if (!nxlog_set_rotation_policy((int)g_logRotationMode, g_maxLogSize, (int)g_logHistorySize, g_szDailyLogFileSuffix))
			if (!(g_flags & AF_DAEMON))
				_tprintf(_T("WARNING: cannot set log rotation policy; using default values\n"));
	}
   if (!nxlog_open((g_flags & AF_USE_SYSLOG) ? NETXMSD_SYSLOG_NAME : g_szLogFile,
                   GetLogDestinationFlag() |
	                ((g_flags & AF_BACKGROUND_LOG_WRITER) ? NXLOG_BACKGROUND_WRITER : 0) |
                   ((g_flags & AF_DAEMON) ? 0 : NXLOG_PRINT_TO_STDOUT) |
                   ((g_flags & AF_LOG_IN_JSON_FORMAT) ? NXLOG_JSON_FORMAT : 0)))
   {
		_ftprintf(stderr, _T("FATAL ERROR: Cannot open log file\n"));
      return false;
   }
	nxlog_set_console_writer(LogConsoleWriter);
	nxlog_set_debug_writer(nullptr);

   nxlog_write_tag(NXLOG_INFO, DEBUG_TAG_STARTUP, _T("Starting NetXMS server version ") NETXMS_VERSION_STRING _T(" build tag ") NETXMS_BUILD_TAG);
   wchar_t timezone[32];
   nxlog_write_tag(NXLOG_INFO, DEBUG_TAG_STARTUP, _T("System time zone is %s"), GetSystemTimeZone(timezone, 32));
   nxlog_write_tag(NXLOG_INFO, _T("logger"), _T("Debug level set to %d"), nxlog_get_debug_level());
   nxlog_write_sensitive_debug_level_warnings();
   nxlog_write_tag(NXLOG_INFO, _T("config"), _T("Main configuration file: %s"), g_szConfigFile);
   nxlog_write_tag(NXLOG_INFO, _T("config"), _T("Configuration tree:"));
   g_serverConfig.print();

   nxlog_set_rotation_hook(
      [] () -> void
      {
         nxlog_write_tag(NXLOG_INFO, DEBUG_TAG_STARTUP, _T("NetXMS server version ") NETXMS_VERSION_STRING _T(" build tag ") NETXMS_BUILD_TAG);
         nxlog_write_sensitive_debug_level_warnings();
         nxlog_write_tag(NXLOG_INFO, _T("config"), _T("Main configuration file: %s"), g_szConfigFile);
         nxlog_write_tag(NXLOG_INFO, _T("config"), _T("Configuration tree:"));
         g_serverConfig.print();
      });

   if (g_netxmsdLibDir[0] == 0)
   {
      GetNetXMSDirectory(nxDirLib, g_netxmsdLibDir);
      nxlog_debug_tag(DEBUG_TAG_STARTUP, 1, _T("LIB directory set to %s"), g_netxmsdLibDir);
   }

	// Set code page
#ifndef _WIN32
   if (g_codePage[0] != 0)
   {
      if (SetDefaultCodepage(g_codePage))
      {
         nxlog_write_tag(NXLOG_INFO, DEBUG_TAG_STARTUP, _T("Code page set to %hs"), g_codePage);
      }
      else
      {
         nxlog_write_tag(NXLOG_WARNING, DEBUG_TAG_STARTUP, _T("Unable to set codepage to %hs"), g_codePage);
      }
   }
   else
   {
      nxlog_write_tag(NXLOG_INFO, DEBUG_TAG_STARTUP, _T("Using system default codepage"));
   }
#endif

	// Set process affinity mask
	if (g_processAffinityMask != DEFAULT_AFFINITY_MASK)
	{
#ifdef _WIN32
		if (SetProcessAffinityMask(GetCurrentProcess(), g_processAffinityMask))
		   nxlog_write_tag(NXLOG_INFO, DEBUG_TAG_STARTUP, _T("Process affinity mask set to 0x%08X"), g_processAffinityMask);
#else
		nxlog_write_tag(NXLOG_WARNING, DEBUG_TAG_STARTUP, _T("Setting process CPU affinity is not supported on this operating system"));
#endif
	}

	// Log hardware ID
	SMBIOS_Parse(SMBIOS_Reader);
	BYTE hwid[SHA1_DIGEST_SIZE];
	if (GetSystemHardwareId(hwid))
	{
	   TCHAR hwidText[SHA1_DIGEST_SIZE * 2 + 1];
	   nxlog_write_tag(NXLOG_INFO, DEBUG_TAG_STARTUP, _T("System hardware ID %s"), BinToStr(hwid, SHA1_DIGEST_SIZE, hwidText));
	}
	else
	{
      nxlog_write_tag(NXLOG_WARNING, DEBUG_TAG_STARTUP, _T("Cannot determine system hardware ID"));
	}

#ifdef _WIN32
	WSADATA wsaData;
	int wrc = WSAStartup(MAKEWORD(2, 2), &wsaData);
	if (wrc != 0)
	{
      TCHAR buffer[1024];
      nxlog_write_tag(NXLOG_ERROR, DEBUG_TAG_STARTUP, _T("Call to WSAStartup() failed (%s)"), GetSystemErrorText(wrc, buffer, 1024));
		return false;
	}
#endif

	InitLocalNetInfo();

	// Initialize libcurl once before any thread can create curl handles
	if (!InitializeLibCURL(g_curlSSLBackend))
	   nxlog_write_tag(NXLOG_WARNING, DEBUG_TAG_STARTUP, _T("libcurl initialization failed, HTTP client functionality will be unavailable"));

	// Initialize database driver and connect to database
	if (!DBInit())
		return false;
	g_dbDriver = DBLoadDriver(g_szDbDriver, g_szDbDrvParams, DBEventHandler, nullptr);
	if (g_dbDriver == nullptr)
		return false;

   // Start local administrative interface listener
   if (g_flags & AF_ENABLE_LOCAL_ADMIN_INTERFACE)
      ThreadCreate(LocalAdminListenerThread);
   else
      nxlog_write_tag(NXLOG_INFO, DEBUG_TAG_STARTUP, _T("Local administration interface is disabled by configuration"));

	// Wait for database password if needed
	GetDatabasePassword();

	// Execute database password command if configured
	ExecuteDatabasePasswordCommand();

	// Retrieve database credentials from Vault if configured
	RetrieveDatabaseCredentialsFromVault();

   // Set up callback for DBConnect
   DBSetSessionInitCallback(DbSessionInitCallback);

	// Connect to database
	DB_HANDLE hdbBootstrap = nullptr;
	TCHAR errorText[DBDRV_MAX_ERROR_TEXT];
	for(int i = 0; ; i++)
	{
	   hdbBootstrap = DBConnect(g_dbDriver, g_szDbServer, g_szDbName, g_szDbLogin, g_szDbPassword, g_szDbSchema, errorText);
		if ((hdbBootstrap != nullptr) || (i == 5))
			break;
		ThreadSleep(5);
	}
	if (hdbBootstrap == nullptr)
	{
		nxlog_write_tag(NXLOG_ERROR, _T("db"), _T("Unable to establish connection with database (%s)"), errorText);
		return false;
	}
	nxlog_debug_tag(_T("db"), 1, _T("Successfully connected to database %s@%s"), g_szDbName, g_szDbServer);

   // Run SQL commands from file if set
   if (*g_startupSqlScriptPath != 0)
   {
      ExecuteSQLCommandFile(g_startupSqlScriptPath, hdbBootstrap);
   }

	// Check database schema version
	int32_t schemaVersionMajor, schemaVersionMinor;
	if (!DBGetSchemaVersion(hdbBootstrap, &schemaVersionMajor, &schemaVersionMinor))
	{
	   nxlog_write_tag(NXLOG_ERROR, _T("db"), _T("Unable to get database schema version"));
      DBDisconnect(hdbBootstrap);
      return false;
	}

	if ((schemaVersionMajor != DB_SCHEMA_VERSION_MAJOR) || (schemaVersionMinor != DB_SCHEMA_VERSION_MINOR))
	{
		nxlog_write_tag(NXLOG_ERROR, _T("db"), _T("Your database has format version %d.%d, but server is compiled for version %d.%d"), schemaVersionMajor, schemaVersionMinor, DB_SCHEMA_VERSION_MAJOR, DB_SCHEMA_VERSION_MINOR);
		DBDisconnect(hdbBootstrap);
		return false;
	}

	// Read database syntax
	g_dbSyntax = DBGetSyntax(hdbBootstrap);

   if (g_dbSyntax == DB_SYNTAX_PGSQL)
   {
      DB_RESULT hResult = DBSelect(hdbBootstrap, _T("SELECT version()"));
      if (hResult != nullptr)
      {
         if (DBGetNumRows(hResult) > 0)
         {
            char version[256];
            DBGetFieldA(hResult, 0, 0, version, 256);
            int major, minor;
            if (sscanf(version, "PostgreSQL %d.%d.", &major, &minor) == 2)
            {
               nxlog_debug_tag(_T("db"), 1, _T("Detected PostgreSQL version %d.%d"), major, minor);
               if ((major >= 10) || ((major == 9) && (minor >= 5)))
               {
                  g_flags |= AF_DB_SUPPORTS_MERGE;
               }
            }
         }
         DBFreeResult(hResult);
      }
   }
   else if (g_dbSyntax == DB_SYNTAX_TSDB)
   {
      // TimeScaleDB requires PostgreSQL 9.6.3+ so merge is always supported
      g_flags |= AF_DB_SUPPORTS_MERGE;

      DB_RESULT hResult = DBSelect(hdbBootstrap, _T("SELECT extversion FROM pg_extension WHERE extname='timescaledb'"));
      if (hResult != nullptr)
      {
         if (DBGetNumRows(hResult) > 0)
         {
            char version[256];
            DBGetFieldA(hResult, 0, 0, version, 256);
            int major, minor;
            if (sscanf(version, "%d.%d.", &major, &minor) == 2)
            {
               nxlog_debug_tag(_T("db"), 1, _T("Detected TimescaleDB version %d.%d"), major, minor);
               if ((major < 2) || ((major == 2) && (minor < 10)))
               {
                  nxlog_write_tag(NXLOG_ERROR, _T("db"),
                     _T("TimescaleDB %d.%d detected; minimum supported version is 2.10"), major, minor);
                  DBFreeResult(hResult);
                  DBDisconnect(hdbBootstrap);
                  return false;
               }
            }
         }
         DBFreeResult(hResult);
      }
   }
	else if (g_dbSyntax == DB_SYNTAX_SQLITE)
	{
      // Disable startup database cache for SQLite
      g_flags &= ~AF_CACHE_DB_ON_STARTUP;
	}

	int baseSize = ConfigReadIntEx(hdbBootstrap, _T("DBConnectionPool.BaseSize"), 10);
	int maxSize = ConfigReadIntEx(hdbBootstrap, _T("DBConnectionPool.MaxSize"), 30);
	int cooldownTime = ConfigReadIntEx(hdbBootstrap, _T("DBConnectionPool.CooldownTime"), 300);
	int ttl = ConfigReadIntEx(hdbBootstrap, _T("DBConnectionPool.MaxLifetime"), 14400);

   DBDisconnect(hdbBootstrap);

	if (!DBConnectionPoolStartup(g_dbDriver, g_szDbServer, g_szDbName, g_szDbLogin, g_szDbPassword, g_szDbSchema, baseSize, maxSize, cooldownTime, ttl))
	{
      nxlog_write_tag(NXLOG_ERROR, _T("db"), _T("Failed to initialize database connection pool"));
	   return false;
	}

   uint32_t lrt = ConfigReadULong(_T("LongRunningQueryThreshold"), 0);
   if (lrt != 0)
   {
      DBSetLongRunningThreshold(lrt);
      nxlog_write_tag(NXLOG_INFO, _T("db"), _T("Long running query threshold set at %u milliseconds"), lrt);
   }

   MetaDataPreLoad();

   // Read server ID
   TCHAR buffer[256];
   MetaDataReadStr(_T("ServerID"), buffer, 256, _T(""));
   Trim(buffer);
   if (buffer[0] == 0)
   {
      // Generate new ID. The server ID is also the cluster identity, so two
      // nodes bootstrapping the same empty database must end up with one
      // value: insert only if absent (primary key on var_name makes the
      // first writer win) and then re-read what the database holds.
      uint64_t serverId = ((UINT64)time(nullptr) << 31) | (UINT64)((UINT32)rand() & 0x7FFFFFFF);
      _sntprintf(buffer, 256, UINT64X_FMT(_T("016")), serverId);
      DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
      DB_STATEMENT hStmt = DBPrepare(hdb, _T("INSERT INTO metadata (var_name,var_value) VALUES ('ServerID',?)"));
      if (hStmt != nullptr)
      {
         DBBind(hStmt, 1, DB_SQLTYPE_VARCHAR, buffer, DB_BIND_STATIC);
         DBExecute(hStmt);   // failure means another server inserted first
         DBFreeStatement(hStmt);
      }
      DBConnectionPoolReleaseConnection(hdb);
      MetaDataReadStrFromDatabase(_T("ServerID"), buffer, 256, _T(""));
      Trim(buffer);
      if (buffer[0] == 0)
      {
         nxlog_write_tag(NXLOG_ERROR, DEBUG_TAG_STARTUP, _T("Cannot store server ID in database"));
         return false;
      }
      if (_tcstoull(buffer, nullptr, 16) != serverId)
         nxlog_write_tag(NXLOG_INFO, DEBUG_TAG_STARTUP, _T("Server ID was initialized concurrently by another server; using the stored value"));
   }
   g_serverId = _tcstoull(buffer, nullptr, 16);
   nxlog_write_tag(NXLOG_INFO, DEBUG_TAG_STARTUP, _T("Server ID ") UINT64X_FMT(_T("016")), g_serverId);

   // Read cluster configuration (affects database lock semantics)
   if (!HAReadConfiguration())
      return false;

   // Agent connection used to check if peer node holds database lock requires cryptography
   if (!InitCryptoLib(ConfigReadULong(_T("Server.AllowedCiphers"), 0x7F)))
   {
      nxlog_write_tag(NXLOG_ERROR, DEBUG_TAG_STARTUP, _T("Failed to initialize cryptography module"));
      return false;
   }

   // Initialize locks
retry_db_lock:
   InetAddress addr;
   if (!LockDatabase(&addr, buffer))
   {
      if (addr.isValidUnicast())     // Database already locked by another server instance
      {
         // Check for lock from crashed/terminated local process
         if (IsLocalIPAddress(addr))
         {
            uint32_t pid = ConfigReadULong(_T("DBLockPID"), 0);
				if (!IsNetxmsdProcess(pid) || (pid == GetCurrentProcessId()))
				{
					UnlockDatabase();
               nxlog_write_tag(NXLOG_INFO, _T("db.lock"), _T("Stalled database lock removed"));
					goto retry_db_lock;
				}
			}
			else if (g_peerNodeAddrList.hasAddress(addr))
			{
			   if (!PeerNodeIsRunning(addr))
			   {
               UnlockDatabase();
               nxlog_write_tag(NXLOG_INFO, _T("db.lock"), _T("Stalled database lock removed"));
               goto retry_db_lock;
			   }
			}
			nxlog_write_tag(NXLOG_ERROR, _T("db.lock"), _T("Database is already locked by another NetXMS server instance (IP address: %s, machine info: %s)"), addr.toString().cstr(), buffer);
		}
      else if (!_tcsncmp(buffer, _T("NXDBMGR"), 7))
      {
         nxlog_write_tag(NXLOG_ERROR, _T("db.lock"), _T("Database is already locked by database manager"));
      }
      else if (!wcscmp(buffer, L"CLUSTER"))
      {
         nxlog_write_tag(NXLOG_ERROR, _T("db.lock"), _T("Database is locked by a NetXMS HA cluster and this server is not configured as a cluster member"));
      }
		else
      {
         nxlog_write_tag(NXLOG_ERROR, _T("db.lock"), _T("Cannot lock database"));
      }
		return false;
	}
	g_flags |= AF_DB_LOCKED;
   nxlog_debug_tag(_T("db.lock"), 1, _T("Database lock set"));

   // Load global configuration parameters
   ConfigPreLoad();
   LoadGlobalConfig();
   CASReadSettings();
   nxlog_debug_tag(DEBUG_TAG_STARTUP, 1, _T("Global configuration loaded"));

   // Setup thread pool resize parameters
   ThreadPoolSetResizeParameters(
            ConfigReadInt(_T("ThreadPool.Global.Responsiveness"), 12),
            ConfigReadInt(_T("ThreadPool.Global.WaitTimeHighWatermark"), 100),
            ConfigReadInt(_T("ThreadPool.Global.WaitTimeLowWatermark"), 50));

   // Check data directory
   if (!CheckDataDirectory())
      return false;

   // Initialize cryptography
   if (!InitCryptography())
   {
      nxlog_write_tag(NXLOG_ERROR, DEBUG_TAG_STARTUP, _T("Failed to initialize cryptography module"));
      return false;
   }

   // Initialize certificate store and CA
   InitCertificates();

   // Call custom initialization code
#ifdef CUSTOM_INIT_CODE
   if (!ServerCustomInit())
      return false;
#endif

   if (!InitWebAPI())
      return false;

   // Create thread pools
   nxlog_debug_tag(DEBUG_TAG_STARTUP, 2, _T("Creating thread pools"));
   g_mainThreadPool = ThreadPoolCreate(_T("MAIN"),
         ConfigReadInt(_T("ThreadPool.Main.BaseSize"), 8),
         ConfigReadInt(_T("ThreadPool.Main.MaxSize"), 256));
   g_agentConnectionThreadPool = ThreadPoolCreate(_T("AGENT"),
         ConfigReadInt(_T("ThreadPool.Agent.BaseSize"), 32),
         ConfigReadInt(_T("ThreadPool.Agent.MaxSize"), 256));
   g_pollerThreadPool = ThreadPoolCreate( _T("POLLERS"),
         ConfigReadInt(_T("ThreadPool.Poller.BaseSize"), 10),
         ConfigReadInt(_T("ThreadPool.Poller.MaxSize"), 250),
         256 * 1024);
   g_fileTransferThreadPool = ThreadPoolCreate( _T("FILE-TRANSFER"),
         ConfigReadInt(_T("ThreadPool.FileTransfer.BaseSize"), 2),
         ConfigReadInt(_T("ThreadPool.FileTransfer.MaxSize"), 16));

   // Setup unique identifiers table
   if (!InitIdTable())
      return false;
   nxlog_debug_tag(DEBUG_TAG_STARTUP, 2, _T("ID table created"));

   InitCountryList();
   InitCurrencyList();
   LoadOUIDatabase();
   LoadWellKnownPortList();
   LoadRetentionPolicies();

   // Load and compile scripts
   LoadScripts();

   // Load MIB tree for SNMP display hint support
   LoadMIBTree();

   // Initialize persistent storage
   PersistentStorageInit();

   // Initialize watchdog
   WatchdogInit();

   // Load modules
   if (!LoadNetXMSModules())
      return false;   // Mandatory module not loaded
   InitializeDeviceBackupInterface();
   InitDataExport();
   InitializeCloudConnectors();
   InitializeTrafficConnectors();

   nxlog_write_tag(NXLOG_INFO, DEBUG_TAG_STARTUP, _T("Passive initialization completed in %d milliseconds"), static_cast<int>(GetCurrentTimeMs() - initStartTime));

   // In cluster mode park here as standby; activation (phase 2 of startup)
   // is executed by the cluster controller when this node wins the lease.
   // Client and web API listeners are started before parking so a standby
   // node answers with an explicit redirect instead of a connection timeout
   // (per-request gating: ClientSession::processRequest and RouteRequest).
   if (HAIsClusterMode())
   {
      // Warm standby state: load alarms and objects - exactly the two entity
      // types the change journal covers, so the journal applier keeps them
      // current while this node stands by and activation skips the load cost.
      // Everything else (users, categories, geo areas, SSH keys, ...) loads
      // at activation and is therefore always fresh; what was already loaded
      // above (configuration, scripts, persistent storage, ...) is reloaded
      // at activation (see ActivationThread in ha.cpp). The journal head is
      // captured before the load starts: changes committed during the load
      // are (re-)applied by the applier, which is idempotent.
      int64_t journalHead = HAJournalQueryHead();
      if (journalHead < 0)
      {
         nxlog_write_tag(NXLOG_ERROR, DEBUG_TAG_STARTUP, _T("Cannot read cluster change journal head"));
         return false;
      }
      if (!InitAlarmManager())
      {
         nxlog_write_tag(NXLOG_ERROR, DEBUG_TAG_STARTUP, _T("Unable to load alarms from database"));
         return false;
      }
      LoadNetworkDeviceDrivers();
      ObjectsInit();
      if (!LoadObjects())
         return false;
      nxlog_write_tag(NXLOG_INFO, DEBUG_TAG_STARTUP, _T("Warm standby state loaded (change journal watermark ") INT64_FMT _T(")"), journalHead);
      HAChannelSetupSync(HASyncApplyJournalBatch, journalHead);

      InitClientListeners();
      s_clientListenerThread = ThreadCreateEx(ClientListenerThread);
      StartWebAPIListener();
      if (!HAStartController())
         return false;
      nxlog_write_tag(NXLOG_INFO, DEBUG_TAG_STARTUP, _T("Server is running in cluster standby mode"));
      return true;
   }

   return ActivateServer();
}

/**
 * Activate server (phase 2 of startup): everything beyond passive bring-up.
 * Called at the end of Initialize() in standalone mode, or from the cluster
 * controller's activation thread when this node wins the lease.
 */
bool ActivateServer()
{
   int64_t activationStartTime = GetCurrentTimeMs();
   s_activationStarted = true;

   // Start database "lazy" write threads
   StartDBWriter();

   InitAIAssistant();

   // Load users and authentication methods
   LoadTwoFactorAuthenticationMethods();
   InitUsers();
   if (!LoadUsers())
   {
      nxlog_write_tag(NXLOG_ERROR, DEBUG_TAG_STARTUP, _T("Unable to load users and user groups from database (probably database is corrupted)"));
      return false;
   }
   LoadAuthenticationTokens();
   nxlog_debug_tag(DEBUG_TAG_STARTUP, 2, _T("User accounts loaded"));

   // Initialize audit
   InitAuditLog();

   // Initialize event handling subsystem
   if (!InitEventSubsystem())
      return false;

   // Initialize alarms (in cluster mode the alarm list is loaded during
   // passive bring-up and kept current by the change journal applier)
   LoadAlarmCategories();
   if (!HAIsClusterMode() && !InitAlarmManager())
      return false;
   ActivateAlarmManager();

   // Initialize incidents
   if (!InitIncidentManager())
      return false;

   // Initialize objects infrastructure and load objects from database (in
   // cluster mode objects are loaded during passive bring-up and kept
   // current by the change journal applier)
   LoadGeoAreas();
   LoadObjectCategories();
   LoadSshKeys();
   if (!HAIsClusterMode())
   {
      LoadNetworkDeviceDrivers();
      ObjectsInit();
      if (!LoadObjects())
         return false;
   }
   ActivateObjectStore();
   nxlog_debug_tag(DEBUG_TAG_STARTUP, 1, _T("Objects loaded and initialized"));

   if (!HAIsClusterMode())   // in cluster mode client listeners are started during passive bring-up
      InitClientListeners();

   // Load observation point host records for traffic observer subsystem
   LoadObservationPointHosts();

   // Check if management node object presented in database
   CheckForMgmtNode();
   if (g_dwMgmtNode == 0)
   {
      nxlog_write_tag(NXLOG_ERROR, DEBUG_TAG_STARTUP, _T("NetXMS server cannot create node object for itself - probably because platform subagent cannot be loaded (check above error messages, if any)"));
      return false;
   }
   HAUpdateServerClusterObject();   // no-op outside cluster mode

   // Initialize and load event actions
   if (!LoadActions())
   {
      nxlog_write_tag(NXLOG_ERROR, DEBUG_TAG_STARTUP, _T("Unable to initialize actions"));
      return false;
   }

   // Initialize notification channels
   LoadNotificationChannelDrivers();
   LoadNotificationChannels();
   LoadChatBots();
   LoadEventForwarders();

   InitMappingTables();

   InitUserAgentNotifications();

   if (!LoadPhysicalLinks())
   {
      nxlog_write_tag(NXLOG_ERROR, DEBUG_TAG_STARTUP, _T("Unable to load physical links"));
      return false;
   }

   // Initialize data collection subsystem
   LoadPerfDataStorageDrivers();
   LoadWebServiceDefinitions();
   LoadNetconfQueryDefinitions();
   // BACnet client listens on standard port if possible to receive broadcast I-Am messages
   uint16_t bacnetListenPort = static_cast<uint16_t>(ConfigReadULong(L"BACnet.ListenPort", BACNET_DEFAULT_PORT));
   if ((bacnetListenPort == 0) || !g_bacnetClient.start(InetAddress(), bacnetListenPort))
   {
      if (bacnetListenPort != 0)
         nxlog_write_tag(NXLOG_WARNING, DEBUG_TAG_STARTUP, L"Cannot open UDP port %u for BACnet/IP, broadcast I-Am messages will not be received", bacnetListenPort);
      if (!g_bacnetClient.start())
         nxlog_write_tag(NXLOG_WARNING, DEBUG_TAG_STARTUP, L"Cannot start BACnet/IP client, communication with BACnet devices will not be possible");
   }
   InitDataCollector();
   if ((g_dbSyntax == DB_SYNTAX_TSDB) && (g_flags & AF_SINGLE_TABLE_PERF_DATA))
      InitStorageClassMigration();
   LoadAssetManagementSchema();

   LoadObjectQueries();

   int importMode = ConfigReadInt(_T("Server.ImportConfigurationOnStartup"), 1);
   if (importMode > 0)
      ImportLocalConfiguration(importMode == 2);

   // Create syncer thread pool
   int maxSize = ConfigReadInt(_T("ThreadPool.Syncer.MaxSize"), 1);
   if (maxSize > 1)
   {
      if (g_dbSyntax != DB_SYNTAX_MYSQL)
         g_syncerThreadPool = ThreadPoolCreate(_T("SYNCER"), ConfigReadInt(_T("ThreadPool.Syncer.BaseSize"), 1), maxSize);
      else
         nxlog_write_tag(NXLOG_WARNING, DEBUG_TAG_STARTUP, _T("Parallel syncer is not supported on MySQL/MariaDB"));
   }

   LoadTopologyExcludedSubnets();

   // Create network discovery thread pool
   g_discoveryThreadPool = ThreadPoolCreate(_T("DISCOVERY"), ConfigReadInt(_T("ThreadPool.Discovery.BaseSize"), 8), ConfigReadInt(_T("ThreadPool.Discovery.MaxSize"), 64));

   // Start threads
   ThreadCreate(DiscoveredAddressPoller);
   s_syncerThread = ThreadCreateEx(Syncer);

   Condition pollManagerInitialized(true);
   s_pollManagerThread = ThreadCreateEx(PollManager, &pollManagerInitialized);

   StartHouseKeeper();
   StartV5DataMigration();

   // Start event processor
   s_eventProcessorThread = StartEventProcessor();

   // Start SNMP agent and trap receiver
   LoadTrapMappings();
   if (ConfigReadBoolean(_T("SNMP.Traps.Enable"), true))
      StartSnmpTrapReceiver();
   StartSNMPAgent();

   StartSyslogServer();
   StartWindowsEventProcessing();
   StartOtelLogProcessing();

   // Start beacon host poller
   ThreadCreate(BeaconPoller);

   // Start inter-server communication listener
   if (ConfigReadBoolean(_T("EnableISCListener"), false))
      ThreadCreate(ISCListener);

   // Start reporting server connector
   if (ConfigReadBoolean(_T("ReportingServer.Enable"), false))
      ThreadCreate(ReportingServerConnector);

   // Start LDAP synchronization
   s_ldapSyncThread = ThreadCreateEx(LDAPSyncThread);

   // Wait for initialization of critical threads
   pollManagerInitialized.wait(INFINITE);
   nxlog_debug_tag(DEBUG_TAG_STARTUP, 2, _T("Poll manager initialized"));

   RegisterSchedulerTaskHandler(_T("Agent.DeployPackage"), ExecuteScheduledPackageDeployment, SYSTEM_ACCESS_MANAGE_PACKAGES);
   RegisterSchedulerTaskHandler(_T("Agent.ExecuteCommand"), ExecuteScheduledAgentCommand, SYSTEM_ACCESS_SCHEDULE_SCRIPT);
   RegisterSchedulerTaskHandler(L"DataCollection.Aggregation.HourlyRollup", HourlyDataAggregationRollup, 0);
   RegisterSchedulerTaskHandler(L"DataCollection.Aggregation.DailyRollup", DailyDataAggregationRollup, 0);
   RegisterSchedulerTaskHandler(_T("DataCollection.RemoveTemplate"), DataCollectionTarget::removeTemplate, 0);
   RegisterSchedulerTaskHandler(_T("Dummy"), DummyScheduledTaskExecutor, SYSTEM_ACCESS_USER_SCHEDULED_TASKS);
   RegisterSchedulerTaskHandler(_T("Execute.Action"), ExecuteScheduledAction, 0);   // No access right because it is used only by event processing policy for delayed actions
   RegisterSchedulerTaskHandler(_T("Execute.Script"), ExecuteScheduledScript, SYSTEM_ACCESS_SCHEDULE_SCRIPT);
   RegisterSchedulerTaskHandler(_T("Maintenance.Enter"), MaintenanceModeEnter, SYSTEM_ACCESS_SCHEDULE_MAINTENANCE);
   RegisterSchedulerTaskHandler(_T("Maintenance.Leave"), MaintenanceModeLeave, SYSTEM_ACCESS_SCHEDULE_MAINTENANCE);
   RegisterSchedulerTaskHandler(_T("Objects.ExpandCommentMacros"), ExpandCommentMacrosTask, 0);     // No access right because it will be used only by server
   RegisterSchedulerTaskHandler(_T("System.CheckUserAuthTokens"), CheckUserAuthenticationTokens, 0); //No access right because it will be used only by server
   RegisterSchedulerTaskHandler(_T("Upload.File"), ScheduledFileUpload, SYSTEM_ACCESS_SCHEDULE_FILE_UPLOAD);
   RegisterSchedulerTaskHandler(ALARM_SUMMARY_EMAIL_TASK_ID, SendAlarmSummaryEmail, 0); //No access right because it will be used only by server
   RegisterSchedulerTaskHandler(DCT_RESET_POLL_TIMERS_TASK_ID, ResetObjectPollTimers, 0); //No access right because it will be used only by server
   RegisterSchedulerTaskHandler(EXECUTE_REPORT_TASK_ID, ExecuteReport, SYSTEM_ACCESS_REPORTING_SERVER);
   RegisterSchedulerTaskHandler(RELOAD_CRLS_TASK_ID, ReloadCRLs, 0); //No access right because it will be used only by server
   RegisterSchedulerTaskHandler(RENEW_AGENT_CERTIFICATES_TASK_ID, RenewAgentCertificates, 0); //No access right because it will be used only by server
   RegisterSchedulerTaskHandler(UNBOUND_TUNNEL_PROCESSOR_TASK_ID, ProcessUnboundTunnels, 0); //No access right because it will be used only by server
   RegisterSchedulerTaskHandler(INCIDENT_CREATE_TASK_ID, CreateIncidentFromAlarmTask, 0); //No access right because it will be used only by server
   RegisterSchedulerTaskHandler(L"Traffic.ConfigSync", SyncTrafficObserverConfig, SYSTEM_ACCESS_USER_SCHEDULED_TASKS);
   RegisterSchedulerTaskHandler(L"System.KPIEngineCycle", KpiEngineCycleTask, 0);   // No access right because it will be used only by server
   RegisterSchedulerTaskHandler(L"System.KPISnapshotFreeze", KpiSnapshotFreezeTask, 0);   // No access right because it will be used only by server
   InitializeTaskScheduler();

   // Schedule unbound agent tunnel processing and automatic agent certificate renewal
   AddUniqueRecurrentScheduledTask(UNBOUND_TUNNEL_PROCESSOR_TASK_ID, _T("*/5 * * * *"), _T(""), nullptr, 0, 0, SYSTEM_ACCESS_FULL, _T("Process unbound agent tunnels"), nullptr, true);
   AddUniqueRecurrentScheduledTask(RENEW_AGENT_CERTIFICATES_TASK_ID, _T("0 12 * * *"), _T(""), nullptr, 0, 0, SYSTEM_ACCESS_FULL, _T("Renew agent certificates"), nullptr, true);

   // Record KPI definition sets known to this server version
   RegisterDefinitionSets();

   // KPI engine cycle (facilities without selected computation provider are skipped)
   AddUniqueRecurrentScheduledTask(L"System.KPIEngineCycle", L"15 * * * *", L"", nullptr, 0, 0, SYSTEM_ACCESS_FULL, L"KPI engine cycle", nullptr, true);

   // Automatic freeze of annual KPI snapshots for reporting years with all days settled
   AddUniqueRecurrentScheduledTask(L"System.KPISnapshotFreeze", L"45 * * * *", L"", nullptr, 0, 0, SYSTEM_ACCESS_FULL, L"Freeze annual KPI snapshots", nullptr, true);

   // Initialize anomaly detection subsystem
   RegisterSchedulerTaskHandler(L"System.RegenerateAnomalyProfiles", RegenerateAnomalyProfiles, 0);
   AddUniqueRecurrentScheduledTask(L"System.RegenerateAnomalyProfiles", L"0 12 * * *", L"", nullptr, 0, 0, SYSTEM_ACCESS_FULL, L"Regenerate DCI anomaly profiles", nullptr, true);

   // DCI data aggregation rollups (handlers exit immediately while master switch is disabled)
   AddUniqueRecurrentScheduledTask(L"DataCollection.Aggregation.HourlyRollup", L"5 * * * *", L"", nullptr, 0, 0, SYSTEM_ACCESS_FULL, L"DCI hourly data aggregation rollup", nullptr, true);
   AddUniqueRecurrentScheduledTask(L"DataCollection.Aggregation.DailyRollup", L"30 0 * * *", L"", nullptr, 0, 0, SYSTEM_ACCESS_FULL, L"DCI daily data aggregation rollup", nullptr, true);
   ReconcileTSDBAggregation();
   ReconcileNonTSDBAggregation();

   // Send summary emails
   if (ConfigReadBoolean(_T("Alarms.SummaryEmail.Enable"), false))
      EnableAlarmSummaryEmails();
   else
      DeleteScheduledTaskByHandlerId(ALARM_SUMMARY_EMAIL_TASK_ID);

   // Schedule automatic CRL reload
   AddUniqueRecurrentScheduledTask(RELOAD_CRLS_TASK_ID, _T("0 */4 * * *"), _T(""), nullptr, 0, 0, SYSTEM_ACCESS_FULL, _T("Reload certificate revocation lists"), nullptr, true);

   // Schedule automatic comments macros expansion
   AddUniqueRecurrentScheduledTask(_T("Objects.ExpandCommentMacros"), _T("0 */4 * * *"), _T(""), nullptr, 0, 0, SYSTEM_ACCESS_FULL, _T("Expand macros in object comments"), nullptr, true);

   // Schedule poll timers reset
   AddUniqueRecurrentScheduledTask(DCT_RESET_POLL_TIMERS_TASK_ID, _T("0 0 1 * *"), _T(""), nullptr, 0, 0, SYSTEM_ACCESS_FULL, _T(""), nullptr, true);

   // Schedule checks of user authentication tokens
   AddUniqueRecurrentScheduledTask(_T("System.CheckUserAuthTokens"), _T("0 * * * *"), _T(""), nullptr, 0, 0, SYSTEM_ACCESS_FULL, _T("Check for expired user authentication tokens"), nullptr, true);

   // Schedule configuration sync dispatcher for traffic observers (per-observer intervals are checked by the handler)
   if (IsComponentRegistered(L"TRAFFIC"))
      AddUniqueRecurrentScheduledTask(L"Traffic.ConfigSync", L"* * * * *", L"", nullptr, 0, 0, SYSTEM_ACCESS_FULL, L"Synchronize configuration to traffic analyzers", nullptr, true);

   // Start listeners (client listener runs since passive bring-up in cluster mode)
   s_tunnelListenerThread = ThreadCreateEx(TunnelListenerThread);
   if (s_clientListenerThread == INVALID_THREAD_HANDLE)
      s_clientListenerThread = ThreadCreateEx(ClientListenerThread);
   InitMobileDeviceListeners();
   s_mobileDeviceListenerThread = ThreadCreateEx(MobileDeviceListenerThread);

   // Start web server
   StartWebAPI();

   StartPackageDeploymentManager();

   // Validate scripts in script library
   ValidateScripts();

   // Call startup functions for the modules
   CALL_ALL_MODULES(pfServerStarted, ());

   // Update device configuration backup status in background
   ThreadPoolExecute(g_mainThreadPool, UpdateDeviceBackupStatus);

   ExecuteStartupScripts();
   CheckNodeCountRestrictions();

   // Internal stat collector should be started last when all queues
   // and thread pools already created
   s_statCollectorThread = ThreadCreateEx(ServerStatCollector);

   g_flags |= AF_SERVER_INITIALIZED;
   s_initCompletedCondition.set();
   PostSystemEvent(EVENT_SERVER_STARTED, GetServerEventSourceId());

   // Warn if background (online) database upgrades are still pending
   wchar_t pendingUpgrades[MAX_DB_STRING];
   MetaDataReadStr(L"PendingOnlineUpgrades", pendingUpgrades, MAX_DB_STRING, L"");
   Trim(pendingUpgrades);
   if (pendingUpgrades[0] != 0)
   {
      nxlog_write_tag(NXLOG_WARNING, DEBUG_TAG_STARTUP, L"Background database upgrade(s) pending - run \"nxdbmgr background-upgrade\" to complete");
      PostSystemEvent(EVENT_PENDING_DATABASE_UPGRADE, GetServerEventSourceId());
   }

   RegenerateMaintenanceModeEvents();
   nxlog_write_tag(NXLOG_INFO, DEBUG_TAG_STARTUP, _T("Server activation completed in %d milliseconds"), static_cast<int>(GetCurrentTimeMs() - activationStartTime));
   return true;
}

/**
 * Shutdown reason texts
 */
static const TCHAR *s_shutdownReasonText[] = { _T("due to unknown reason"), _T("from local console"), _T("from remote console"), _T("by signal"), _T("by service manager") };

/**
 * Server shutdown
 */
void NXCORE_EXPORTABLE Shutdown()
{
   // Resolve any in-flight cluster activation before choosing the shutdown
   // path: block a promotion that has not started yet and wait for one already
   // running to finish. This keeps the activation thread (which runs queries on
   // pooled DB connections) from racing the connection pool teardown below, and
   // ensures s_activationStarted reflects this node's final role so the correct
   // branch is taken.
   HAWaitForActivation();

   // Passive cluster standby: almost nothing is running - stop the cluster
   // controller and the few whitelisted passive threads and exit
   if (!s_activationStarted)
   {
      nxlog_write_tag(NXLOG_INFO, DEBUG_TAG_SHUTDOWN, _T("NetXMS Server stopped %s (standby mode)"), s_shutdownReasonText[static_cast<int>(s_shutdownReason)]);
      InterlockedOr64(&g_flags, AF_SHUTDOWN);
      InitiateProcessShutdown();
      ShutdownWebAPI();
      ThreadJoin(s_clientListenerThread);
      HAShutdownController();
      WatchdogShutdown();
      DBConnectionPoolShutdown();
      DBUnloadDriver(g_dbDriver);
      nxlog_debug_tag(DEBUG_TAG_SHUTDOWN, 1, _T("Server shutdown complete"));
      nxlog_close();
#ifndef _WIN32
      _tremove(g_szPIDFile);
#endif
#ifdef _WIN32
      if (!(g_flags & AF_DAEMON))
         ExitProcess(s_serverExitCode);
#else
      exit(s_serverExitCode);
#endif
   }

   // Notify clients
   NotifyClientSessions(NX_NOTIFY_SHUTDOWN, 0);

   nxlog_write_tag(NXLOG_INFO, DEBUG_TAG_SHUTDOWN, _T("NetXMS Server stopped %s"), s_shutdownReasonText[static_cast<int>(s_shutdownReason)]);
   InterlockedOr64(&g_flags, AF_SHUTDOWN);     // Set shutdown flag
   InitiateProcessShutdown();

   WakeupSyncerThread();

   NXSL_VM::stopAll();
   nxlog_debug_tag(DEBUG_TAG_SHUTDOWN, 2, _T("All NXSL VMs signalled to stop"));

   // Call shutdown functions for the modules
   // CALL_ALL_MODULES cannot be used here because it checks for shutdown flag
   for(int i = 0; i < g_moduleList.size(); i++)
   {
      if (g_moduleList.get(i)->pfShutdown != nullptr)
         g_moduleList.get(i)->pfShutdown();
   }

   ShutdownAIMessageManager();
   ShutdownWebAPI();

   ThreadJoin(s_statCollectorThread);

   StopPackageDeploymentManager();

   StopHouseKeeper();
   StopV5DataMigration();
   if ((g_dbSyntax == DB_SYNTAX_TSDB) && (g_flags & AF_SINGLE_TABLE_PERF_DATA))
      ShutdownStorageClassMigration();
   ShutdownTaskScheduler();

   StopSNMPAgent();
   StopSnmpTrapReceiver();

   // Stop DCI cache loading thread
   g_dciCacheLoaderQueue.setShutdownMode();

   StopObjectMaintenanceThreads();
   StopDataCollection();

   // Wait for critical threads
   ThreadJoin(s_pollManagerThread);
   ThreadJoin(s_syncerThread);
   // Synchronization in progress (on synchronization thread or started from server console) must complete
   // before user database is saved
   StopLDAPSynchronization();
   ThreadJoin(s_ldapSyncThread);

   nxlog_debug_tag(DEBUG_TAG_SHUTDOWN, 2, _T("Waiting for listener threads to stop"));
   ThreadJoin(s_tunnelListenerThread);
   ThreadJoin(s_clientListenerThread);
   ThreadJoin(s_mobileDeviceListenerThread);

   CloseAgentTunnels();
   StopSyslogServer();
   StopWindowsEventProcessing();
   StopOtelLogProcessing();

   nxlog_debug_tag(DEBUG_TAG_SHUTDOWN, 2, _T("Waiting for event processor to stop"));
   g_eventQueue.put(INVALID_POINTER_VALUE);
   ThreadJoin(s_eventProcessorThread);

   ThreadSleep(1);     // Give other threads a chance to terminate in a safe way
   nxlog_debug_tag(DEBUG_TAG_SHUTDOWN, 2, _T("All threads were notified, continue with shutdown"));

   g_bacnetClient.stop();

   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
   SaveObjects(hdb, INVALID_INDEX, true);
   nxlog_debug_tag(DEBUG_TAG_SHUTDOWN, 2, _T("All objects saved to database"));
   SaveUsers(hdb, INVALID_INDEX);
   nxlog_debug_tag(DEBUG_TAG_SHUTDOWN, 2, _T("All users saved to database"));
   UpdatePStorageDatabase(hdb, INVALID_INDEX);
   nxlog_debug_tag(DEBUG_TAG_SHUTDOWN, 2, _T("All persistent storage values saved"));
   DBConnectionPoolReleaseConnection(hdb);

	if (g_syncerThreadPool != nullptr)
	   ThreadPoolDestroy(g_syncerThreadPool);

   ThreadPoolDestroy(g_discoveryThreadPool);

   ShutdownAlarmManager();
   nxlog_debug_tag(DEBUG_TAG_SHUTDOWN, 1, _T("Alarm manager stopped"));

   StopDBWriter();
   nxlog_debug_tag(DEBUG_TAG_SHUTDOWN, 1, _T("Database writer stopped"));

   CleanupUsers();
   PersistentStorageDestroy();

   ShutdownPerfDataStorageDrivers();

   CleanupActions();
   ShutdownEventSubsystem();
   ShutdownIncidentManager();
   ShutdownChatBots();
   ShutdownNotificationChannels();
   ShutdownEventForwarders();
   nxlog_debug_tag(DEBUG_TAG_SHUTDOWN, 1, _T("Event processing stopped"));

   DisableAgentConnections();
   CleanupObjects();

   ThreadPoolDestroy(g_clientThreadPool);
   ThreadPoolDestroy(g_agentConnectionThreadPool);
   ThreadPoolDestroy(g_mainThreadPool);
   WatchdogShutdown();

   SaveCurrentFreeId();

   // All queues are drained and writers stopped - release the cluster lease
   // so the peer can promote immediately instead of waiting out the expiry
   HAShutdownController();

	// Remove database lock
	UnlockDatabase();

	DBConnectionPoolShutdown();
	DBUnloadDriver(g_dbDriver);
	nxlog_debug_tag(DEBUG_TAG_SHUTDOWN, 1, _T("Database driver unloaded"));

	nxlog_debug_tag(DEBUG_TAG_SHUTDOWN, 1, _T("Server shutdown complete"));
	nxlog_close();

   RSAFree(g_serverKey);
   CleanupServerCertificates();

	// Remove PID file
#ifndef _WIN32
	_tremove(g_szPIDFile);
#endif

	// Terminate process
#ifdef _WIN32
	if (!(g_flags & AF_DAEMON))
		ExitProcess(s_serverExitCode);
#else
	exit(s_serverExitCode);
#endif
}

/**
 * Fast server shutdown - normally called only by Windows service on system shutdown
 */
void NXCORE_EXPORTABLE FastShutdown(ShutdownReason reason)
{
   nxlog_write_tag(NXLOG_INFO, DEBUG_TAG_SHUTDOWN, _T("NetXMS Server stopped %s using fast shutdown procedure"), s_shutdownReasonText[static_cast<int>(s_shutdownReason)]);

   InterlockedOr64(&g_flags, AF_SHUTDOWN);     // Set shutdown flag
	InitiateProcessShutdown();

   NXSL_VM::stopAll();

   // A cluster node that never activated holds no state worth saving (and
   // its warm copy may differ from what the active node has written), and a
   // fenced node must not write at all
   HAWaitForActivation();
   if (HAIsFenced() || (HAIsClusterMode() && !s_activationStarted))
   {
      nxlog_debug_tag(DEBUG_TAG_SHUTDOWN, 1, _T("Server shutdown complete (passive cluster node, database state not modified)"));
      nxlog_close();
      return;
   }

   StopLDAPSynchronization();   // Synchronization in progress must complete before user database is saved

	DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
	SaveObjects(hdb, INVALID_INDEX, true);
	nxlog_debug_tag(DEBUG_TAG_SHUTDOWN, 2, _T("All objects saved to database"));
	SaveUsers(hdb, INVALID_INDEX);
	nxlog_debug_tag(DEBUG_TAG_SHUTDOWN, 2, _T("All users saved to database"));
   UpdatePStorageDatabase(hdb, INVALID_INDEX);
   nxlog_debug_tag(DEBUG_TAG_SHUTDOWN, 2, _T("All persistent storage values saved"));
	DBConnectionPoolReleaseConnection(hdb);

	// Remove database lock first, because we have a chance to lose DB connection
	UnlockDatabase();

	// Stop alarm database writer before general database writer
	ShutdownAlarmManager();

	// Stop database writers
	StopDBWriter();
	nxlog_debug_tag(DEBUG_TAG_SHUTDOWN, 1, _T("Database writer stopped"));

	nxlog_debug_tag(DEBUG_TAG_SHUTDOWN, 1, _T("Server shutdown complete"));
	nxlog_close();
}

/**
 * Signal handler for UNIX platforms
 */
#ifndef _WIN32

void SignalHandlerStub(int nSignal)
{
	// should be unused, but JIC...
	if (nSignal == SIGCHLD)
	{
		while (waitpid(-1, NULL, WNOHANG) > 0)
			;
	}
}

THREAD_RESULT NXCORE_EXPORTABLE THREAD_CALL SignalHandler(void *pArg)
{
	sigset_t signals;
	int nSignal;

	m_signalHandlerThread = pthread_self();

	// default for SIGCHLD: ignore
	signal(SIGCHLD, &SignalHandlerStub);

	sigemptyset(&signals);
	sigaddset(&signals, SIGTERM);
	sigaddset(&signals, SIGINT);
	sigaddset(&signals, SIGSEGV);
	sigaddset(&signals, SIGCHLD);
	sigaddset(&signals, SIGHUP);
	sigaddset(&signals, SIGUSR1);
	sigaddset(&signals, SIGUSR2);
#if !defined(__sun) && !defined(_AIX)
	sigaddset(&signals, SIGPIPE);
#endif

	sigprocmask(SIG_BLOCK, &signals, NULL);

	while(1)
	{
		if (sigwait(&signals, &nSignal) == 0)
		{
			switch(nSignal)
			{
				case SIGTERM:
				case SIGINT:
				   // avoid repeat Shutdown() call
				   if (!(g_flags & AF_SHUTDOWN))
				   {
				      if (s_shutdownReason == ShutdownReason::OTHER)
				         s_shutdownReason = ShutdownReason::BY_SIGNAL;
                  if (IsStandalone())
                  {
                     Shutdown(); // will never return
                  }
                  else
                  {
                     InitiateProcessShutdown();
                  }
				   }
				   break;
				case SIGSEGV:
					abort();
					break;
				case SIGCHLD:
					while (waitpid(-1, NULL, WNOHANG) > 0)
						;
					break;
				case SIGUSR1:
					if (g_flags & AF_SHUTDOWN)
						goto stop_handler;
					break;
				default:
					break;
			}
		}
		else
		{
			ThreadSleepMs(100);
		}
	}

stop_handler:
	sigprocmask(SIG_UNBLOCK, &signals, NULL);
	return THREAD_OK;
}

#endif

#if HAVE_LIBEDIT

/**
 * Get command line prompt
 */
static wchar_t *Prompt(EditLine *el)
{
   //static TCHAR prompt[] = _T("\1\x1b[33m\1netxmsd:\1\x1b[0m\1 ");
   static TCHAR prompt[] = _T("netxmsd: ");
   return prompt;
}

#endif

/**
 * Common main()
 */
THREAD_RESULT NXCORE_EXPORTABLE THREAD_CALL Main(void *pArg)
{
	nxlog_write_tag(NXLOG_INFO, DEBUG_TAG_STARTUP, _T("NetXMS Server started"));

	if (IsStandalone())
   {
      if (!(g_flags & AF_DEBUG_CONSOLE_DISABLED))
	   {
#if HAVE_LIBEDIT
         HistoryT *h = history_tinit();

         HistEventT ev;
         history_t(h, &ev, H_SETSIZE, 100);  // Remember 100 events
         history_t(h, &ev, H_LOAD, ".netxmsd_history");

         EditLine *el = el_init("netxmsd", stdin, stdout, stderr);
         el_tset(el, EL_PROMPT, Prompt);
         el_tset(el, EL_EDITOR, "emacs");
         el_tset(el, EL_HIST, history_t, h);
         el_tset(el, EL_BIND, _T("^K"), _T("ed-kill-line"), nullptr);
         el_tset(el, EL_BIND, _T("^L"), _T("ed-clear-screen"), nullptr);
         el_source(el, nullptr);
#endif

		   WriteToTerminal(L"\nNetXMS Server V" NETXMS_VERSION_STRING L" Build " NETXMS_BUILD_TAG L" Ready\n"
				             L"Enter \"\x1b[1mhelp\x1b[0m\" for command list or \"\x1b[1mdown\x1b[0m\" for server shutdown\n"
				             L"System Console\n\n");

		   wchar_t command[256];
         LocalTerminalConsole ctx;
		   while(true)
		   {
#if HAVE_LIBEDIT
            int numchars;
            const wchar_t *line = el_tgets(el, &numchars);
            if ((line == nullptr) || (numchars == 0))
               break;

            wcslcpy(command, line, 256);
#else
			   WriteToTerminal(L"\x1b[33mnetxmsd:\x1b[0m ");
			   fflush(stdout);
			   if (_fgetts(command, 255, stdin) == nullptr)
				   break;   // Error reading stdin
#endif

			   Trim(command);
            if (command[0] == '!')
            {
#if HAVE_LIBEDIT
               HistEventT p;
               int rc;
               if (command[1] == '!')
               {
                  rc = history_t(h, &p, H_CURR);
               }
               else
               {
                  int n = _tcstol(&command[1], nullptr, 10);
                  if (n < 0)
                  {
                     n = -n;
                     while(n-- > 0)
                     {
                        rc = history_t(h, &p, H_NEXT);
                     }
                  }
                  else if (n > 0)
                  {
                     rc = history_t(h, &p, H_LAST);
                     while((--n > 0) && (rc >= 0))
                     {
                        rc = history_t(h, &p, H_PREV);
                     }
                  }
                  else
                  {
                     rc = -1;
                  }
                  HistEventT tmp;
                  history_t(h, &tmp, H_FIRST);
               }
               if (rc >= 0)
               {
                  line = p.str;
                  _tcslcpy(command, p.str, 256);
                  Trim(command);
                  WriteToTerminal(line);
               }
               else
               {
                  command[0] = 0;
               }
#else
               command[0] = 0;
#endif
            }
			   if (command[0] != 0)
			   {
#if HAVE_LIBEDIT
               history_t(h, &ev, H_ENTER, line);
#endif
               if (ProcessConsoleCommand(command, &ctx) == CMD_EXIT_SHUTDOWN)
                  break;
			   }
			   else
			   {
#if !HAVE_LIBEDIT
			      WriteToTerminal(L"\n");
#endif
			   }
		   }

#if HAVE_LIBEDIT
		   el_reset(el);
         el_end(el);
         history_t(h, &ev, H_SAVE, ".netxmsd_history");
         history_tend(h);
#endif

   		if (!(g_flags & AF_SHUTDOWN))
   		{
   		   s_shutdownReason = ShutdownReason::FROM_LOCAL_CONSOLE;
            Shutdown();
   		}
      }
      else
      {
         // standalone with debug console disabled
#ifdef _WIN32
         _tprintf(_T("Server running. Press ESC to shutdown.\n"));
         while(1)
         {
            if (_getch() == 27)
               break;
         }
         _tprintf(_T("Server shutting down...\n"));
         Shutdown();
#else
         WriteToTerminal(_T("Server running. Press Ctrl+C to shutdown.\n"));
         // Shutdown will be called from signal handler
         SleepAndCheckForShutdown(INFINITE);
#endif
      }
	}
	else
	{
      SleepAndCheckForShutdown(INFINITE);
		// On Win32, Shutdown() will be called by service control handler
#ifndef _WIN32
		Shutdown();
#endif
	}
	return THREAD_OK;
}

/**
 * Initiate server shutdown
 */
void NXCORE_EXPORTABLE InitiateShutdown(ShutdownReason reason)
{
   s_shutdownReason = reason;
#ifdef _WIN32
	Shutdown();
#else
	if (IsStandalone())
	{
		Shutdown();
	}
	else
	{
		pthread_kill(m_signalHandlerThread, SIGTERM);
	}
#endif
}
