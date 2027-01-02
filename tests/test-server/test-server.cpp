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
** File: test-server.cpp
**
** Test launcher for server core code that needs an initialized server. It takes the
** place of netxmsd: prepares a SQLite database with test data in a scratch work
** directory, runs the regular server initialization, executes the tests inside the
** running server, and shuts the server down. Database on a database server can be
** used instead of SQLite database: it has to be empty, test launcher initializes it
** and leaves it initialized.
**
** Options:
**    -d <file>    use external database: file with database connection parameters as in
**                 server configuration file (DBDriver, DBServer, DBName, DBLogin, DBPassword)
**    -D <level>   server debug level (written to the log file in the work directory)
**    -k           keep the work directory after a successful run
**    -s           store collected data in single table instead of table per object
**    -t <type>    database type for initialization as accepted by "nxdbmgr init"; required
**                 for PostgreSQL (pgsql or tsdb) and ODBC drivers, otherwise deduced from
**                 driver name
**
**/

#include <nms_common.h>
#include <nms_util.h>
#include <nxcpapi.h>
#include <nxproc.h>
#include <tls_conn.h>
#include <nms_core.h>
#include <testtools.h>

#ifndef _WIN32
#include <unistd.h>
#endif

void TestAlarmDbWriter();
void TestAuthenticationTokens();
void TestNetworkLossCorrelation();
void TestAccessPointDuplicates();
void TestNodeFirmware();
void TestCustomAttributes();
void TestDCIAggregation();
void TestDCISource();
void TestDCIStatus();
void TestDCIThresholds();
void TestDelegateObjects();
void TestDeviceBackupUnregistration();
void TestEPPFilterScriptFailure();
void TestForwardEventAction();
void TestNXSLAccess();
void TestNXSLAudit();
void TestNXSLCreateDCI();
void TestNXSLHttp();
void TestNXSLParents();
void TestNodeIPChange();
void TestKpiBindingResolution();
void TestKpiMeterBinding();
void TestKpiFacilityDeclarations();
void TestKpiProxyDeclarations();
void TestKpiGapMap();
void TestKpiDailyRecords();
void TestKpiEngine();
void TestKpiProviderDeclarations();
void TestKpiEngineShutdown();
void TestKpiLedgerStore();
void TestKpiSnapshots();
void TestKpiCatalog();
void TestKpiConsoleAttribution();
void TestKpiModelParameterConsole();
void TestKpiConfigurationRequests();
void TestLldpManagementAddress();
void TestObjectHierarchy();
void TestObjectSave();
void TestOldValues();
void TestPackageDeploymentLog();
void TestRecommission();
void TestFileDeliveryPolicy();
void TestRetentionPolicies();
void TestSampleAttributes();
void TestLogFilterMacAddress();
void TestMobileDeviceTokens();
void TestSnmpTrapForwarderUptime();
void TestSnmpTrapReceiver();
void TestSshKeys();
void TestBusinessServiceCheckFailureReason();
void TestSubnetBinding();
void TestThresholdReload();
void TestThresholdSuspension();
void TestUserGroups();
void TestWebApiCaching(uint16_t port);
void TestWebApiOpenApiSpecification(uint16_t port);
void TestWebSocketConnect(uint16_t port);
void CheckWebSocketShutdown();
void TestWellKnownPorts();

/**
 * Port for web API listener
 */
#define WEBAPI_PORT  14708

/**
 * Scratch work directory holding the configuration file, database, data directory and log
 */
static TCHAR s_workDir[MAX_PATH];
static bool s_keepWorkDir = false;

/**
 * File with database connection parameters of external database (nullptr to use SQLite database in work directory),
 * database type for initialization (nullptr to deduce it from driver name), and storage of collected data in single table
 */
static const char *s_dbConfigFile = nullptr;
static const char *s_dbType = nullptr;
static bool s_singleTablePerfData = false;

/**
 * Set once all tests have passed and the server is being shut down
 */
static bool s_serverStopping = false;

/**
 * Run database manager against the test database. Output is suppressed; a non-zero exit code is a failure.
 */
static bool RunDatabaseManager(const TCHAR *configFile, const TCHAR *arguments)
{
   TCHAR binDir[MAX_PATH];
   GetNetXMSDirectory(nxDirBin, binDir);

   StringBuffer command;
   command.append(_T('"'));
   command.append(binDir);
   command.append(FS_PATH_SEPARATOR _T("nxdbmgr\" -c \""));
   command.append(configFile);
   command.append(_T("\" -q "));
   command.append(arguments);

   ProcessExecutor executor(command, false);
   if (!executor.execute())
   {
      WriteToTerminalEx(_T("Cannot execute \"%s\"\n"), command.cstr());
      return false;
   }
   executor.waitForCompletion(INFINITE);
   if (executor.getExitCode() != 0)
   {
      WriteToTerminalEx(_T("Command \"%s\" failed with exit code %u\n"), command.cstr(), executor.getExitCode());
      return false;
   }
   return true;
}

