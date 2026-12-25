/* 
** NetXMS - Network Management System
** Database Abstraction Library
** Copyright (C) 2008-2025 Raden Solutions
**
** This program is free software; you can redistribute it and/or modify
** it under the terms of the GNU Lesser General Public License as published by
** the Free Software Foundation; either version 3 of the License, or
** (at your option) any later version.
**
** This program is distributed in the hope that it will be useful,
** but WITHOUT ANY WARRANTY; without even the implied warranty of
** MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
** GNU General Public License for more details.
**
** You should have received a copy of the GNU Lesser General Public License
** along with this program; if not, write to the Free Software
** Foundation, Inc., 675 Mass Ave, Cambridge, MA 02139, USA.
**
** File: dbcp.cpp
**
**/

#include "libnxdb.h"

static bool s_initialized = false;
static DB_DRIVER m_driver;
static TCHAR m_server[256];
static TCHAR m_login[256];
static TCHAR m_password[256];
static TCHAR m_dbName[256];
static TCHAR m_schema[256];

static int m_basePoolSize;
static int m_maxPoolSize;
static int m_cooldownTime;
static int m_connectionTTL;

static Mutex m_poolAccessMutex;
static ObjectArray<PoolConnectionInfo> m_connections;
static THREAD m_maintThread = INVALID_THREAD_HANDLE;
static Condition m_condShutdown(true);
static Condition m_condRelease(false);

#define DEBUG_TAG _T("db.cpool")

/**
 * Set when failure to open database connection was written to log. Advisory flag: used to write
 * warning once per outage and not on every attempt of every waiting thread.
 */
static bool s_connectFailureReported = false;

/**
 * Report failure to open database connection
 */
static void ReportConnectFailure(const TCHAR *errorText)
{
   if (!s_connectFailureReported)
   {
      s_connectFailureReported = true;
      nxlog_write_tag(NXLOG_WARNING, DEBUG_TAG, _T("Cannot open database connection (%s)"), errorText);
   }
   else
   {
      nxlog_debug_tag(DEBUG_TAG, 3, _T("Cannot open database connection (%s)"), errorText);
   }
}

/**
 * Report successfully opened database connection
 */
static void ReportConnectSuccess()
{
   if (s_connectFailureReported)
   {
      s_connectFailureReported = false;
      nxlog_write_tag(NXLOG_INFO, DEBUG_TAG, _T("Database connections can be opened again"));
   }
}

/**
 * Create connections on pool initialization
 */
static bool DBConnectionPoolPopulate()
{
	TCHAR errorText[DBDRV_MAX_ERROR_TEXT];
	bool success = false;

	m_poolAccessMutex.lock();
	for(int i = 0; i < m_basePoolSize; i++)
	{
      PoolConnectionInfo *conn = new PoolConnectionInfo;
      conn->handle = DBConnect(m_driver, m_server, m_dbName, m_login, m_password, m_schema, errorText);
      if (conn->handle != NULL)
      {
         conn->inUse = false;
         conn->resetOnRelease = false;
         conn->connectTime = time(NULL);
         conn->lastAccessTime = conn->connectTime;
         conn->usageCount = 0;
         conn->srcFile[0] = 0;
         conn->srcLine = 0;
         m_connections.add(conn);
         nxlog_debug_tag(DEBUG_TAG, 3, _T("Connection %p created"), conn);
         success = true;
      }
      else
      {
         nxlog_debug_tag(DEBUG_TAG, 3, _T("Cannot create DB connection %d (%s)"), i, errorText);
         delete conn;
      }
	}
	m_poolAccessMutex.unlock();
	return success;
}

/**
 * Shrink connection pool up to base size when possible
 */
static void DBConnectionPoolShrink()
{
	m_poolAccessMutex.lock();

   time_t now = time(nullptr);
   for(int i = m_basePoolSize; i < m_connections.size(); i++)
	{
      PoolConnectionInfo *conn = m_connections.get(i);
		if (!conn->inUse && (now - conn->lastAccessTime > m_cooldownTime))
		{
			DBDisconnect(conn->handle);
	      nxlog_debug_tag(DEBUG_TAG, 3, _T("Connection %p terminated"), conn);
         m_connections.remove(i);
         i--;
		}
	}

	m_poolAccessMutex.unlock();
}

/**
 * Mark connection as being reset and detach its handle. Pool must be locked by caller. Handle is detached
 * because it becomes invalid during reset, which is done without pool lock, and should not be matched
 * with handle given to DBConnectionPoolReleaseConnection() by another thread.
 */
