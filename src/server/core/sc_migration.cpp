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
** File: sc_migration.cpp
**
**/

#include "nxcore.h"

#define DEBUG_TAG L"dc.migration"

bool ThrottleHousekeeper();

/**
 * Migration task status codes. Tasks that failed are set back to pending and retried on next housekeeper run, status
 * "failed" can only be found in records written by older server versions.
 */
#define SCM_STATUS_PENDING    'P'
#define SCM_STATUS_RUNNING    'R'
#define SCM_STATUS_COMPLETED  'C'

/**
 * Storage class migration task. Task moves all collected data of DCI that is stored in tables of storage classes other
 * than target one into the table of target storage class.
 */
struct StorageClassMigrationTask
{
   uint32_t id;
   uint32_t dciId;
   char dciType;                    // 'I' = item (idata), 'T' = table (tdata)
   DCObjectStorageClass oldClass;   // Storage class of DCI when task was created (informational)
   DCObjectStorageClass newClass;   // Target storage class
   char status;                     // 'P', 'R', 'C'
   time_t createTime;
   time_t startTime;
   time_t endTime;
   int64_t lastProcessedTimestamp;  // Timestamp of last moved record in milliseconds (informational)
   int recordsCopied;               // Number of records moved out of other storage class tables
   wchar_t errorMessage[256];
};

/**
 * Result of data migration for single task
 */
enum class MigrationResult
{
   COMPLETED,
   FAILED,
   INTERRUPTED
};

/**
 * List of pending migration tasks
 */
static ObjectArray<StorageClassMigrationTask> s_migrationTasks(16, 16, Ownership::True);

/**
 * DCIs with pending or running migration task (DCI can have one running and one pending task at the same time)
 */
static CountingHashSet<uint32_t> s_migratingDCIs;

/**
 * Access mutex for migration tasks list and set of DCIs with migration tasks
 */
static Mutex s_migrationTasksMutex(MutexType::FAST);

/**
 * Convert storage class to character code for database
 */
static char StorageClassToChar(DCObjectStorageClass storageClass)
{
   switch(storageClass)
   {
      case DCObjectStorageClass::DEFAULT:
         return 'D';
      case DCObjectStorageClass::BELOW_7:
         return '7';
      case DCObjectStorageClass::BELOW_30:
         return '3';
      case DCObjectStorageClass::BELOW_90:
         return '9';
      case DCObjectStorageClass::BELOW_180:
         return '1';
      case DCObjectStorageClass::OTHER:
         return 'O';
      default:
         return 'D';
   }
}

/**
 * Convert character code from database to storage class
 */
static DCObjectStorageClass CharToStorageClass(char c)
{
   switch(c)
   {
      case 'D':
         return DCObjectStorageClass::DEFAULT;
      case '7':
         return DCObjectStorageClass::BELOW_7;
      case '3':
         return DCObjectStorageClass::BELOW_30;
      case '9':
         return DCObjectStorageClass::BELOW_90;
      case '1':
         return DCObjectStorageClass::BELOW_180;
      case 'O':
         return DCObjectStorageClass::OTHER;
      default:
         return DCObjectStorageClass::DEFAULT;
   }
}

/**
 * Update migration task progress in database
 */
static void UpdateMigrationProgress(DB_HANDLE hdb, StorageClassMigrationTask *task)
{
   DB_STATEMENT hStmt = DBPrepare(hdb, L"UPDATE dc_storage_class_migrations SET status=?,start_time=?,end_time=?,last_processed_timestamp=?,records_copied=?,error_message=? WHERE id=?");
   if (hStmt != nullptr)
   {
      wchar_t statusStr[2];
      statusStr[0] = task->status;
      statusStr[1] = 0;
      DBBind(hStmt, 1, DB_SQLTYPE_VARCHAR, statusStr, DB_BIND_STATIC);
      DBBind(hStmt, 2, DB_SQLTYPE_INTEGER, static_cast<uint32_t>(task->startTime));
      DBBind(hStmt, 3, DB_SQLTYPE_INTEGER, static_cast<uint32_t>(task->endTime));
      DBBind(hStmt, 4, DB_SQLTYPE_BIGINT, task->lastProcessedTimestamp);
      DBBind(hStmt, 5, DB_SQLTYPE_INTEGER, task->recordsCopied);
      DBBind(hStmt, 6, DB_SQLTYPE_VARCHAR, task->errorMessage, DB_BIND_STATIC);
      DBBind(hStmt, 7, DB_SQLTYPE_INTEGER, task->id);
      DBExecute(hStmt);
      DBFreeStatement(hStmt);
   }
}

