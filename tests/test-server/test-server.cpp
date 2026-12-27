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
void TestDelegateObjects();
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
void TestKpiEngineShutdown();
void TestKpiLedgerStore();
void TestKpiSnapshots();
void TestKpiCatalog();
void TestKpiConsoleAttribution();
void TestKpiConfigurationRequests();
void TestObjectHierarchy();
void TestRecommission();
void TestRetentionPolicies();
void TestSampleAttributes();
void TestSshKeys();
void TestBusinessServiceCheckFailureReason();
void TestSubnetBinding();
void TestUserGroups();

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
 * administration interface and the web API are disabled, and everything the server writes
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
   content.append(_T("Module = kpidirect.nxm\n"));
   content.append(_T("\n[WEBAPI]\n"));
   content.append(_T("Enable = no\n"));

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
 * default ports so that the launcher can run next to a regular server; the SNMP trap
 * receiver is disabled because its default port is privileged.
 */
static bool PrepareDatabase(const TCHAR *configFile)
{
   static const TCHAR *settings[] =
   {
      _T("set Client.ListenerPort 14701"),
      _T("set AgentTunnels.ListenPort 14703"),
      _T("set MobileDeviceListenerPort 14747"),
      _T("set SNMP.Traps.Enable 0"),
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
 * Process exit handler. Shutdown() terminates the process itself, so completion of the
 * shutdown step and removal of the work directory happen here. On the failure path
 * (assertion failure or initialization error) nothing is done and the work directory
 * is left in place.
 */
static void ExitHandler()
{
   if (!s_serverStopping)
      return;
   EndTest();
   if (!s_keepWorkDir)
      DeleteDirectoryTree(s_workDir);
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

   TestAccessPointDuplicates();
   TestAlarmDbWriter();
   TestAuthenticationTokens();
   TestNetworkLossCorrelation();
   TestCustomAttributes();
   TestDelegateObjects();
   TestEPPFilterScriptFailure();
   TestForwardEventAction();
   TestNodeFirmware();
   TestNXSLAccess();
   TestNXSLAudit();
   TestNXSLCreateDCI();
   TestNXSLHttp();
   TestNXSLParents();
   TestNodeIPChange();
   TestObjectHierarchy();
   TestRecommission();
   TestRetentionPolicies();
   TestSampleAttributes();
   TestKpiBindingResolution();
   TestKpiMeterBinding();
   TestKpiFacilityDeclarations();
   TestKpiProxyDeclarations();
   TestKpiGapMap();
   TestKpiDailyRecords();
   TestKpiEngine();
   TestKpiLedgerStore();
   TestKpiSnapshots();
   TestKpiCatalog();
   TestKpiConsoleAttribution();
   TestKpiConfigurationRequests();
   TestSshKeys();
   TestBusinessServiceCheckFailureReason();
   TestSubnetBinding();
   TestUserGroups();
   TestKpiEngineShutdown();

   SetTestFailureHook(nullptr);

   s_serverStopping = true;
   StartTest(_T("Server shutdown"));
   Shutdown();   // Terminates the process on UNIX; ExitHandler() completes the run
   return 0;
}
