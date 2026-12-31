#include <nms_common.h>
#include <nms_util.h>
#include <nxdbapi.h>
#include <testtools.h>
#include <netxms-version.h>
#include <math.h>

NETXMS_EXECUTABLE_HEADER(test-libnxdb)

#define MYSQL_SERVER   _T("mysql")
#define MYSQL_DBNAME   _T("nx_build_test")
#define MYSQL_LOGIN    _T("builder")
#define MYSQL_PASSWORD _T("builder1")

#define ORA_SERVER   _T("//127.0.0.1/XE")
#define ORA_LOGIN    _T("netxms")
#define ORA_PASSWORD _T("netxms")

#ifdef _WIN32
#define SQLITE_DB   _T("C:\\test-libnxdb.sqlite")
#else
#define SQLITE_DB   _T("/tmp/test-libnxdb.sqlite")
#endif

void TestOracleBatch(const TCHAR *server, const TCHAR *login, const TCHAR *password);

/**
 * Common tests
 */
static void CommonTests(const TCHAR *prefix, const TCHAR *driver, const TCHAR *server,
         const TCHAR *dbName, const TCHAR *login, const TCHAR *password, const TCHAR *syntax)
{
   /*** open database ***/
   StartTest(prefix, _T("open database"));

   DB_DRIVER drv = DBLoadDriver(driver, _T(""), NULL, NULL);
   AssertNotNull(drv);

   TCHAR buffer[DBDRV_MAX_ERROR_TEXT];
   DB_HANDLE session = DBConnect(drv, server, dbName, login, password, NULL, buffer);
   AssertNotNull(session);

   EndTest();

   /*** drop test tables if exist ***/
   if (DBIsTableExist(session, _T("nx_test")) == DBIsTableExist_Found)
      DBQuery(session, _T("DROP TABLE nx_test"));
   if (DBIsTableExist(session, _T("metadata")) == DBIsTableExist_Found)
      DBQuery(session, _T("DROP TABLE metadata"));

   /*** create metadata table ***/
   StartTest(prefix, _T("create metadata table"));
   AssertTrueEx(DBQueryEx(session, _T("CREATE TABLE metadata (var_name varchar(63) not null, var_value varchar(255) not null, PRIMARY KEY(var_name))"), buffer), buffer);
   AssertTrue(DBIsTableExist(session, _T("metadata")) == DBIsTableExist_Found);
   TCHAR query[256];
   _sntprintf(query, 256, _T("INSERT INTO metadata (var_name,var_value) VALUES ('Syntax','%s')"), syntax);
   AssertTrueEx(DBQueryEx(session, query, buffer), buffer);
   EndTest();

   /*** create test table ***/
   StartTest(prefix, _T("create test table"));
   AssertTrueEx(DBQueryEx(session, _T("CREATE TABLE nx_test (id integer not null,value1 varchar(63), value2 integer, PRIMARY KEY(id))"), buffer), buffer);
   AssertTrue(DBIsTableExist(session, _T("nx_test")) == DBIsTableExist_Found);
   EndTest();

   /*** insert single record ***/
   StartTest(prefix, _T("insert single record"));
   DB_STATEMENT hStmt = DBPrepareEx(session, _T("INSERT INTO nx_test (id,value1,value2) VALUES (?,?,?)"), true, buffer);
   AssertNotNullEx(hStmt, buffer);
   DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, (INT32)0);
#ifdef UNICODE
   DBBind(hStmt, 2, DB_SQLTYPE_VARCHAR, WideStringFromMBString(__FILE__), DB_BIND_DYNAMIC);
#else
   DBBind(hStmt, 2, DB_SQLTYPE_VARCHAR, __FILE__, DB_BIND_STATIC);