static DB_HANDLE DetachConnectionForReset(PoolConnectionInfo *conn)
{
   DB_HANDLE handle = conn->handle;
   conn->handle = nullptr;
   conn->inUse = true;
   strcpy(conn->srcFile, "[reset]");
   conn->srcLine = 0;
   return handle;
}

/**
 * Reset connection detached with DetachConnectionForReset() - close given handle and open new one. Connection
 * becomes available again on success and is removed from pool on failure. Should be called without pool lock,
 * because attempt to connect can take long time when database server does not answer.
 */
static void ResetConnection(PoolConnectionInfo *conn, DB_HANDLE handle)
{
	DBDisconnect(handle);

	TCHAR errorText[DBDRV_MAX_ERROR_TEXT];
	handle = DBConnect(m_driver, m_server, m_dbName, m_login, m_password, m_schema, errorText);

	m_poolAccessMutex.lock();
	if (handle != nullptr)
   {
		nxlog_debug_tag(DEBUG_TAG, 3, _T("Connection %p reconnected"), conn);
		ReportConnectSuccess();
		conn->handle = handle;
		conn->connectTime = time(nullptr);
		conn->lastAccessTime = conn->connectTime;
		conn->usageCount = 0;
		conn->resetOnRelease = false;
		conn->srcFile[0] = 0;
		conn->inUse = false;
	}
   else
   {
		nxlog_debug_tag(DEBUG_TAG, 3, _T("Connection %p reconnect failure"), conn);
		ReportConnectFailure(errorText);
		m_connections.remove(conn);
	}
	m_poolAccessMutex.unlock();

	// Waiting threads can use this connection or place in the pool that became free
	m_condRelease.pulse();
}

/**
 * Callback for sorting reset list
 */
static int ResetListSortCallback(const PoolConnectionInfo **e1, const PoolConnectionInfo **e2)
{
   return (*e1)->usageCount > (*e2)->usageCount ? -1 : ((*e1)->usageCount == (*e2)->usageCount ? 0 : 1);
}

/**
 * Reset expired connections
 */
static void ResetExpiredConnections()
{
   time_t now = time(nullptr);

   m_poolAccessMutex.lock();

	int i, availCount = 0;
   ObjectArray<PoolConnectionInfo> reconnList(m_connections.size(), 16, Ownership::False);
	for(i = 0; i < m_connections.size(); i++)
	{
		PoolConnectionInfo *conn = m_connections.get(i);
		if (!conn->inUse)
      {
         availCount++;
         if (now - conn->connectTime > m_connectionTTL)
         {
            reconnList.add(conn);
         }
      }
	}
	
   int count = std::min(availCount / 2 + 1, reconnList.size()); // reset no more than 50% of available connections
   if (count < reconnList.size())
   {
      reconnList.sort(ResetListSortCallback);
      while(reconnList.size() > count)
         reconnList.remove(count);
   }

   DB_HANDLE *handles = MemAllocArray<DB_HANDLE>(count);
   for(i = 0; i < count; i++)
      handles[i] = DetachConnectionForReset(reconnList.get(i));
   m_poolAccessMutex.unlock();

   // do reconnects
   for(i = 0; i < count; i++)
      ResetConnection(reconnList.get(i), handles[i]);
   MemFree(handles);
}

/**
 * Pool maintenance thread
 */
static THREAD_RESULT THREAD_CALL MaintenanceThread(void *arg)
{
   ThreadSetName("DBPoolMaint");
   nxlog_debug_tag(DEBUG_TAG, 1, _T("Database Connection Pool maintenance thread started"));

   while(!m_condShutdown.wait((m_connectionTTL > 0) ? m_connectionTTL * 750 : 300000))
   {
      DBConnectionPoolShrink();
      if (m_connectionTTL > 0)
      {
         ResetExpiredConnections();
      }
   }

	nxlog_debug_tag(DEBUG_TAG, 1, _T("Database Connection Pool maintenance thread stopped"));
   return THREAD_OK;
}

/**
 * Start connection pool
 */