/**
 * Get cutoff time (UNIX time in milliseconds) for records moved into given storage class, or 0 if records of any age
 * should be moved. Records older than upper retention limit of the class are expired for any DCI in that class, so they
 * are deleted from source table without copying.
 */
static int64_t GetStorageClassCutoffTime(DCObjectStorageClass storageClass)
{
   int32_t days;
   switch(storageClass)
   {
      case DCObjectStorageClass::DEFAULT:
         days = GetRetentionPolicyValue(DEFAULT_RETENTION_POLICY_ID, RetentionPolicyValue::RAW_DATA);
         break;
      case DCObjectStorageClass::BELOW_7:
         days = 7;
         break;
      case DCObjectStorageClass::BELOW_30:
         days = 30;
         break;
      case DCObjectStorageClass::BELOW_90:
         days = 90;
         break;
      case DCObjectStorageClass::BELOW_180:
         days = 180;
         break;
      default:
         return 0;
   }
   return (days > 0) ? (static_cast<int64_t>(time(nullptr)) - static_cast<int64_t>(days) * 86400) * 1000 : 0;
}

/**
 * Move records of DCI from table of given storage class into table of task's target storage class, in batches of
 * oldest records. Each batch is copied and deleted from source table in one transaction.
 */
static MigrationResult MoveRecords(StorageClassMigrationTask *task, DB_HANDLE hdb, DCObjectStorageClass sourceClass, int64_t cutoffTime, int maxRecords)
{
   const wchar_t *prefix = (task->dciType == 'I') ? L"idata" : L"tdata";
   const wchar_t *columns = (task->dciType == 'I') ? L"item_id,idata_timestamp,idata_value,raw_value" : L"item_id,tdata_timestamp,tdata_value";
   const wchar_t *sourceClassName = DCObject::getStorageClassName(sourceClass);
   const wchar_t *targetClassName = DCObject::getStorageClassName(task->newClass);

   wchar_t cutoffCondition[64] = L"";
   if (cutoffTime > 0)
      nx_swprintf(cutoffCondition, 64, L" AND %s_timestamp>=ms_to_timestamptz(" INT64_FMT L")", prefix, cutoffTime);

   wchar_t query[1024];
   while(true)
   {
      // Upper timestamp limit of next batch is read as text to keep full precision of stored timestamps
      nx_swprintf(query, 1024,
         L"SELECT count(*),max(%s_timestamp)::text,timestamptz_to_ms(max(%s_timestamp)) FROM "
         L"(SELECT %s_timestamp FROM %s_sc_%s WHERE item_id=%u ORDER BY %s_timestamp LIMIT %d) b",
         prefix, prefix, prefix, prefix, sourceClassName, task->dciId, prefix, maxRecords);
      DB_RESULT hResult = DBSelect(hdb, query);
      if (hResult == nullptr)
      {
         nx_swprintf(task->errorMessage, 256, L"Cannot read data from table %s_sc_%s", prefix, sourceClassName);
         return MigrationResult::FAILED;
      }
      int32_t count = (DBGetNumRows(hResult) > 0) ? DBGetFieldInt32(hResult, 0, 0) : 0;
      if (count == 0)
      {
         DBFreeResult(hResult);
         return MigrationResult::COMPLETED;
      }
      StringBuffer limit = DBPrepareString(hdb, DBGetFieldAsString(hResult, 0, 1));
      int64_t lastTimestamp = DBGetFieldInt64(hResult, 0, 2);
      DBFreeResult(hResult);

      if (!DBBegin(hdb))
      {
         wcslcpy(task->errorMessage, L"Cannot start transaction", 256);
         return MigrationResult::FAILED;
      }

      // Records already present in target table are written after storage class change and are kept
      nx_swprintf(query, 1024,
         L"INSERT INTO %s_sc_%s (%s) SELECT %s FROM %s_sc_%s WHERE item_id=%u AND %s_timestamp<=%s::timestamptz%s ON CONFLICT (item_id,%s_timestamp) DO NOTHING",
         prefix, targetClassName, columns, columns, prefix, sourceClassName, task->dciId, prefix, limit.cstr(), cutoffCondition, prefix);
      if (!DBQuery(hdb, query))
      {
         DBRollback(hdb);
         nx_swprintf(task->errorMessage, 256, L"Cannot copy data from table %s_sc_%s to table %s_sc_%s", prefix, sourceClassName, prefix, targetClassName);
         return MigrationResult::FAILED;
      }

      nx_swprintf(query, 1024, L"DELETE FROM %s_sc_%s WHERE item_id=%u AND %s_timestamp<=%s::timestamptz",
         prefix, sourceClassName, task->dciId, prefix, limit.cstr());
      if (!DBQuery(hdb, query))
      {
         DBRollback(hdb);
         nx_swprintf(task->errorMessage, 256, L"Cannot delete data from table %s_sc_%s", prefix, sourceClassName);
         return MigrationResult::FAILED;
      }

      task->lastProcessedTimestamp = lastTimestamp;
      task->recordsCopied += count;
      UpdateMigrationProgress(hdb, task);
      if (!DBCommit(hdb))
      {
         task->recordsCopied -= count;
         wcslcpy(task->errorMessage, L"Cannot commit transaction", 256);
         return MigrationResult::FAILED;
      }

      nxlog_debug_tag(DEBUG_TAG, 6, L"Moved %d records of DCI [%u] from %s_sc_%s to %s_sc_%s (%d records moved by task)",
         count, task->dciId, prefix, sourceClassName, prefix, targetClassName, task->recordsCopied);

      if (!ThrottleHousekeeper())
         return MigrationResult::INTERRUPTED;
   }
}