#endif
   DBBind(hStmt, 3, DB_SQLTYPE_INTEGER, (INT32)42);
   AssertTrueEx(DBExecuteEx(hStmt, buffer), buffer);
   DBFreeStatement(hStmt);
   EndTest();

   /*** check record count ***/
   StartTest(prefix, _T("check record count"));
   DB_RESULT hResult = DBSelectEx(session, _T("SELECT count(*) FROM nx_test"), buffer);
   AssertNotNullEx(hResult, buffer);
   AssertTrue(DBGetFieldLong(hResult, 0, 0) == 1);
   DBFreeResult(hResult);
   EndTest();

   /*** rename column ***/
   StartTest(prefix, _T("rename column"));
   AssertTrue(DBRenameColumn(session, _T("nx_test"), _T("value2"), _T("value2_new")));
   hResult = DBSelectEx(session, _T("SELECT value2_new FROM nx_test WHERE id=0"), buffer);
   AssertNotNullEx(hResult, buffer);
   AssertTrue(DBGetFieldLong(hResult, 0, 0) == 42);
   DBFreeResult(hResult);
   EndTest();

   /*** generate test set ***/
   StartTest(prefix, _T("insert in transaction"));
   AssertTrue(DBBegin(session));
   for(int i = 1; i <= 1000; i++)
   {
      TCHAR query[256];
      _sntprintf(query, 256, _T("INSERT INTO nx_test (id,value1,value2_new) VALUES (%d,'test',%d)"), i, i);
      AssertTrueEx(DBQueryEx(session, query, buffer), buffer);
   }
   AssertTrue(DBCommit(session));
   EndTest();

   /*** select prepared unbufferd ***/
   StartTest(prefix, _T("unbuffered select"));
   hStmt = DBPrepareEx(session, _T("SELECT value2_new FROM nx_test WHERE id>?"), false, buffer);
   AssertNotNullEx(hStmt, buffer);
   DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, (INT32)800);
   DB_UNBUFFERED_RESULT hResult2 = DBSelectPreparedUnbuffered(hStmt);
   AssertNotNull(hResult2);
   int count = 0;
   while(DBFetch(hResult2))
   {
      count++;
      AssertTrue(DBGetFieldLong(hResult2, 0) > 800);
   }
   DBFreeResult(hResult2);
   DBFreeStatement(hStmt);
   AssertEquals(count, 200);
   EndTest();

   /*** floating point parameters ***/
   StartTest(prefix, _T("floating point parameters"));
   if (DBIsTableExist(session, _T("nx_test_double")) == DBIsTableExist_Found)
      DBQuery(session, _T("DROP TABLE nx_test_double"));
   AssertTrueEx(DBQueryEx(session, _T("CREATE TABLE nx_test_double (id integer not null, value1 double precision not null, PRIMARY KEY(id))"), buffer), buffer);
   static const double numbers[] = { 0, 0.1, 1.0 / 3, 3.2e-7, -1.23456789012345e-20, -1234567.891, 123456789012345.0, 1e60, -1e100 };
   const int numberCount = static_cast<int>(sizeof(numbers) / sizeof(numbers[0]));
   hStmt = DBPrepareEx(session, _T("INSERT INTO nx_test_double (id,value1) VALUES (?,?)"), true, buffer);
   AssertNotNullEx(hStmt, buffer);
   for(int i = 0; i < numberCount; i++)
   {
      DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, static_cast<int32_t>(i));
      DBBind(hStmt, 2, DB_SQLTYPE_DOUBLE, numbers[i]);
      AssertTrueEx(DBExecuteEx(hStmt, buffer), buffer);
   }
   DBFreeStatement(hStmt);
   hResult = DBSelectEx(session, _T("SELECT value1 FROM nx_test_double ORDER BY id"), buffer);
   AssertNotNullEx(hResult, buffer);
   AssertEquals(DBGetNumRows(hResult), numberCount);
   for(int i = 0; i < numberCount; i++)
      AssertTrue(fabs(DBGetFieldDouble(hResult, i, 0) - numbers[i]) <= fabs(numbers[i]) * 1e-14);   // Some databases return 15 significant digits
   DBFreeResult(hResult);
   AssertTrue(DBQuery(session, _T("DROP TABLE nx_test_double")));
   EndTest();

   /*** drop test table ***/
   StartTest(prefix, _T("drop test table"));
   AssertTrue(DBQuery(session, _T("DROP TABLE nx_test")));
   AssertTrue(DBQuery(session, _T("DROP TABLE metadata")));
   EndTest();

   /*** disconnect ***/
   StartTest(prefix, _T("close database"));
   DBDisconnect(session);
   DBUnloadDriver(drv);
   EndTest();
}

