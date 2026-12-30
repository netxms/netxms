/*
** NetXMS - Network Management System
** Copyright (C) 2026 Raden Solutions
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
** File: dci_aggregation.cpp
**
** Tests for daily rollup of collected DCI data.
**
**/

#include <nms_common.h>
#include <nms_util.h>
#include <nxcpapi.h>
#include <nms_core.h>
#include <testtools.h>

#define ONE_HOUR_MS  _LL(3600000)
#define ONE_DAY_MS   _LL(86400000)

/**
 * Create DCI with given polling interval
 */
static shared_ptr<DCItem> CreateItem(const shared_ptr<DataCollectionOwner>& owner, const wchar_t *name, const wchar_t *pollingInterval)
{
   DCItem *dci = new DCItem(CreateUniqueId(IDG_ITEM), name, DS_INTERNAL, DCI_DT_INT, DC_POLLING_SCHEDULE_CUSTOM, pollingInterval,
         DC_RETENTION_POLICY, nullptr, owner, name);
   dci->setStatus(ITEM_STATUS_DISABLED, false);   // Only values inserted by the test should be present
   AssertTrue(owner->addDCObject(dci));
   return static_pointer_cast<DCItem>(owner->getDCObjectById(dci->getId(), 0));
}

/**
 * Add raw values for one day: 24 hourly samples with values base, base + 1, ..., base + 23
 */
static void AddRawValues(DB_HANDLE hdb, uint32_t ownerId, uint32_t dciId, int64_t day, int base)
{
   for(int i = 0; i < 24; i++)
   {
      wchar_t query[256];
      nx_swprintf(query, 256, L"INSERT INTO idata_%u (item_id,idata_timestamp,idata_value,raw_value) VALUES (%u," INT64_FMT L",'%d','%d')",
            ownerId, dciId, day + i * ONE_HOUR_MS, base + i, base + i);
      AssertTrue(DBQuery(hdb, query));
   }
}

/**
 * Get number of daily rows for given DCI
 */
static int GetDailyRowCount(DB_HANDLE hdb, uint32_t ownerId, uint32_t dciId)
{
   wchar_t query[256];
   nx_swprintf(query, 256, L"SELECT count(*) FROM idata_1d_%u WHERE item_id=%u", ownerId, dciId);
   DB_RESULT hResult = DBSelect(hdb, query);
   AssertNotNull(hResult);
   int count = DBGetFieldLong(hResult, 0, 0);
   DBFreeResult(hResult);
   return count;
}

/**
 * Check daily row built from full set of values added by AddRawValues
 */
static void CheckDailyRow(DB_HANDLE hdb, uint32_t ownerId, uint32_t dciId, int64_t day, int base)
{
   wchar_t query[256];
   nx_swprintf(query, 256, L"SELECT min_value,max_value,avg_value,sample_count FROM idata_1d_%u WHERE item_id=%u AND bucket_start=" INT64_FMT,
         ownerId, dciId, day);
   DB_RESULT hResult = DBSelect(hdb, query);
   AssertNotNull(hResult);
   AssertEquals(DBGetNumRows(hResult), 1);
   AssertTrue(fabs(DBGetFieldDouble(hResult, 0, 0) - base) < 0.001);
   AssertTrue(fabs(DBGetFieldDouble(hResult, 0, 1) - (base + 23)) < 0.001);
   AssertTrue(fabs(DBGetFieldDouble(hResult, 0, 2) - (base + 11.5)) < 0.001);
   AssertEquals(DBGetFieldLong(hResult, 0, 3), 24);
   DBFreeResult(hResult);
}

/**
 * Test daily rollup of DCIs that are not eligible for hourly aggregation
 */