/**
 * Migrate data for single DCI: move records from tables of all storage classes except target one to the table of
 * target storage class. Data can be in more than one other storage class if DCI changed storage class more than once
 * before migration, or if earlier migration was interrupted.
 */
static MigrationResult MigrateStorageClassData(StorageClassMigrationTask *task, DB_HANDLE hdb)
{
   int maxRecords = ConfigReadInt(L"DBWriter.MaxRecordsPerTransaction", 1000);
   if (maxRecords < 1)
      maxRecords = 1000;
   int64_t cutoffTime = GetStorageClassCutoffTime(task->newClass);

   nxlog_debug_tag(DEBUG_TAG, 4, L"Starting migration of DCI [%u] data to storage class %s", task->dciId, DCObject::getStorageClassName(task->newClass));

   for(int i = 0; i < DC_STORAGE_CLASS_COUNT; i++)
   {
      auto sourceClass = static_cast<DCObjectStorageClass>(i);
      if (sourceClass == task->newClass)
         continue;

      MigrationResult result = MoveRecords(task, hdb, sourceClass, cutoffTime, maxRecords);
      if (result != MigrationResult::COMPLETED)
         return result;
   }
   return MigrationResult::COMPLETED;
}

/**
 * Load pending migration tasks from database
 */
void InitStorageClassMigration()
{
   nxlog_debug_tag(DEBUG_TAG, 1, L"Initializing storage class migration subsystem");

   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();

   // Load pending and running tasks (running tasks may have been interrupted by server restart)
   DB_RESULT hResult = DBSelect(hdb, L"SELECT id,dci_id,dci_type,old_storage_class,new_storage_class,status,create_time,start_time,end_time,last_processed_timestamp,records_copied,error_message FROM dc_storage_class_migrations WHERE status IN ('P','R') ORDER BY id");
   if (hResult != nullptr)
   {
      int count = DBGetNumRows(hResult);
      s_migrationTasksMutex.lock();
      for (int i = 0; i < count; i++)
      {
         auto task = new StorageClassMigrationTask();
         task->id = DBGetFieldULong(hResult, i, 0);
         task->dciId = DBGetFieldULong(hResult, i, 1);

         wchar_t typeStr[2];
         DBGetField(hResult, i, 2, typeStr, 2);
         task->dciType = static_cast<char>(typeStr[0]);

         wchar_t classStr[2];
         DBGetField(hResult, i, 3, classStr, 2);
         task->oldClass = CharToStorageClass(static_cast<char>(classStr[0]));

         DBGetField(hResult, i, 4, classStr, 2);
         task->newClass = CharToStorageClass(static_cast<char>(classStr[0]));

         task->createTime = static_cast<time_t>(DBGetFieldULong(hResult, i, 6));
         task->startTime = static_cast<time_t>(DBGetFieldULong(hResult, i, 7));
         task->endTime = static_cast<time_t>(DBGetFieldULong(hResult, i, 8));
         task->lastProcessedTimestamp = DBGetFieldInt64(hResult, i, 9);
         task->recordsCopied = DBGetFieldLong(hResult, i, 10);
         DBGetField(hResult, i, 11, task->errorMessage, 256);

         // Running tasks are restarted
         task->status = SCM_STATUS_PENDING;

         s_migrationTasks.add(task);
         s_migratingDCIs.put(task->dciId);
         nxlog_debug_tag(DEBUG_TAG, 4, L"Loaded pending migration task %u for DCI [%u] (target storage class %s)",
            task->id, task->dciId, DCObject::getStorageClassName(task->newClass));
      }
      s_migrationTasksMutex.unlock();
      DBFreeResult(hResult);
      nxlog_debug_tag(DEBUG_TAG, 2, L"Loaded %d pending migration tasks", count);
   }

   DBConnectionPoolReleaseConnection(hdb);
}