/**
 * Write server configuration file. Listeners are bound to loopback only, the local
 * administration interface is disabled, the web API is moved away from the default port, and everything the server writes
 * stays inside the work directory.
 */
static bool WriteConfigFile(const TCHAR *configFile)
{
   StringBuffer content;
   if (s_dbConfigFile != nullptr)
   {
      WCHAR dbConfigFileName[MAX_PATH];
      utf8_to_wchar(s_dbConfigFile, -1, dbConfigFileName, MAX_PATH);
      char *dbConfig = LoadFileAsUTF8String(dbConfigFileName);
      if (dbConfig == nullptr)
      {
         WriteToTerminalEx(_T("Cannot read database configuration file \"%hs\"\n"), s_dbConfigFile);
         return false;
      }
      content.appendUtf8String(dbConfig);
      content.append(_T("\n"));
      MemFree(dbConfig);
   }
   else
   {
      content.append(_T("DBDriver = sqlite\n"));
      content.append(_T("DBName = "));
      content.append(s_workDir);
      content.append(FS_PATH_SEPARATOR _T("netxms.db\n"));

      // SQLite driver ignores password, so password command can be set without affecting database connection
      content.append(_T("DBPassword = static-password\n"));
#ifdef _WIN32
      content.append(_T("DBPasswordCommand = echo warning 1>&2 & echo.\n"));
#else
      content.append(_T("DBPasswordCommand = echo warning >&2; echo\n"));
#endif
   }
   content.append(_T("DataDirectory = "));
   content.append(s_workDir);
   content.append(FS_PATH_SEPARATOR _T("data\n"));
   content.append(_T("LogFile = "));
   content.append(s_workDir);
   content.append(FS_PATH_SEPARATOR _T("netxmsd.log\n"));
   content.append(_T("ListenAddress = 127.0.0.1\n"));
   content.append(_T("LocalAdminInterface = no\n"));
   content.append(_T("DBCacheConfigurationTables = no\n"));
   content.append(_T("Module = devbackup.nxm\n"));
   content.append(_T("Module = kpidirect.nxm\n"));
   content.append(_T("\n[WEBAPI]\n"));
   content.append(_T("Address = loopback\n"));
   content.appendFormattedString(_T("Port = %d\n"), WEBAPI_PORT);

   char *utf8 = UTF8StringFromTString(content);
   SaveFileStatus status = SaveFile(configFile, utf8, strlen(utf8), false);
   MemFree(utf8);
   if (status != SaveFileStatus::SUCCESS)
   {
      WriteToTerminalEx(_T("Cannot write configuration file \"%s\"\n"), configFile);
      return false;
   }
   return true;
}

/**
 * Create and populate test database. Remaining network listeners are moved away from the
 * default ports so that the launcher can run next to a regular server. Long synchronization
 * interval keeps object syncer from saving objects at the same time as tests that save them
 * directly. SNMP traps from unknown sources are logged so that tests can find them.
 */
static bool PrepareDatabase(const TCHAR *configFile)
{
   static const TCHAR *settings[] =
   {
      _T("set Client.ListenerPort 14701"),
      _T("set AgentTunnels.ListenPort 14703"),
      _T("set Objects.SyncInterval 3600"),
      _T("set SNMP.Traps.ListenerPort 14762"),
      _T("set SNMP.Traps.LogAll 1"),
      nullptr
   };

   StringBuffer initCommand(_T("init"));
   if (s_dbType != nullptr)
   {
      initCommand.append(_T(' '));
      initCommand.appendUtf8String(s_dbType);
   }
   if (!RunDatabaseManager(configFile, initCommand))
      return false;

   for(int i = 0; settings[i] != nullptr; i++)
   {
      if (!RunDatabaseManager(configFile, settings[i]))
         return false;
   }

   if (s_singleTablePerfData)
   {
      // There is no option of database manager for that, single table mode is selected by record in metadata
      TCHAR batchFile[MAX_PATH];
      _sntprintf(batchFile, MAX_PATH, _T("%s") FS_PATH_SEPARATOR _T("single-table.sql"), s_workDir);
      static const char *batch = "UPDATE metadata SET var_value='1' WHERE var_name='SingleTablePerfData';\n";
      if (SaveFile(batchFile, batch, strlen(batch), false) != SaveFileStatus::SUCCESS)
      {
         WriteToTerminalEx(_T("Cannot write file \"%s\"\n"), batchFile);
         return false;
      }
      StringBuffer batchCommand(_T("batch \""));
      batchCommand.append(batchFile);
      batchCommand.append(_T('"'));
      if (!RunDatabaseManager(configFile, batchCommand))
         return false;
   }
   return true;
}

/**
 * Test processing of database password command output. Configured command writes message to standard error and
 * blank line to standard output, which should be treated as empty output. Password itself is not accessible outside
 * of server core library, so result is checked by messages in server log.
 */
