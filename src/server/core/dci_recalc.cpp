/*
** NetXMS - Network Management System
** Copyright (C) 2003-2025 Victor Kirhenshtein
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
** File: dci_recalc.cpp
**/

#include "nxcore.h"
#include <nxtask.h>

/**
 * Recalculate DCI values
 */
bool RecalculateDCIValues(DataCollectionTarget *object, DCItem *dci, BackgroundTask *task)
{
   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();

   // With TimescaleDB, third column of the result is storage class of the record. While storage class migration is
   // pending, records of DCI can be in tables of more than one storage class, and each record is updated in its own table.
   bool tsdb = (g_flags & AF_SINGLE_TABLE_PERF_DATA) && (g_dbSyntax == DB_SYNTAX_TSDB);
   bool allStorageClasses = tsdb && IsStorageClassMigrationPending(dci->getId());
   DCObjectStorageClass currentStorageClass = dci->getStorageClass();

   StringBuffer query;
   if (tsdb)
   {
      query.append(L"SELECT timestamptz_to_ms(idata_timestamp),raw_value,sc FROM (");
      bool first = true;
      for(int c = 0; c < DC_STORAGE_CLASS_COUNT; c++)
      {
         if (!allStorageClasses && (static_cast<DCObjectStorageClass>(c) != currentStorageClass))
            continue;
         if (!first)
            query.append(L" UNION ALL ");
         query.append(L"SELECT idata_timestamp,raw_value,");
         query.append(c);
         query.append(L" AS sc FROM idata_sc_");
         query.append(DCObject::getStorageClassName(static_cast<DCObjectStorageClass>(c)));
         query.append(L" WHERE item_id=");
         query.append(dci->getId());
         first = false;
      }
      query.append(L") d ORDER BY idata_timestamp");
   }
   else if (g_flags & AF_SINGLE_TABLE_PERF_DATA)
   {
      query.appendFormattedString(L"SELECT idata_timestamp,raw_value FROM idata WHERE item_id=%u ORDER BY idata_timestamp", dci->getId());
   }
   else if (object->hasV5IdataTable())
   {
      query.appendFormattedString(L"SELECT idata_timestamp,raw_value FROM "
               L"(SELECT idata_timestamp,raw_value FROM idata_%u WHERE item_id=%u "
               L"UNION ALL SELECT %s,raw_value FROM idata_v5_%u WHERE item_id=%u) d "
               L"ORDER BY idata_timestamp",
               object->getId(), dci->getId(), V5TimestampToMs(false), object->getId(), dci->getId());
   }
   else
   {
      query.appendFormattedString(L"SELECT idata_timestamp,raw_value FROM idata_%u WHERE item_id=%u ORDER BY idata_timestamp", object->getId(), dci->getId());
   }
   DB_RESULT hResult = DBSelect(hdb, query);
   if (hResult == nullptr)
   {
      DBConnectionPoolReleaseConnection(hdb);
      return false;
   }

   bool success = true;
   int count = DBGetNumRows(hResult);
   if (count > 0)
   {
      // Update statements, one per storage class with TimescaleDB
      DB_STATEMENT statements[DC_STORAGE_CLASS_COUNT];
      memset(statements, 0, sizeof(statements));
      if (tsdb)
      {
         for(int c = 0; success && (c < DC_STORAGE_CLASS_COUNT); c++)
         {
            if (!allStorageClasses && (static_cast<DCObjectStorageClass>(c) != currentStorageClass))
               continue;
            wchar_t updateQuery[256];
            nx_swprintf(updateQuery, 256, L"UPDATE idata_sc_%s SET idata_value=? WHERE item_id=? AND idata_timestamp=ms_to_timestamptz(?)",
                     DCObject::getStorageClassName(static_cast<DCObjectStorageClass>(c)));
            statements[c] = DBPrepare(hdb, updateQuery);
            success = (statements[c] != nullptr);
         }
      }
      else if (g_flags & AF_SINGLE_TABLE_PERF_DATA)
      {
         statements[0] = DBPrepare(hdb, L"UPDATE idata SET idata_value=? WHERE item_id=? AND idata_timestamp=?");
         success = (statements[0] != nullptr);
      }
      else
      {
         wchar_t updateQuery[256];
         nx_swprintf(updateQuery, 256, L"UPDATE idata_%u SET idata_value=? WHERE item_id=? AND idata_timestamp=?", object->getId());
         statements[0] = DBPrepare(hdb, updateQuery);
         success = (statements[0] != nullptr);
      }

      if (success)
      {
         dci->prepareForRecalc();
         DBBegin(hdb);
         for(int i = 0; i < count; i++)
         {
            Timestamp timestamp = DBGetFieldTimestamp(hResult, i, 0);
            ItemValue value(hResult, i, 1, timestamp, false);
            dci->recalculateValue(value);

            DB_STATEMENT hStmt = statements[0];
            if (tsdb)
            {
               int32_t c = DBGetFieldInt32(hResult, i, 2);
               hStmt = ((c >= 0) && (c < DC_STORAGE_CLASS_COUNT)) ? statements[c] : nullptr;
               if (hStmt == nullptr)
                  continue;
            }

            DBBind(hStmt, 1, DB_SQLTYPE_VARCHAR, value.getString(), DB_BIND_STATIC);
            DBBind(hStmt, 2, DB_SQLTYPE_INTEGER, dci->getId());
            DBBind(hStmt, 3, DB_SQLTYPE_BIGINT, value.getTimeStamp());
            DBExecute(hStmt);

            if (i % 10 == 0)
            {
               task->markProgress(i * 100 / count);
            }

            if (i % 1000 == 0)
            {
               DBCommit(hdb);
               DBBegin(hdb);
            }
         }
         DBCommit(hdb);
      }

      for(int c = 0; c < DC_STORAGE_CLASS_COUNT; c++)
         if (statements[c] != nullptr)
            DBFreeStatement(statements[c]);
   }

   DBFreeResult(hResult);
   DBConnectionPoolReleaseConnection(hdb);

   if (success)
   {
      object->reloadDCItemCache(dci->getId());
      task->markProgress(100);
   }
   return success;
}