/**
 * Shutdown storage class migration subsystem. Housekeeper thread should be stopped already.
 */
void ShutdownStorageClassMigration()
{
   nxlog_debug_tag(DEBUG_TAG, 1, L"Shutting down storage class migration subsystem");

   s_migrationTasksMutex.lock();
   s_migrationTasks.clear();
   s_migratingDCIs.clear();
   s_migrationTasksMutex.unlock();
}

/**
 * Check if DCI has pending or running storage class migration task. While migration is pending, collected data of
 * DCI can be stored in tables of more than one storage class.
 */
bool IsStorageClassMigrationPending(uint32_t dciId)
{
   s_migrationTasksMutex.lock();
   bool pending = s_migratingDCIs.contains(dciId);
   s_migrationTasksMutex.unlock();
   return pending;
}

/**
 * Delete sample with given timestamp from TimescaleDB table of given storage class, or from tables of all storage
 * classes if DCI has pending storage class migration
 */
bool DeleteTSDBSample(DB_HANDLE hdb, uint32_t dciId, char dciType, DCObjectStorageClass storageClass, Timestamp timestamp)
{
   const wchar_t *prefix = (dciType == 'I') ? L"idata" : L"tdata";
   bool allClasses = IsStorageClassMigrationPending(dciId);
   wchar_t query[256];
   for(int i = 0; i < DC_STORAGE_CLASS_COUNT; i++)
   {
      auto c = static_cast<DCObjectStorageClass>(i);
      if (!allClasses && (c != storageClass))
         continue;
      nx_swprintf(query, 256, L"DELETE FROM %s_sc_%s WHERE item_id=%u AND %s_timestamp=ms_to_timestamptz(" INT64_FMT L")",
         prefix, DCObject::getStorageClassName(c), dciId, prefix, timestamp.asMilliseconds());
      if (!DBQuery(hdb, query))
         return false;
   }
   return true;
}

/**
 * Queue a new storage class migration task
 */