static void TestDatabasePasswordCommand()
{
   StartTest(L"Database password command: blank output is ignored");
   wchar_t logFile[MAX_PATH];
   nx_swprintf(logFile, MAX_PATH, L"%s" FS_PATH_SEPARATOR L"netxmsd.log", s_workDir);
   char *log = LoadFileAsUTF8String(logFile);
   AssertNotNull(log);
   bool emptyOutputReported = (strstr(log, "Database password command returned empty output") != nullptr);
   bool passwordReplaced = (strstr(log, "Database password successfully retrieved from command") != nullptr);
   MemFree(log);
   AssertTrue(emptyOutputReported);
   AssertFalse(passwordReplaced);
   EndTest();
}

/**
 * Get number of logged tunnel setup error events with given text in the message
 */
static int GetTunnelSetupErrorCount(const wchar_t *text = L"")
{
   wchar_t query[256];
   nx_swprintf(query, 256, L"SELECT count(*) FROM event_log WHERE event_code=%u AND event_message LIKE '%%%s%%'", EVENT_TUNNEL_SETUP_ERROR, text);
   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
   DB_RESULT hResult = DBSelect(hdb, query);
   AssertNotNull(hResult);
   int count = DBGetFieldLong(hResult, 0, 0);
   DBFreeResult(hResult);
   DBConnectionPoolReleaseConnection(hdb);
   return count;
}

/**
 * Wait until given number of tunnel setup error events is logged and check that there are no extra events
 */
static void CheckTunnelSetupErrorCount(int expectedCount)
{
   for(int i = 0; (i < 100) && (GetTunnelSetupErrorCount() < expectedCount); i++)
      ThreadSleepMs(100);
   ThreadSleepMs(500);
   AssertEquals(GetTunnelSetupErrorCount(), expectedCount);
}

/**
 * Send request on tunnel connection and read response
 */
static NXCPMessage *DoTunnelRequest(TLSConnection *connection, const NXCPMessage& request)
{
   NXCP_MESSAGE *rawRequest = request.serialize();
   ssize_t requestSize = static_cast<ssize_t>(ntohl(rawRequest->size));
   AssertEquals(connection->send(rawRequest, requestSize), requestSize);
   MemFree(rawRequest);

   Buffer<uint64_t, 4096> rawResponse(512);
   ssize_t responseSize = connection->recv(rawResponse.buffer(), 4096);
   AssertTrue(responseSize >= static_cast<ssize_t>(NXCP_HEADER_SIZE));
   NXCPMessage *response = NXCPMessage::deserialize(reinterpret_cast<NXCP_MESSAGE*>(rawResponse.buffer()));
   AssertNotNull(response);
   return response;
}

/**
 * Test events generated during tunnel setup
 */
static void TestTunnelSetup()
{
   uint16_t port = static_cast<uint16_t>(ConfigReadULong(L"AgentTunnels.ListenPort", 4703));
   int initialCount = GetTunnelSetupErrorCount();

   StartTest(L"Tunnel setup: agent without certificate gets unbound tunnel");
   {
      TLSConnection agent(L"test.tunnel");
      AssertTrue(agent.connect(InetAddress::LOOPBACK, port, true));

      NXCPMessage request(CMD_SETUP_AGENT_TUNNEL, 1, 4);
      request.setField(VID_SYS_NAME, L"tunnel-setup-test");
      request.setField(VID_SYS_DESCRIPTION, L"Test system");
      request.setField(VID_PLATFORM_NAME, L"test");
      request.setField(VID_HOSTNAME, L"tunnel-setup-test");
      request.setField(VID_AGENT_ID, uuid::generate());
      request.setField(VID_AGENT_VERSION, L"1.0");
      request.setField(VID_AGENT_BUILD_TAG, L"1.0-1");

      // Tunnel starts reading messages after connection setup is completed, so events possibly generated by it are already posted
      NXCPMessage *response = DoTunnelRequest(&agent, request);
      AssertEquals(response->getCode(), CMD_REQUEST_COMPLETED);
      AssertEquals(response->getFieldAsUInt32(VID_RCC), ERR_SUCCESS);
      AssertFalse(response->getFieldAsBoolean(VID_IS_ACTIVE));
      delete response;
   }
   EndTest();

   // Failed TLS handshake is an error. Its event is posted after any event from the first connection,
   // so when it is in the log, unwanted event would be there as well.
   StartTest(L"Tunnel setup: error event only for failed setup");
   TLSConnection invalidClient(L"test.tunnel");
   AssertTrue(invalidClient.connect(InetAddress::LOOPBACK, port, false));
   static const char garbage[] = "this is not a TLS client hello message";
   AssertEquals(invalidClient.send(garbage, sizeof(garbage)), static_cast<ssize_t>(sizeof(garbage)));
   CheckTunnelSetupErrorCount(initialCount + 1);
   EndTest();

   StartTest(L"Tunnel setup: error event for connection closed before setup");
   static const wchar_t closeMessage[] = L"Connection closed before tunnel setup was completed";
   int initialCloseCount = GetTunnelSetupErrorCount(closeMessage);
   {
      TLSConnection silentClient(L"test.tunnel");
      AssertTrue(silentClient.connect(InetAddress::LOOPBACK, port, true));

      // Response to keepalive means that TLS handshake is completed on server side and tunnel is waiting for setup request
      NXCPMessage *response = DoTunnelRequest(&silentClient, NXCPMessage(CMD_KEEPALIVE, 1, 4));
      AssertEquals(response->getCode(), CMD_KEEPALIVE);
      delete response;
      AssertEquals(GetTunnelSetupErrorCount(), initialCount + 1);
   }
   CheckTunnelSetupErrorCount(initialCount + 2);
   AssertEquals(GetTunnelSetupErrorCount(closeMessage), initialCloseCount + 1);
   EndTest();
}