/**
 * Count rows in given table
 */
static int64_t CountRows(DB_HANDLE session, const TCHAR *table)
{
   TCHAR query[256];
   _sntprintf(query, 256, _T("SELECT count(*) FROM %s"), table);
   DB_RESULT hResult = DBSelect(session, query);
   if (hResult == nullptr)
      return -1;
   int64_t count = DBGetFieldInt64(hResult, 0, 0);
   DBFreeResult(hResult);
   return count;
}

/**
 * Failed commit must not leave native transaction open (SQLite only - relies on deferred foreign key check at commit)
 */
static void TestSQLiteFailedCommit()
{
   StartTest(_T("SQLite: failed commit"));

   DB_DRIVER drv = DBLoadDriver(_T("sqlite.ddr"), _T(""), nullptr, nullptr);
   AssertNotNull(drv);

   TCHAR buffer[DBDRV_MAX_ERROR_TEXT];
   DB_HANDLE session = DBConnect(drv, nullptr, SQLITE_DB, nullptr, nullptr, nullptr, buffer);
   AssertNotNullEx(session, buffer);
   DB_HANDLE observer = DBConnect(drv, nullptr, SQLITE_DB, nullptr, nullptr, nullptr, buffer);
   AssertNotNullEx(observer, buffer);

   if (DBIsTableExist(session, _T("nx_test_child")) == DBIsTableExist_Found)
      DBQuery(session, _T("DROP TABLE nx_test_child"));
   if (DBIsTableExist(session, _T("nx_test_parent")) == DBIsTableExist_Found)
      DBQuery(session, _T("DROP TABLE nx_test_parent"));
   AssertTrueEx(DBQueryEx(session, _T("CREATE TABLE nx_test_parent (id integer not null, PRIMARY KEY(id))"), buffer), buffer);
   AssertTrueEx(DBQueryEx(session, _T("CREATE TABLE nx_test_child (id integer not null, parent_id integer REFERENCES nx_test_parent(id) DEFERRABLE INITIALLY DEFERRED, PRIMARY KEY(id))"), buffer), buffer);

   // Observer reads only while session has no open write transaction: SQLite driver uses shared cache,
   // so reading table locked by another connection's transaction would block.

   // Outermost commit fails on deferred constraint
   AssertTrue(DBBegin(session));
   AssertTrueEx(DBQueryEx(session, _T("INSERT INTO nx_test_child (id,parent_id) VALUES (1,100)"), buffer), buffer);
   AssertFalse(DBCommit(session));

   // Native transaction is closed: new transaction can be started and statement outside transaction is committed
   AssertTrue(DBBegin(session));
   AssertTrue(DBRollback(session));
   AssertTrueEx(DBQueryEx(session, _T("INSERT INTO nx_test_parent (id) VALUES (1)"), buffer), buffer);
   AssertEquals(CountRows(observer, _T("nx_test_parent")), static_cast<int64_t>(1));
   AssertEquals(CountRows(observer, _T("nx_test_child")), static_cast<int64_t>(0));

   // Inner level commit does not issue native commit
   AssertTrue(DBBegin(session));
   AssertTrue(DBBegin(session));
   AssertTrueEx(DBQueryEx(session, _T("INSERT INTO nx_test_child (id,parent_id) VALUES (2,1)"), buffer), buffer);
   AssertTrue(DBCommit(session));
   AssertTrue(DBRollback(session));
   AssertEquals(CountRows(observer, _T("nx_test_child")), static_cast<int64_t>(0));

   // Failure of outermost commit after successful inner commit
   AssertTrue(DBBegin(session));
   AssertTrue(DBBegin(session));
   AssertTrueEx(DBQueryEx(session, _T("INSERT INTO nx_test_child (id,parent_id) VALUES (3,300)"), buffer), buffer);
   AssertTrue(DBCommit(session));
   AssertFalse(DBCommit(session));

   // Connection remains usable for successful transaction
   AssertTrue(DBBegin(session));
   AssertTrueEx(DBQueryEx(session, _T("INSERT INTO nx_test_child (id,parent_id) VALUES (4,1)"), buffer), buffer);
   AssertTrue(DBCommit(session));
   AssertEquals(CountRows(observer, _T("nx_test_child")), static_cast<int64_t>(1));

   // Rollback succeeds when native transaction has already ended
   AssertTrue(DBBegin(session));
   AssertTrueEx(DBQueryEx(session, _T("ROLLBACK"), buffer), buffer);
   AssertTrue(DBRollback(session));

   AssertTrue(DBQuery(session, _T("DROP TABLE nx_test_child")));
   AssertTrue(DBQuery(session, _T("DROP TABLE nx_test_parent")));
   DBDisconnect(observer);
   DBDisconnect(session);
   DBUnloadDriver(drv);
   EndTest();
}