bool LIBNXDB_EXPORTABLE DBConnectionPoolStartup(DB_DRIVER driver, const TCHAR *server, const TCHAR *dbName,
																const TCHAR *login, const TCHAR *password, const TCHAR *schema,
																int basePoolSize, int maxPoolSize, int cooldownTime,
																int connTTL)
{
   if (s_initialized)
      return true;   // already initialized

	m_driver = driver;
	_tcslcpy(m_server, CHECK_NULL_EX(server), 256);
	_tcslcpy(m_dbName, CHECK_NULL_EX(dbName), 256);
	_tcslcpy(m_login, CHECK_NULL_EX(login), 256);
	_tcslcpy(m_password, CHECK_NULL_EX(password), 256);
	_tcslcpy(m_schema, CHECK_NULL_EX(schema), 256);

	m_basePoolSize = basePoolSize;
	m_maxPoolSize = maxPoolSize;
	m_cooldownTime = cooldownTime;
   m_connectionTTL = connTTL;

   m_connections.setOwner(Ownership::True);

	if (!DBConnectionPoolPopulate())
	{
	   // cannot open at least one connection
	   return false;
	}

   m_maintThread = ThreadCreateEx(MaintenanceThread, 0, NULL);

   s_initialized = true;
	nxlog_debug_tag(DEBUG_TAG, 1, _T("Database Connection Pool initialized"));

	return true;
}

/**
 * Shutdown connection pool
 */
void LIBNXDB_EXPORTABLE DBConnectionPoolShutdown()
{
   if (!s_initialized)
      return;

   m_condShutdown.set();
   ThreadJoin(m_maintThread);

   for(int i = 0; i < m_connections.size(); i++)
	{
      DBDisconnect(m_connections.get(i)->handle);
	}

   m_connections.clear();

   s_initialized = false;
	nxlog_debug_tag(DEBUG_TAG, 1, _T("Database Connection Pool terminated"));
}

/**
 * Reset connection pool (reconnect all idle connections and mark non-idle for reconnect after release)
 */
void LIBNXDB_EXPORTABLE DBConnectionPoolReset()
{
   m_poolAccessMutex.lock();

   // Idle connections are marked as in use and reconnected without pool lock, because
   // attempt to connect can take long time when database server does not answer
   ObjectArray<PoolConnectionInfo> reconnList(m_connections.size(), 16, Ownership::False);
   DB_HANDLE *handles = MemAllocArray<DB_HANDLE>(m_connections.size());
   for(int i = 0; i < m_connections.size(); i++)
   {
      PoolConnectionInfo *conn = m_connections.get(i);
      if (conn->inUse)
      {
         conn->resetOnRelease = true;
      }
      else if (m_connections.size() > m_basePoolSize)
      {
         DBDisconnect(conn->handle);
         m_connections.remove(i);
         i--;
      }
      else
      {
         handles[reconnList.size()] = DetachConnectionForReset(conn);
         reconnList.add(conn);
      }
   }

   m_poolAccessMutex.unlock();

   for(int i = 0; i < reconnList.size(); i++)
      ResetConnection(reconnList.get(i), handles[i]);
   MemFree(handles);
}

/**
 * Find least used idle connection and mark it as acquired. Pool must be locked by caller.
 */
static PoolConnectionInfo *AcquireIdleConnection(const char *srcFile, int srcLine)
{
   uint32_t count = 0xFFFFFFFF;
   PoolConnectionInfo *selected = nullptr;
   for(int i = 0; (i < m_connections.size()) && (count > 0); i++)
   {
      PoolConnectionInfo *conn = m_connections.get(i);
      if (!conn->inUse && (conn->usageCount < count))
      {
         count = conn->usageCount;
         selected = conn;
      }
   }

   if (selected != nullptr)
   {
      selected->inUse = true;
      selected->lastAccessTime = time(nullptr);
      selected->usageCount++;
      strlcpy(selected->srcFile, srcFile, 128);
      selected->srcLine = srcLine;
   }
   return selected;
}

/**
 * Acquire connection from pool. This function never fails - if it's impossible to acquire
 * pooled connection, calling thread will be suspended until there will be connection available.
 */