/**
 * Get number of events with given code logged for given DCI
 */
static int GetDCIEventCount(uint32_t eventCode, uint32_t dciId)
{
   wchar_t query[256];
   nx_swprintf(query, 256, L"SELECT count(*) FROM event_log WHERE event_code=%u AND dci_id=%u", eventCode, dciId);
   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
   DB_RESULT hResult = DBSelect(hdb, query);
   AssertNotNull(hResult);
   int count = DBGetFieldLong(hResult, 0, 0);
   DBFreeResult(hResult);
   DBConnectionPoolReleaseConnection(hdb);
   return count;
}

/**
 * Check that threshold created from given definition generates activation event only when value changes.
 * Definition should describe a threshold that is active for values above 5.
 */
static void CheckThresholdRegeneration(const shared_ptr<Collector>& owner, const wchar_t *name, json_t *definition)
{
   json_object_set_new(definition, "regenerateOnValueChange", json_true());
   json_object_set_new(definition, "repeatInterval", json_integer(0));

   DCItem *dci = new DCItem(CreateUniqueId(IDG_ITEM), name, DS_COMPUTED, DCI_DT_FLOAT, DC_POLLING_SCHEDULE_DEFAULT, nullptr,
         DC_RETENTION_POLICY, nullptr, owner, name);
   dci->addThreshold(new Threshold(definition, dci));
   json_decref(definition);
   uint32_t dciId = dci->getId();
   AssertTrue(owner->addDCObject(dci));
   shared_ptr<DCItem> item = static_pointer_cast<DCItem>(owner->getDCObjectById(dciId, 0));
   AssertNotNull(item.get());

   // First value only fills the cache, last one deactivates the threshold
   static const double values[] = { 0, 10, 10, 10, 20, 20, 0 };
   int64_t timestamp = Timestamp::now().asMilliseconds() - 60000;
   for(double v : values)
   {
      AssertTrue(item->processNewValue(Timestamp::fromMilliseconds(timestamp), v, SampleAttributes()));
      timestamp += 1000;
   }

   // Deactivation event is posted last, so when it is in the log, all activation events are there as well
   for(int i = 0; (i < 100) && (GetDCIEventCount(EVENT_THRESHOLD_REARMED, dciId) == 0); i++)
      ThreadSleepMs(100);
   AssertEquals(GetDCIEventCount(EVENT_THRESHOLD_REARMED, dciId), 1);
   AssertEquals(GetDCIEventCount(EVENT_THRESHOLD_REACHED, dciId), 2);   // Activation and change from 10 to 20
}

/**
 * Test thresholds with "regenerate on value change" option
 */
static void TestThresholdRegeneration()
{
   shared_ptr<Collector> owner = make_shared<Collector>(L"threshold-regeneration-test");
   NetObjInsert(owner, true, false);
   owner->setCustomAttribute(L"limit", SharedString(L"5"), StateChange::IGNORE);

   StartTest(L"Threshold regeneration on value change - constant value");
   CheckThresholdRegeneration(owner, L"Test.Constant", json_pack("{s:s, s:s, s:s}", "function", "last", "condition", "greater", "value", "5"));
   EndTest();

   StartTest(L"Threshold regeneration on value change - value with macro");
   CheckThresholdRegeneration(owner, L"Test.Macro", json_pack("{s:s, s:s, s:s}", "function", "last", "condition", "greater", "value", "%{limit}"));
   EndTest();

   StartTest(L"Threshold regeneration on value change - script");
   CheckThresholdRegeneration(owner, L"Test.Script", json_pack("{s:s, s:s}", "function", "script", "script", "return $1 > 5;"));
   EndTest();

   owner->deleteObject();
}

/**
 * Failed assertion inside the running server: bring the server down before the test
 * process exits, so that the database is unlocked and the log is flushed. The work
 * directory is kept for inspection.
 */
static void TestFailureHandler()
{
   WriteToTerminalEx(_T("Server work directory \"%s\" is kept for inspection\n"), s_workDir);
   FastShutdown(ShutdownReason::OTHER);
}

/**
 * Apply JSON update to threshold
 */