/**
 * Number of connections acquired by worker threads of connection pool test
 */
static VolatileCounter s_poolWorkerAcquired = 0;

/**
 * Worker thread for connection pool test
 */
static void PoolTestWorker()
{
   for(int i = 0; i < 50; i++)
   {
      DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
      InterlockedIncrement(&s_poolWorkerAcquired);
      DB_RESULT hResult = DBSelect(hdb, _T("SELECT 1"));
      if (hResult != nullptr)
         DBFreeResult(hResult);
      DBConnectionPoolReleaseConnection(hdb);
   }
}

/**
 * Connection pool: growth above base size (connection is opened with pool unlocked), reuse of released connections,
 * and waiting for released connection when pool is at maximum size
 */
static void TestConnectionPool()
{
   StartTest(_T("SQLite: connection pool"));

   DB_DRIVER drv = DBLoadDriver(_T("sqlite.ddr"), _T(""), nullptr, nullptr);
   AssertNotNull(drv);
   AssertTrue(DBConnectionPoolStartup(drv, nullptr, SQLITE_DB, nullptr, nullptr, nullptr, 1, 3, 300, 0));
   AssertEquals(DBConnectionPoolGetSize(), 1);
   AssertEquals(DBConnectionPoolGetAcquiredCount(), 0);

   DB_HANDLE h1 = DBConnectionPoolAcquireConnection();
   DB_HANDLE h2 = DBConnectionPoolAcquireConnection();
   DB_HANDLE h3 = DBConnectionPoolAcquireConnection();
   AssertNotNull(h1);
   AssertNotNull(h2);
   AssertNotNull(h3);
   AssertTrue((h1 != h2) && (h2 != h3) && (h1 != h3));
   AssertEquals(DBConnectionPoolGetSize(), 3);
   AssertEquals(DBConnectionPoolGetAcquiredCount(), 3);

   ObjectArray<PoolConnectionInfo> *list = DBConnectionPoolGetConnectionList();
   AssertEquals(list->size(), 3);
   for(int i = 0; i < list->size(); i++)
      AssertNotNull(list->get(i)->handle);
   delete list;

   // Pool is at maximum size, so workers can get connection only after it is released
   THREAD workers[4];
   for(int i = 0; i < 4; i++)
      workers[i] = ThreadCreateEx(PoolTestWorker);
   ThreadSleepMs(200);
   AssertEquals(static_cast<int32_t>(s_poolWorkerAcquired), 0);
   AssertEquals(DBConnectionPoolGetSize(), 3);

   DBConnectionPoolReleaseConnection(h2);
   for(int i = 0; i < 4; i++)
      ThreadJoin(workers[i]);
   AssertEquals(static_cast<int32_t>(s_poolWorkerAcquired), 200);
   AssertEquals(DBConnectionPoolGetSize(), 3);
   AssertEquals(DBConnectionPoolGetAcquiredCount(), 2);

   // Reset closes idle connections above base size and reconnects connections in use when they are released
   DBConnectionPoolReset();
   AssertEquals(DBConnectionPoolGetSize(), 2);
   AssertEquals(DBConnectionPoolGetAcquiredCount(), 2);
   DBConnectionPoolReleaseConnection(h1);
   DBConnectionPoolReleaseConnection(h3);
   AssertEquals(DBConnectionPoolGetAcquiredCount(), 0);
   AssertEquals(DBConnectionPoolGetSize(), 2);

   // Reset with idle connections only: one is closed, another one (within base size) is reconnected
   DBConnectionPoolReset();
   AssertEquals(DBConnectionPoolGetSize(), 1);
   AssertEquals(DBConnectionPoolGetAcquiredCount(), 0);

   h1 = DBConnectionPoolAcquireConnection();
   DB_RESULT hResult = DBSelect(h1, _T("SELECT 1"));
   AssertNotNull(hResult);
   DBFreeResult(hResult);
   DBConnectionPoolReleaseConnection(h1);

   DBConnectionPoolShutdown();
   DBUnloadDriver(drv);
   EndTest();
}