void TestDCIAggregation()
{
   // Rollup is not used on TimescaleDB and is not supported with single table for performance data
   if ((g_dbSyntax == DB_SYNTAX_TSDB) || (g_flags & AF_SINGLE_TABLE_PERF_DATA))
      return;

   AssertTrue(ConfigWriteInt(L"DataCollection.Aggregation.Enabled", 1, true));
   AssertTrue(ConfigReadBoolean(L"DataCollection.Aggregation.Enabled", false));

   shared_ptr<Collector> owner = make_shared<Collector>(L"dci-aggregation-test");
   NetObjInsert(owner, true, false);
   uint32_t ownerId = owner->getId();

   shared_ptr<DCItem> slowItem = CreateItem(owner, L"Test.Slow", L"3600");
   shared_ptr<DCItem> fastItem = CreateItem(owner, L"Test.Fast", L"60");
   uint32_t slowId = slowItem->getId();
   uint32_t fastId = fastItem->getId();

   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();

   // Last day with data is always closed, even when test runs at midnight
   int64_t now = GetCurrentTimeMs();
   int64_t lastDay = now / ONE_DAY_MS * ONE_DAY_MS - 2 * ONE_DAY_MS;
   for(int i = 0; i < 20; i++)
      AddRawValues(hdb, ownerId, slowId, lastDay - i * ONE_DAY_MS, i * 100);
   AddRawValues(hdb, ownerId, fastId, lastDay, 0);

   StartTest(L"DCI aggregation - daily rollup from raw data");
   DailyDataAggregationRollup(nullptr);
   AssertTrue((owner->getRuntimeFlags() & ODF_HAS_IDATA_1D_TABLE) != 0);
   AssertFalse((owner->getRuntimeFlags() & ODF_HAS_IDATA_1H_TABLE) != 0);
   AssertEquals(GetDailyRowCount(hdb, ownerId, slowId), 20);
   for(int i = 0; i < 20; i++)
      CheckDailyRow(hdb, ownerId, slowId, lastDay - i * ONE_DAY_MS, i * 100);
   AssertEquals(GetDailyRowCount(hdb, ownerId, fastId), 0);   // Should be built only from hourly aggregates
   AssertEquals(static_cast<int>(ResolveDciTier(DCI_TIER_AUTO, *slowItem, DCO_TYPE_ITEM, now - 30 * ONE_DAY_MS, now, owner->getRuntimeFlags(), 100)),
         static_cast<int>(DCI_TIER_DAILY));
   EndTest();

   StartTest(L"DCI aggregation - daily rollup after raw data cleanup");
   wchar_t query[256];
   nx_swprintf(query, 256, L"DELETE FROM idata_%u WHERE item_id=%u AND idata_timestamp<" INT64_FMT,
         ownerId, slowId, lastDay - 3 * ONE_DAY_MS + 12 * ONE_HOUR_MS);
   AssertTrue(DBQuery(hdb, query));
   nx_swprintf(query, 256, L"DELETE FROM idata_%u WHERE item_id=%u AND idata_timestamp>=" INT64_FMT,
         ownerId, slowId, lastDay);
   AssertTrue(DBQuery(hdb, query));
   AddRawValues(hdb, ownerId, slowId, lastDay, 5000);
   DailyDataAggregationRollup(nullptr);
   AssertEquals(GetDailyRowCount(hdb, ownerId, slowId), 20);
   CheckDailyRow(hdb, ownerId, slowId, lastDay, 5000);   // Changed raw data within safety window
   for(int i = 1; i < 20; i++)
      CheckDailyRow(hdb, ownerId, slowId, lastDay - i * ONE_DAY_MS, i * 100);   // Includes partially deleted day
   EndTest();

   StartTest(L"DCI aggregation - daily rollup from hourly data");
   nx_swprintf(query, 256, L"UPDATE items SET aggregation_watermark=" INT64_FMT L" WHERE item_id=%u", lastDay, fastId);
   AssertTrue(DBQuery(hdb, query));
   AssertTrue(fastItem->setInitialAggregationWatermark(lastDay));
   HourlyDataAggregationRollup(nullptr);
   AssertTrue((owner->getRuntimeFlags() & ODF_HAS_IDATA_1H_TABLE) != 0);
   DailyDataAggregationRollup(nullptr);
   AssertEquals(GetDailyRowCount(hdb, ownerId, fastId), 1);
   CheckDailyRow(hdb, ownerId, fastId, lastDay, 0);
   AssertEquals(GetDailyRowCount(hdb, ownerId, slowId), 20);
   EndTest();

   DBConnectionPoolReleaseConnection(hdb);
   owner->deleteObject();
   AssertTrue(ConfigWriteInt(L"DataCollection.Aggregation.Enabled", 0, true));
}