static void UpdateThreshold(Threshold *threshold, const char *text)
{
   json_t *json = json_loads(text, 0, nullptr);
   AssertNotNull(json);
   threshold->updateFromJson(json);
   json_decref(json);
}

/**
 * Check threshold against given value
 */
static ThresholdCheckResult CheckValue(Threshold *threshold, const wchar_t *text)
{
   ItemValue value(text, Timestamp::now(), false), checkValue, thresholdValue;
   return threshold->check(value, nullptr, checkValue, thresholdValue, shared_ptr<NetObj>(), nullptr);
}

/**
 * Check that threshold is activated by third consecutive match
 */
static void CheckActivationOnThirdMatch(Threshold *threshold)
{
   AssertTrue(CheckValue(threshold, L"20") == ThresholdCheckResult::ALREADY_INACTIVE);
   AssertTrue(CheckValue(threshold, L"20") == ThresholdCheckResult::ALREADY_INACTIVE);
   AssertTrue(CheckValue(threshold, L"20") == ThresholdCheckResult::ACTIVATED);
}

/**
 * Test sample counting in threshold that was disabled and enabled again
 */
static void TestThresholdDisable()
{
   StartTest(L"DCI threshold - sample counters after disable");

   Threshold threshold;
   threshold.setDataType(DCI_DT_INT);
   UpdateThreshold(&threshold, "{\"function\":\"last\",\"condition\":\"greater\",\"value\":\"10\",\"sampleCount\":3,\"deactivationSampleCount\":3}");
   AssertEquals(threshold.getFunction(), F_LAST);
   AssertEquals(threshold.getOperation(), OP_GT);
   CheckActivationOnThirdMatch(&threshold);

   // Disabled while active, value returns to normal while threshold is disabled
   UpdateThreshold(&threshold, "{\"disabled\":true}");
   AssertTrue(CheckValue(&threshold, L"20") == ThresholdCheckResult::DEACTIVATED);
   AssertTrue(CheckValue(&threshold, L"5") == ThresholdCheckResult::ALREADY_INACTIVE);
   UpdateThreshold(&threshold, "{\"disabled\":false}");
   CheckActivationOnThirdMatch(&threshold);

   // Disabled while inactive, with activation count in progress
   for(int i = 0; i < 3; i++)
      CheckValue(&threshold, L"5");
   AssertFalse(threshold.isReached());
   AssertTrue(CheckValue(&threshold, L"20") == ThresholdCheckResult::ALREADY_INACTIVE);
   AssertTrue(CheckValue(&threshold, L"20") == ThresholdCheckResult::ALREADY_INACTIVE);
   UpdateThreshold(&threshold, "{\"disabled\":true}");
   AssertTrue(CheckValue(&threshold, L"5") == ThresholdCheckResult::ALREADY_INACTIVE);
   UpdateThreshold(&threshold, "{\"disabled\":false}");
   CheckActivationOnThirdMatch(&threshold);

   // Only collection errors while threshold is disabled
   for(int i = 0; i < 3; i++)
      CheckValue(&threshold, L"5");
   AssertFalse(threshold.isReached());
   AssertTrue(CheckValue(&threshold, L"20") == ThresholdCheckResult::ALREADY_INACTIVE);
   AssertTrue(CheckValue(&threshold, L"20") == ThresholdCheckResult::ALREADY_INACTIVE);
   UpdateThreshold(&threshold, "{\"disabled\":true}");
   AssertTrue(threshold.checkError(1) == ThresholdCheckResult::ALREADY_INACTIVE);
   UpdateThreshold(&threshold, "{\"disabled\":false}");
   CheckActivationOnThirdMatch(&threshold);

   EndTest();
}

/**
 * Process exit handler. Shutdown() terminates the process itself, so completion of the
 * shutdown step and removal of the work directory happen here. On the failure path
 * (assertion failure or initialization error) nothing is done and the work directory
 * is left in place.
 */
static void ExitHandler()
{
   if (!s_serverStopping)
      return;
   CheckWebSocketShutdown();
   EndTest();
   if (!s_keepWorkDir)
      DeleteDirectoryTree(s_workDir);
}

/**
 * Create DCI for threshold tests
 */
static shared_ptr<DCItem> CreateThresholdTestItem(const shared_ptr<Collector>& owner, const wchar_t *name)
{
   DCItem *dci = new DCItem(CreateUniqueId(IDG_ITEM), name, DS_PUSH_AGENT, DCI_DT_INT, DC_POLLING_SCHEDULE_DEFAULT, nullptr,
         DC_RETENTION_POLICY, nullptr, owner, name);
   AssertTrue(owner->addDCObject(dci));
   shared_ptr<DCObject> object = owner->getDCObjectById(dci->getId(), 0);
   AssertNotNull(object.get());
   return static_pointer_cast<DCItem>(object);
}

/**
 * Add threshold to DCI. Returned object is owned by the DCI.
 */