/**
 * main()
 */
int main(int argc, char *argv[])
{
   InitNetXMSProcess(true);

   bool skipMySQL = false;
   bool skipOracle = false;
   bool skipSQLite = false;
   char **pgsql = nullptr;   // server, database name, login, password

   for(int i = 1; i < argc; i++)
   {
      if (!strcmp(argv[i], "--skip-mysql"))
         skipMySQL = true;
      else if (!strcmp(argv[i], "--skip-oracle"))
         skipOracle = true;
      else if (!strcmp(argv[i], "--skip-sqlite"))
         skipSQLite = true;
      else if (!strcmp(argv[i], "--pgsql") && (i + 4 < argc))
      {
         pgsql = &argv[i + 1];
         i += 4;
      }
   }

   DBInit();

   if (!skipMySQL)
   {
      CommonTests(_T("MySQL"), _T("mysql.ddr"), MYSQL_SERVER, MYSQL_DBNAME, MYSQL_LOGIN, MYSQL_PASSWORD, _T("MYSQL"));
   }

   if (!skipOracle)
   {
      CommonTests(_T("Oracle"), _T("oracle.ddr"), ORA_SERVER, NULL, ORA_LOGIN, ORA_PASSWORD, _T("ORACLE"));
      TestOracleBatch(ORA_SERVER, ORA_LOGIN, ORA_PASSWORD);
   }

   if (pgsql != nullptr)
   {
      TCHAR server[256], dbName[256], login[256], password[256];
      _sntprintf(server, 256, _T("%hs"), pgsql[0]);
      _sntprintf(dbName, 256, _T("%hs"), pgsql[1]);
      _sntprintf(login, 256, _T("%hs"), pgsql[2]);
      _sntprintf(password, 256, _T("%hs"), pgsql[3]);
      CommonTests(_T("PostgreSQL"), _T("pgsql.ddr"), server, dbName, login, password, _T("PGSQL"));
   }

   if (!skipSQLite)
   {
      CommonTests(_T("SQLite"), _T("sqlite.ddr"), SQLITE_DB, NULL, NULL, NULL, _T("SQLITE"));
      TestSQLiteFailedCommit();
      TestConnectionPool();
   }
   return 0;
}