DB_HANDLE LIBNXDB_EXPORTABLE __DBConnectionPoolAcquireConnection(const char *srcFile, int srcLine)
{
retry:
	m_poolAccessMutex.lock();

	DB_HANDLE handle = nullptr;
	bool connectFailed = false;

	PoolConnectionInfo *idleConnection = AcquireIdleConnection(srcFile, srcLine);
	if (idleConnection != nullptr)
	{
		handle = idleConnection->handle;
	}
   else if (m_connections.size() < m_maxPoolSize)
	{
      // Reserve slot in the pool and connect without pool lock. Attempt to connect can take long time
      // when database server does not answer, and other threads should be able to acquire and release
      // connections during that time.
      PoolConnectionInfo *conn = new PoolConnectionInfo;
      conn->handle = nullptr;
      conn->inUse = true;
      conn->resetOnRelease = false;
      conn->connectTime = time(nullptr);
      conn->lastAccessTime = conn->connectTime;
      conn->usageCount = 0;
      strlcpy(conn->srcFile, srcFile, 128);
      conn->srcLine = srcLine;
      m_connections.add(conn);
      m_poolAccessMutex.unlock();

	   TCHAR errorText[DBDRV_MAX_ERROR_TEXT];
      handle = DBConnect(m_driver, m_server, m_dbName, m_login, m_password, m_schema, errorText);

      m_poolAccessMutex.lock();
      if (handle != nullptr)
      {
         conn->handle = handle;
         conn->resetOnRelease = false; // could be set by pool reset during connect, but this connection is new
         conn->connectTime = time(nullptr);
         conn->lastAccessTime = conn->connectTime;
         nxlog_debug_tag(DEBUG_TAG, 3, _T("Connection %p created"), conn);
         ReportConnectSuccess();
      }
      else
      {
         m_connections.remove(conn);
         ReportConnectFailure(errorText);
         connectFailed = true;

         // Notification about connection released during connection attempt could be missed
         idleConnection = AcquireIdleConnection(srcFile, srcLine);
         if (idleConnection != nullptr)
            handle = idleConnection->handle;
      }
	}

	m_poolAccessMutex.unlock();

	if (handle == nullptr)
	{
      if (connectFailed)
         nxlog_debug_tag(DEBUG_TAG, 3, _T("Cannot open additional database connection, waiting for released connection (call from %hs:%d)"), srcFile, srcLine);
      else
         nxlog_debug_tag(DEBUG_TAG, 1, _T("Database connection pool exhausted (call from %hs:%d)"), srcFile, srcLine);
      m_condRelease.wait(10000);
      nxlog_debug_tag(DEBUG_TAG, 5, _T("Retry acquire connection (call from %hs:%d)"), srcFile, srcLine);
      goto retry;
	}

   nxlog_debug_tag(DEBUG_TAG, 7, _T("Handle %p acquired (call from %hs:%d)"), handle, srcFile, srcLine);
	return handle;
}

/**
 * Release acquired connection
 */
void LIBNXDB_EXPORTABLE DBConnectionPoolReleaseConnection(DB_HANDLE handle)
{
   if (handle == nullptr)
      return;  // Connections that are being opened or reset have no handle and should not be matched

   PoolConnectionInfo *resetConnection = nullptr;

	m_poolAccessMutex.lock();

   for(int i = 0; i < m_connections.size(); i++)
	{
      PoolConnectionInfo *conn = m_connections.get(i);
      if (conn->handle == handle)
		{
         if (conn->resetOnRelease)
         {
            DetachConnectionForReset(conn);
            resetConnection = conn;
         }
         else
         {
            conn->srcFile[0] = 0;
            conn->srcLine = 0;
            conn->inUse = false;
            conn->lastAccessTime = time(nullptr);
         }
			break;
		}
	}

	m_poolAccessMutex.unlock();

   nxlog_debug_tag(DEBUG_TAG, 7, _T("Handle %p released"), handle);
   if (resetConnection != nullptr)
      ResetConnection(resetConnection, handle);   // makes connection available and notifies waiting threads
   else
      m_condRelease.pulse();
}

/**
 * Get current size of DB connection pool
 */
int LIBNXDB_EXPORTABLE DBConnectionPoolGetSize()
{
	m_poolAccessMutex.lock();
   int size = m_connections.size();
	m_poolAccessMutex.unlock();
   return size;
}

/**
 * Get number of acquired connections in DB connection pool
 */
int LIBNXDB_EXPORTABLE DBConnectionPoolGetAcquiredCount()
{
   int count = 0;
	m_poolAccessMutex.lock();
   for(int i = 0; i < m_connections.size(); i++)
      if (m_connections.get(i)->inUse)
         count++;
	m_poolAccessMutex.unlock();
   return count;
}

/**
 * Get copy of active DB connections.
 * Returned list must be deleted by the caller.
 */
ObjectArray<PoolConnectionInfo> LIBNXDB_EXPORTABLE *DBConnectionPoolGetConnectionList()
{
   ObjectArray<PoolConnectionInfo> *list = new ObjectArray<PoolConnectionInfo>(32, 32, Ownership::True);
   m_poolAccessMutex.lock();
   for(int i = 0; i < m_connections.size(); i++)
   {
      PoolConnectionInfo *curr = m_connections.get(i);
      if (curr->inUse)
      {
         PoolConnectionInfo *ci = new PoolConnectionInfo;
         memcpy(ci, curr, sizeof(PoolConnectionInfo));
         list->add(ci);
      }
   }
   m_poolAccessMutex.unlock();
   return list;
}