static Threshold *AddThreshold(DCItem *dci, const char *definition)
{
   json_t *json = json_loads(definition, 0, nullptr);
   AssertNotNull(json);
   Threshold *threshold = new Threshold(json, dci);
   json_decref(json);
   dci->addThreshold(threshold);
   return threshold;
}

/**
 * Test threshold processing on data collection errors
 */
static void TestErrorThresholds()
{
   shared_ptr<Collector> owner = make_shared<Collector>(L"error-thresholds-test");
   NetObjInsert(owner, true, false);

   StartTest(L"Error thresholds - disabled threshold is deactivated at once");
   shared_ptr<DCItem> dci = CreateThresholdTestItem(owner, L"Test.Error");
   Threshold *first = AddThreshold(dci.get(), "{\"function\":\"error\",\"sampleCount\":1,\"deactivationSampleCount\":5,\"repeatInterval\":0}");
   Threshold *second = AddThreshold(dci.get(), "{\"function\":\"error\",\"sampleCount\":1,\"repeatInterval\":0}");
   dci->processNewError(DCE_COMM_ERROR, Timestamp::now());
   AssertTrue(first->isReached());
   AssertFalse(second->isReached());   // Processing stops at first active threshold

   UpdateThreshold(first, "{\"disabled\":true}");
   AssertTrue(first->isReached());
   dci->processNewError(DCE_COMM_ERROR, Timestamp::now());
   AssertFalse(first->isReached());
   AssertTrue(second->isReached());    // Not blocked by disabled threshold

   dci->processNewError(DCE_COMM_ERROR, Timestamp::now());
   AssertFalse(first->isReached());

   UpdateThreshold(first, "{\"disabled\":false}");
   dci->processNewError(DCE_COMM_ERROR, Timestamp::now());
   AssertTrue(first->isReached());
   EndTest();

   StartTest(L"Error thresholds - disabled value threshold does not block error threshold");
   dci = CreateThresholdTestItem(owner, L"Test.Value");
   first = AddThreshold(dci.get(), "{\"function\":\"last\",\"condition\":\"greater\",\"value\":\"5\",\"sampleCount\":1,\"deactivationSampleCount\":5,\"repeatInterval\":0}");
   second = AddThreshold(dci.get(), "{\"function\":\"error\",\"sampleCount\":1,\"repeatInterval\":0}");
   bool updateStatus;
   dci->processNewValue(Timestamp::now(), L"10", &updateStatus, false);
   AssertTrue(first->isReached());

   // Enabled value threshold keeps its state on collection error
   dci->processNewError(DCE_COMM_ERROR, Timestamp::now());
   AssertTrue(first->isReached());
   AssertFalse(second->isReached());

   UpdateThreshold(first, "{\"disabled\":true}");
   dci->processNewError(DCE_COMM_ERROR, Timestamp::now());
   AssertFalse(first->isReached());
   AssertTrue(second->isReached());
   EndTest();

   owner->deleteObject();
}

/**
 * Get parameters of single event with given code generated for given DCI. Waits for event to be written to the log.
 */
static json_t *GetDCIEventParameters(uint32_t eventCode, uint32_t dciId)
{
   for(int i = 0; (i < 100) && (GetDCIEventCount(eventCode, dciId) == 0); i++)
      ThreadSleepMs(100);
   AssertEquals(GetDCIEventCount(eventCode, dciId), 1);

   wchar_t query[256];
   nx_swprintf(query, 256, L"SELECT raw_data FROM event_log WHERE event_code=%u AND dci_id=%u", eventCode, dciId);
   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
   DB_RESULT hResult = DBSelect(hdb, query);
   AssertNotNull(hResult);
   char *text = DBGetFieldUTF8(hResult, 0, 0, nullptr, 0);
   DBFreeResult(hResult);
   DBConnectionPoolReleaseConnection(hdb);

   AssertNotNull(text);
   json_t *event = json_loads(text, 0, nullptr);
   MemFree(text);
   AssertNotNull(event);
   json_t *parameters = json_incref(json_object_get(event, "parameters"));
   json_decref(event);
   AssertTrue(json_is_array(parameters));
   return parameters;
}

/**
 * Check that threshold ID is passed at documented position in activation (15) or deactivation (14) event
 */
static void CheckThresholdIdParameter(json_t *parameters, uint32_t eventCode, uint32_t thresholdId)
{
   json_t *p = json_array_get(parameters, (eventCode == EVENT_THRESHOLD_REACHED) ? 14 : 13);
   AssertNotNull(p);
   AssertTrue(json_object_get_string(p, "name", L"").equals(L"thresholdId"));
   AssertEquals(wcstoul(json_object_get_string(p, "value", L""), nullptr, 10), static_cast<unsigned long>(thresholdId));
}

/**
 * Check that event generated for given DCI has threshold ID
 */
static void CheckEventThresholdId(uint32_t eventCode, uint32_t dciId, uint32_t thresholdId)
{
   json_t *parameters = GetDCIEventParameters(eventCode, dciId);
   CheckThresholdIdParameter(parameters, eventCode, thresholdId);
   json_decref(parameters);
}