uint32_t QueueStorageClassMigration(uint32_t dciId, char dciType, DCObjectStorageClass oldClass, DCObjectStorageClass newClass)
{
   nxlog_debug_tag(DEBUG_TAG, 4, L"Queuing storage class migration for DCI [%u] (type=%c) from %s to %s",
      dciId, dciType, DCObject::getStorageClassName(oldClass), DCObject::getStorageClassName(newClass));

   // Pending task moves data from tables of all other storage classes, so only its target has to be changed. Running
   // task keeps its target: data moved by it will be moved again by new task.
   uint32_t existingTaskId = 0;
   s_migrationTasksMutex.lock();
   for (int i = 0; i < s_migrationTasks.size(); i++)
   {
      StorageClassMigrationTask *task = s_migrationTasks.get(i);
      if ((task->dciId == dciId) && (task->dciType == dciType) && (task->status == SCM_STATUS_PENDING))
      {
         task->newClass = newClass;
         existingTaskId = task->id;
         break;
      }
   }
   s_migrationTasksMutex.unlock();

   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();

   wchar_t newClassStr[2];
   newClassStr[0] = StorageClassToChar(newClass);
   newClassStr[1] = 0;

   if (existingTaskId != 0)
   {
      DB_STATEMENT hStmt = DBPrepare(hdb, L"UPDATE dc_storage_class_migrations SET new_storage_class=? WHERE id=?");
      if (hStmt != nullptr)
      {
         DBBind(hStmt, 1, DB_SQLTYPE_VARCHAR, newClassStr, DB_BIND_STATIC);
         DBBind(hStmt, 2, DB_SQLTYPE_INTEGER, existingTaskId);
         DBExecute(hStmt);
         DBFreeStatement(hStmt);
      }
      DBConnectionPoolReleaseConnection(hdb);
      nxlog_debug_tag(DEBUG_TAG, 4, L"Updated existing migration task %u for DCI [%u] to new target storage class %s",
         existingTaskId, dciId, DCObject::getStorageClassName(newClass));
      return existingTaskId;
   }

   uint32_t taskId = CreateUniqueId(IDG_SC_MIGRATION_TASK);
   time_t now = time(nullptr);

   DB_STATEMENT hStmt = DBPrepare(hdb, L"INSERT INTO dc_storage_class_migrations (id,dci_id,dci_type,old_storage_class,new_storage_class,status,create_time,start_time,end_time,last_processed_timestamp,records_copied,error_message) VALUES (?,?,?,?,?,?,?,0,0,0,0,'')");
   if (hStmt != nullptr)
   {
      wchar_t typeStr[2], oldClassStr[2], statusStr[2];
      typeStr[0] = dciType;
      typeStr[1] = 0;
      oldClassStr[0] = StorageClassToChar(oldClass);
      oldClassStr[1] = 0;
      statusStr[0] = SCM_STATUS_PENDING;
      statusStr[1] = 0;

      DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, taskId);
      DBBind(hStmt, 2, DB_SQLTYPE_INTEGER, dciId);
      DBBind(hStmt, 3, DB_SQLTYPE_VARCHAR, typeStr, DB_BIND_STATIC);
      DBBind(hStmt, 4, DB_SQLTYPE_VARCHAR, oldClassStr, DB_BIND_STATIC);
      DBBind(hStmt, 5, DB_SQLTYPE_VARCHAR, newClassStr, DB_BIND_STATIC);
      DBBind(hStmt, 6, DB_SQLTYPE_VARCHAR, statusStr, DB_BIND_STATIC);
      DBBind(hStmt, 7, DB_SQLTYPE_INTEGER, static_cast<uint32_t>(now));

      if (DBExecute(hStmt))
      {
         auto task = new StorageClassMigrationTask();
         task->id = taskId;
         task->dciId = dciId;
         task->dciType = dciType;
         task->oldClass = oldClass;
         task->newClass = newClass;
         task->status = SCM_STATUS_PENDING;
         task->createTime = now;
         task->startTime = 0;
         task->endTime = 0;
         task->lastProcessedTimestamp = 0;
         task->recordsCopied = 0;
         task->errorMessage[0] = 0;

         s_migrationTasksMutex.lock();
         s_migrationTasks.add(task);
         s_migratingDCIs.put(dciId);
         s_migrationTasksMutex.unlock();

         nxlog_debug_tag(DEBUG_TAG, 4, L"Created migration task %u for DCI [%u]", taskId, dciId);
      }
      else
      {
         taskId = 0;
         nxlog_debug_tag(DEBUG_TAG, 3, L"Failed to insert migration task for DCI [%u]", dciId);
      }
      DBFreeStatement(hStmt);
   }
   else
   {
      taskId = 0;
   }

   DBConnectionPoolReleaseConnection(hdb);
   return taskId;
}