/**
 * Test parameters of threshold events generated on data collection errors and after maintenance
 */
static void TestThresholdEventParameters()
{
   shared_ptr<Collector> owner = make_shared<Collector>(L"threshold-event-parameters-test");
   NetObjInsert(owner, true, false);

   StartTest(L"Threshold event parameters - data collection error");
   shared_ptr<DCItem> dci = CreateThresholdTestItem(owner, L"Test.Error");
   Threshold *threshold = AddThreshold(dci.get(), "{\"function\":\"error\",\"sampleCount\":1,\"repeatInterval\":0}");
   dci->processNewError(DCE_COMM_ERROR, Timestamp::now());
   AssertTrue(threshold->isReached());
   CheckEventThresholdId(EVENT_THRESHOLD_REACHED, dci->getId(), threshold->getId());

   UpdateThreshold(threshold, "{\"disabled\":true}");
   dci->processNewError(DCE_COMM_ERROR, Timestamp::now());
   AssertFalse(threshold->isReached());
   CheckEventThresholdId(EVENT_THRESHOLD_REARMED, dci->getId(), threshold->getId());
   EndTest();

   StartTest(L"Threshold event parameters - after maintenance");
   dci = CreateThresholdTestItem(owner, L"Test.Maintenance");
   threshold = AddThreshold(dci.get(), "{\"function\":\"last\",\"condition\":\"greater\",\"value\":\"5\",\"sampleCount\":1,\"repeatInterval\":0}");
   dci->saveStateBeforeMaintenance();
   AssertTrue(CheckValue(threshold, L"10") == ThresholdCheckResult::ACTIVATED);
   dci->generateEventsAfterMaintenance();
   CheckEventThresholdId(EVENT_THRESHOLD_REACHED, dci->getId(), threshold->getId());

   dci->saveStateBeforeMaintenance();
   AssertTrue(CheckValue(threshold, L"0") == ThresholdCheckResult::DEACTIVATED);
   dci->generateEventsAfterMaintenance();
   CheckEventThresholdId(EVENT_THRESHOLD_REARMED, dci->getId(), threshold->getId());
   EndTest();

   StartTest(L"Threshold event parameters - anomaly after maintenance");
   dci = CreateThresholdTestItem(owner, L"Test.Anomaly");
   threshold = AddThreshold(dci.get(), "{\"function\":\"anomaly\",\"sampleCount\":1,\"repeatInterval\":0}");
   AssertEquals(threshold->getFunction(), F_ANOMALY);
   dci->saveStateBeforeMaintenance();
   dci->feedValueFromPeer(Timestamp::now(), L"10", L"10", false, true);
   ItemValue value(L"10", Timestamp::now(), false), checkValue, thresholdValue;
   AssertTrue(threshold->check(value, nullptr, checkValue, thresholdValue, owner, dci.get()) == ThresholdCheckResult::ACTIVATED);
   dci->generateEventsAfterMaintenance();

   json_t *parameters = GetDCIEventParameters(EVENT_THRESHOLD_REACHED, dci->getId());
   CheckThresholdIdParameter(parameters, EVENT_THRESHOLD_REACHED, threshold->getId());
   static const wchar_t *anomalyParameters[] = { L"anomalyType", L"anomalyScore", L"anomalyExpectedLow", L"anomalyExpectedHigh", L"anomalySlot", L"anomalyDirection", L"anomalyMode" };
   AssertEquals(static_cast<int>(json_array_size(parameters)), 22);
   for(int i = 0; i < 7; i++)
      AssertTrue(json_object_get_string(json_array_get(parameters, 15 + i), "name", L"").equals(anomalyParameters[i]));
   json_decref(parameters);
   EndTest();

   owner->deleteObject();
}

/**
 * Entry point
 */
int main(int argc, char *argv[])
{
   InitNetXMSProcess(false);

   int debugLevel = 0;
   for(int i = 1; i < argc; i++)
   {
      if (!strcmp(argv[i], "-D") && (i + 1 < argc))
      {
         debugLevel = strtol(argv[++i], nullptr, 10);
      }
      else if (!strcmp(argv[i], "-k"))
      {
         s_keepWorkDir = true;
      }
      else if (!strcmp(argv[i], "-d") && (i + 1 < argc))
      {
         s_dbConfigFile = argv[++i];
      }
      else if (!strcmp(argv[i], "-t") && (i + 1 < argc))
      {
         s_dbType = argv[++i];
      }
      else if (!strcmp(argv[i], "-s"))
      {
         s_singleTablePerfData = true;
      }
      else
      {
         WriteToTerminal(_T("Usage: test-server [-d <database configuration file>] [-D <debug level>] [-k] [-s] [-t <database type>]\n"));
         return 1;
      }
   }

#ifdef _WIN32
   String envTempDir = GetEnvironmentVariableEx(_T("TEMP"));
   const TCHAR *tempDir = envTempDir.cstr();
   uint32_t pid = GetCurrentProcessId();
#else
   String envTempDir = GetEnvironmentVariableEx(_T("TMPDIR"));
   const TCHAR *tempDir = envTempDir.isEmpty() ? _T("/tmp") : envTempDir.cstr();
   uint32_t pid = static_cast<uint32_t>(getpid());
#endif
   _sntprintf(s_workDir, MAX_PATH, _T("%s") FS_PATH_SEPARATOR _T("netxms-test-server-%u"), tempDir, pid);
   if (!CreateDirectoryTree(s_workDir))
   {
      WriteToTerminalEx(_T("Cannot create work directory \"%s\"\n"), s_workDir);
      return 1;
   }

#ifndef _WIN32
   // Configuration file in work directory can contain credentials of external database
   if (_tchmod(s_workDir, 0700) != 0)
   {
      WriteToTerminalEx(_T("Cannot set access rights on work directory \"%s\"\n"), s_workDir);
      return 1;
   }
#endif

   atexit(ExitHandler);

   TCHAR configFile[MAX_PATH];
   _sntprintf(configFile, MAX_PATH, _T("%s") FS_PATH_SEPARATOR _T("netxmsd.conf"), s_workDir);

   StartTest(_T("Test database preparation"));
   if (!WriteConfigFile(configFile) || !PrepareDatabase(configFile))
      return 2;
   EndTest();

   // Run as a daemon (without actually forking): the server then keeps its log out of the
   // test output instead of mirroring it to stdout, and Shutdown() returns on Windows
   g_flags |= AF_DAEMON;

   _tcslcpy(g_szConfigFile, configFile, MAX_PATH);
   int configDebugLevel;
   if (!LoadConfig(&configDebugLevel))
   {
      WriteToTerminal(_T("Error loading configuration file\n"));
      return 2;
   }
   nxlog_set_debug_level(debugLevel);

   StartTest(_T("Server initialization"));
   if (!Initialize())
   {
      WriteToTerminalEx(_T("\x1b[31;1mFAIL\x1b[0m\n   Server initialization failed, see log file in \"%s\"\n"), s_workDir);
      InitiateProcessShutdown();
      if (g_flags & AF_DB_LOCKED)
         UnlockDatabase();
      ShutdownDatabase();
      nxlog_close();
      return 3;
   }
   EndTest();

   SetTestFailureHook(TestFailureHandler);

   if (s_dbConfigFile == nullptr)
      TestDatabasePasswordCommand();

   TestAccessPointDuplicates();
   TestAlarmDbWriter();
   TestAuthenticationTokens();
   TestNetworkLossCorrelation();
   TestCustomAttributes();
   TestDCIAggregation();
   TestDCISource();
   TestDCIStatus();
   TestDCIThresholds();
   TestDelegateObjects();
   TestDeviceBackupUnregistration();
   TestEPPFilterScriptFailure();
   TestForwardEventAction();
   TestNodeFirmware();
   TestNXSLAccess();
   TestNXSLAudit();
   TestNXSLCreateDCI();
   TestNXSLHttp();
   TestNXSLParents();
   TestNodeIPChange();
   TestLldpManagementAddress();
   TestObjectHierarchy();
   TestOldValues();
   TestPackageDeploymentLog();
   TestRecommission();
   TestFileDeliveryPolicy();
   TestRetentionPolicies();
   TestSampleAttributes();
   TestKpiBindingResolution();
   TestKpiMeterBinding();
   TestKpiFacilityDeclarations();
   TestKpiProxyDeclarations();
   TestKpiGapMap();
   TestKpiDailyRecords();
   TestKpiProviderDeclarations();
   TestKpiEngine();
   TestKpiLedgerStore();
   TestKpiSnapshots();
   TestKpiCatalog();
   TestKpiConsoleAttribution();
   TestKpiModelParameterConsole();
   TestKpiConfigurationRequests();
   TestLogFilterMacAddress();
   TestMobileDeviceTokens();
   TestSnmpTrapForwarderUptime();
   TestSnmpTrapReceiver();
   TestSshKeys();
   TestThresholdDisable();
   TestBusinessServiceCheckFailureReason();
   TestSubnetBinding();
   TestThresholdReload();
   TestThresholdSuspension();
   TestTunnelSetup();
   TestErrorThresholds();
   TestThresholdEventParameters();
   TestUserGroups();
   TestWellKnownPorts();
   TestThresholdRegeneration();
   TestObjectSave();
   TestKpiEngineShutdown();
   TestWebApiCaching(WEBAPI_PORT);
   TestWebApiOpenApiSpecification(WEBAPI_PORT);
   TestWebSocketConnect(WEBAPI_PORT);   // Connection stays open to be closed by server shutdown

   SetTestFailureHook(nullptr);

   s_serverStopping = true;
   StartTest(_T("Server shutdown"));
   Shutdown();   // Terminates the process on UNIX; ExitHandler() completes the run
   return 0;
}