/**
 * Process pending storage class migrations (called by housekeeper). Tasks queued while migrations are processed are
 * left for next housekeeper run.
 */
void ProcessStorageClassMigrations()
{
   IntegerArray<uint32_t> taskIds;
   s_migrationTasksMutex.lock();
   for (int i = 0; i < s_migrationTasks.size(); i++)
   {
      StorageClassMigrationTask *task = s_migrationTasks.get(i);
      if (task->status == SCM_STATUS_PENDING)
         taskIds.add(task->id);
   }
   s_migrationTasksMutex.unlock();

   if (taskIds.isEmpty())
   {
      nxlog_debug_tag(DEBUG_TAG, 5, L"No pending storage class migrations");
      return;
   }

   nxlog_debug_tag(DEBUG_TAG, 3, L"Processing %d pending storage class migrations", taskIds.size());

   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();

   int completed = 0;
   for(int i = 0; i < taskIds.size(); i++)
   {
      // Tasks are removed from the list only by this function (and on shutdown after housekeeper is stopped), and
      // running task is not changed by other threads, so it can be used without lock
      StorageClassMigrationTask *task = nullptr;
      s_migrationTasksMutex.lock();
      for(int j = 0; j < s_migrationTasks.size(); j++)
      {
         StorageClassMigrationTask *t = s_migrationTasks.get(j);
         if (t->id == taskIds.get(i))
         {
            task = t;
            task->status = SCM_STATUS_RUNNING;
            task->startTime = time(nullptr);
            task->errorMessage[0] = 0;
            break;
         }
      }
      s_migrationTasksMutex.unlock();

      if (task == nullptr)
         continue;

      nxlog_debug_tag(DEBUG_TAG, 3, L"Processing migration task %u for DCI [%u]", task->id, task->dciId);
      UpdateMigrationProgress(hdb, task);

      MigrationResult result = MigrateStorageClassData(task, hdb);

      s_migrationTasksMutex.lock();
      if (result == MigrationResult::COMPLETED)
      {
         task->status = SCM_STATUS_COMPLETED;
         task->endTime = time(nullptr);
      }
      else
      {
         task->status = SCM_STATUS_PENDING;
      }
      s_migrationTasksMutex.unlock();

      UpdateMigrationProgress(hdb, task);

      if (result == MigrationResult::COMPLETED)
      {
         nxlog_debug_tag(DEBUG_TAG, 3, L"Migration task %u completed successfully (%d records moved)", task->id, task->recordsCopied);
         s_migrationTasksMutex.lock();
         s_migratingDCIs.remove(task->dciId);
         for (int j = 0; j < s_migrationTasks.size(); j++)
         {
            if (s_migrationTasks.get(j) == task)
            {
               s_migrationTasks.remove(j);
               break;
            }
         }
         s_migrationTasksMutex.unlock();
         completed++;
      }
      else if (result == MigrationResult::FAILED)
      {
         nxlog_write_tag(NXLOG_WARNING, DEBUG_TAG, L"Migration of collected data of DCI [%u] to storage class %s failed (%s), will retry on next housekeeper run",
            task->dciId, DCObject::getStorageClassName(task->newClass), task->errorMessage);
      }
      else
      {
         nxlog_debug_tag(DEBUG_TAG, 3, L"Storage class migration processing interrupted");
         break;
      }
   }

   DBConnectionPoolReleaseConnection(hdb);

   nxlog_debug_tag(DEBUG_TAG, 3, L"Storage class migration processing completed (%d of %d tasks completed)", completed, taskIds.size());
}
