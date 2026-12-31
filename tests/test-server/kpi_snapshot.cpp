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
** File: kpi_snapshot.cpp
**
** Tests for annual snapshots: conditions of freeze, automatic freeze, supersede chain, immutability of
** stored content, stale state, lock on declarations of a frozen year, and retention after facility is deleted.
**
**/

#include <nms_common.h>
#include <nms_util.h>
#include <nxcpapi.h>
#include <nms_core.h>
#include <testtools.h>
#include "kpi_test_session.h"
#include <netxms-version.h>
#include <cmath>

/**
 * Run server console command and return its output
 */
static String RunConsoleCommand(const wchar_t *command)
{
   StringBufferConsole console;
   ProcessConsoleCommand(command, &console);
   return String(console.getOutput());
}

/**
 * Check that output of console command contains given text
 */
static bool OutputContains(const wchar_t *command, const wchar_t *text)
{
   return wcsstr(RunConsoleCommand(command), text) != nullptr;
}

/**
 * Get facility-local day ("YYYY-MM-DD") from element of JSON object as YYYYMMDD; 0 if element is not a valid day
 */
static int32_t JsonDay(json_t *json, const char *key)
{
   int32_t day;
   return KpiDayFromJson(json, key, &day) ? day : 0;
}

/**
 * Get first field of first row of query result as number
 */
static int QueryNumber(const wchar_t *query)
{
   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
   DB_RESULT hResult = DBSelect(hdb, query);
   AssertNotNull(hResult);
   int count = DBGetFieldLong(hResult, 0, 0);
   DBFreeResult(hResult);
   DBConnectionPoolReleaseConnection(hdb);
   return count;
}

/**
 * Get number of rows of given facility in given table
 */
static int CountRows(const wchar_t *table, uint32_t facilityId)
{
   wchar_t query[256];
   nx_swprintf(query, 256, L"SELECT count(*) FROM %s WHERE facility_id=%u", table, facilityId);
   return QueryNumber(query);
}

/**
 * Wait until given number of events of given code from given facility is in event log; returns number found
 */
static int WaitForEvents(uint32_t facilityId, uint32_t eventCode, int expectedCount)
{
   wchar_t query[256];
   nx_swprintf(query, 256, L"SELECT count(*) FROM event_log WHERE event_source=%u AND event_code=%u", facilityId, eventCode);
   int count = 0;
   for(int i = 0; (i < 300) && (count < expectedCount); i++)
   {
      ThreadSleepMs(100);
      count = QueryNumber(query);
   }
   return count;
}

/**
 * Create tagged DCI on facility. Returns DCI ID.
 */
static uint32_t CreateItem(const shared_ptr<Facility>& facility, const wchar_t *tag, const wchar_t *unit)
{
   DCItem *dci = new DCItem(CreateUniqueId(IDG_ITEM), L"Dummy", DS_INTERNAL, DCI_DT_FLOAT, DC_POLLING_SCHEDULE_DEFAULT, nullptr,
         DC_RETENTION_POLICY, nullptr, facility, tag, tag);
   dci->setUnitName(unit);
   dci->setStatus(ITEM_STATUS_DISABLED, false);
   uint32_t id = dci->getId();
   AssertTrue(facility->addDCObject(dci));
   return id;
}

/**
 * Write records of one day: IT energy of 40 kWh and total energy of 50 kWh
 */
static void WriteDay(uint32_t facilityId, int32_t day, KpiDayState state, const std::vector<ComputationDiagnostic>& diagnostics = std::vector<ComputationDiagnostic>())
{
   KpiDailyRecord records[ENERGY_COMPONENT_COUNT];
   for(int i = 0; i < ENERGY_COMPONENT_COUNT; i++)
   {
      KpiDailyRecord *r = &records[i];
      r->facilityId = facilityId;
      r->day = day;
      r->component = static_cast<EnergyComponent>(i);
      r->value = (r->component == EnergyComponent::EIT) ? 40 : ((r->component == EnergyComponent::EDC_GROSS) ? 50 : 0);
      r->attributes = SampleAttributes();
      r->attributes.methodId = 7;
      r->state = state;
      r->basis.lowest = (i == 0) ? 2 : -1;
      memset(r->basis.share, 0, sizeof(r->basis.share));
      if (i == 0)
         r->basis.share[2] = 1;
      strcpy(r->inputDigest, "snapshot-test");
      r->computedAt = 1770000000;
   }
   AssertTrue(WriteKpiDailyRecords(records, diagnostics));
}

/**
 * Read content of snapshot
 */
static char *ReadContent(uint32_t id, KpiSnapshotInfo *info)
{
   char *content = nullptr;
   AssertTrue(ReadKpiSnapshot(id, info, &content));
   AssertNotNull(content);
   return content;
}

/**
 * Test annual snapshots
 */
void TestKpiSnapshots()
{
   StartTest(L"KPI snapshots - conditions of freeze");

   json_t *attributes = json_pack("{s:s}", "providerId", "kpidirect");
   shared_ptr<Facility> facility = make_shared<Facility>(L"kpi-snapshot-facility", attributes);
   json_decref(attributes);
   NetObjInsert(facility, true, false);
   uint32_t facilityId = facility->getId();
   AssertEquals(facility->setTimeZone(L"UTC", L"UTC0"), RCC_SUCCESS);

   // Binding and rejected candidate (water input cannot be measured in kW)
   uint32_t waterDciId = CreateItem(facility, L"eed.win", L"m3");
   uint32_t rejectedDciId = CreateItem(facility, L"eed.win", L"kW");

   // In operation from December 1, 2024, so reporting year 2024 has 31 days
   AssertEquals(SetFacilityDeclaration(*facility, L"entryIntoOperation", 20200101, L"2024-12", nullptr), RCC_SUCCESS);
   AssertEquals(SetFacilityDeclaration(*facility, L"goGranularity", 20200101, L"ANNUAL", nullptr), RCC_SUCCESS);

   uint32_t id = 0;
   KpiSnapshotStatus status;
   AssertEquals(FreezeKpiSnapshot(*facility, 2024, nullptr, nullptr, &id), RCC_INCOMPATIBLE_OPERATION);   // no records
   AssertTrue(GetKpiSnapshotStatus(*facility, 2024, &status));
   AssertTrue(status.state == KpiSnapshotState::BLOCKED);
   AssertEquals(status.firstUnsettledDay, 20241201);
   AssertEquals(FreezeKpiSnapshot(*facility, 2023, nullptr, nullptr, &id), RCC_INCOMPATIBLE_OPERATION);   // before entry into operation
   AssertTrue(GetKpiSnapshotStatus(*facility, 2023, &status));
   AssertTrue(status.state == KpiSnapshotState::BLOCKED);
   AssertEquals(status.firstUnsettledDay, 0);
   AssertEquals(FreezeKpiSnapshot(*facility, 24, nullptr, nullptr, &id), RCC_INVALID_ARGUMENT);

   // Day with diagnostic of the provider
   ComputationDiagnostic diagnostic;
   diagnostic.component = static_cast<int16_t>(EnergyComponent::EIT);
   diagnostic.dciId = 0;
   diagnostic.code = ComputationDiagnosticCode::PROXY_USED;
   diagnostic.from = 0;
   diagnostic.to = 0;
   diagnostic.detail = 5;
   WriteDay(facilityId, 20241220, KpiDayState::SETTLED, std::vector<ComputationDiagnostic>(1, diagnostic));

   for(int32_t day = 20241201; day <= 20241231; day++)
      if ((day != 20241210) && (day != 20241220))
         WriteDay(facilityId, day, (day == 20241215) ? KpiDayState::PROVISIONAL : KpiDayState::SETTLED);

   AssertEquals(FreezeKpiSnapshot(*facility, 2024, nullptr, nullptr, &id), RCC_INCOMPATIBLE_OPERATION);   // day without records
   AssertTrue(GetKpiSnapshotStatus(*facility, 2024, &status));
   AssertEquals(status.firstUnsettledDay, 20241210);
   WriteDay(facilityId, 20241210, KpiDayState::SETTLED);
   AssertEquals(FreezeKpiSnapshot(*facility, 2024, nullptr, nullptr, &id), RCC_INCOMPATIBLE_OPERATION);   // provisional day
   AssertTrue(GetKpiSnapshotStatus(*facility, 2024, &status));
   AssertTrue(status.state == KpiSnapshotState::BLOCKED);
   AssertEquals(status.firstUnsettledDay, 20241215);

   // December 31 is settled, but automatic freeze does not take a year with a provisional day
   FreezeDueKpiSnapshots();
   AssertEquals(CountRows(L"kpi_annual_snapshots", facilityId), 0);
   AssertEquals(id, static_cast<uint32_t>(0));

   // Facility in design
   shared_ptr<Facility> designFacility = make_shared<Facility>(L"kpi-snapshot-design-facility");
   NetObjInsert(designFacility, true, false);
   AssertEquals(SetFacilityDeclaration(*designFacility, L"entryIntoOperation", 20200101, L"DESIGN:2028", nullptr), RCC_SUCCESS);
   WriteDay(designFacility->getId(), 20241231, KpiDayState::SETTLED);
   AssertEquals(FreezeKpiSnapshot(*designFacility, 2024, nullptr, nullptr, &id), RCC_INCOMPATIBLE_OPERATION);
   AssertTrue(GetKpiSnapshotStatus(*designFacility, 2024, &status));
   AssertTrue(status.state == KpiSnapshotState::BLOCKED);
   AssertEquals(status.firstUnsettledDay, 0);
   EndTest();

   StartTest(L"KPI snapshots - automatic freeze");

   // Power purchase agreement over 2024 (366 days): 31 days of the facility in operation get 310 kWh
   LedgerEntry entry;
   memset(&entry, 0, sizeof(entry));
   entry.kind = LedgerEntryKind::PPA;
   entry.energyType = LedgerEnergyType::RENEWABLE;
   entry.quantity = 3660;
   entry.periodFrom = 20240101;
   entry.periodTo = 20241231;
   entry.assetCommissioned = 20200101;
   wcscpy(entry.justification, L"contract");
   uint32_t entryId = 0;
   AssertEquals(AddKpiLedgerEntry(*facility, entry, nullptr, &entryId), RCC_SUCCESS);

   // Proxy declaration of the year superseded after days were settled, and declaration of another year
   uint32_t proxyId = 0, newProxyId = 0, otherProxyId = 0;
   AssertEquals(AddProxyDeclaration(*facility, L"eed.eit", ProxyKind::ADD, 5, 20241201, 20241231, L"estimate", nullptr, &proxyId), RCC_SUCCESS);
   AssertEquals(SupersedeProxyDeclaration(*facility, proxyId, 6, 20241201, 20241231, L"corrected estimate", nullptr, &newProxyId), RCC_SUCCESS);
   AssertEquals(AddProxyDeclaration(*facility, L"eed.eit", ProxyKind::ADD, 5, 20230101, 20231231, L"old", nullptr, &otherProxyId), RCC_SUCCESS);

   // Set of model parameters superseded after days were settled, one from before the year, and one effective after it
   const std::vector<ModelParameterValue> values = { { L"base_load", 1.5 } };
   uint32_t oldSetId = 0, setId = 0, newSetId = 0, lateSetId = 0;
   AssertEquals(AddModelParameterSet(*facility, L"test-declaring", 0, 20230101, values, L"old fit", nullptr, &oldSetId), RCC_SUCCESS);
   AssertEquals(AddModelParameterSet(*facility, L"test-declaring", 0, 20241231, values, L"fit", nullptr, &setId), RCC_SUCCESS);
   AssertEquals(SupersedeModelParameterSet(*facility, setId, 20241231, { { L"base_load", 2.5 } }, L"corrected fit", nullptr, &newSetId), RCC_SUCCESS);
   AssertEquals(AddModelParameterSet(*facility, L"test-declaring", 0, 20250101, values, L"late fit", nullptr, &lateSetId), RCC_SUCCESS);

   AssertTrue(SettleKpiDay(facilityId, 20241215));
   AssertTrue(GetKpiSnapshotStatus(*facility, 2024, &status));
   AssertTrue(status.state == KpiSnapshotState::NONE);
   AssertEquals(status.firstUnsettledDay, 0);

   FreezeDueKpiSnapshots();
   AssertEquals(CountRows(L"kpi_annual_snapshots", facilityId), 1);
   FreezeDueKpiSnapshots();   // nothing to do on the second run
   AssertEquals(CountRows(L"kpi_annual_snapshots", facilityId), 1);
   AssertEquals(CountRows(L"kpi_annual_snapshots", designFacility->getId()), 0);

   std::vector<KpiSnapshotInfo> snapshots;
   AssertTrue(ReadKpiSnapshots(facilityId, &snapshots));
   AssertEquals(static_cast<int>(snapshots.size()), 1);
   uint32_t id1 = snapshots[0].id;
   AssertTrue(id1 != 0);
   AssertEquals(snapshots[0].facilityId, facilityId);
   AssertEquals(snapshots[0].reportingYear, 2024);
   AssertEquals(snapshots[0].version, 1);
   AssertEquals(snapshots[0].supersedes, static_cast<uint32_t>(0));
   AssertEquals(snapshots[0].setId, L"EED-2026");
   AssertEquals(snapshots[0].frozenBy, static_cast<uint32_t>(0));
   AssertEquals(snapshots[0].reason, L"");
   AssertTrue(snapshots[0].frozenAt >= time(nullptr) - 60);

   AssertTrue(GetKpiSnapshotStatus(*facility, 2024, &status));
   AssertTrue(status.state == KpiSnapshotState::FROZEN);
   AssertEquals(status.snapshotId, id1);
   AssertEquals(status.version, 1);
   AssertFalse(status.stale);
   AssertEquals(WaitForEvents(facilityId, EVENT_KPI_SNAPSHOT_FROZEN, 1), 1);
   EndTest();

   StartTest(L"KPI snapshots - content");

   KpiSnapshotInfo info;
   char *content1 = ReadContent(id1, &info);
   AssertEquals(info.id, id1);
   AssertEquals(info.version, 1);
   json_t *json = json_loads(content1, 0, nullptr);
   AssertNotNull(json);
   AssertEquals(static_cast<int>(json_integer_value(json_object_get(json, "format"))), 4);
   AssertEquals(static_cast<int>(json_integer_value(json_object_get(json, "reportingYear"))), 2024);
   json_t *facilityJson = json_object_get(json, "facility");
   AssertEquals(static_cast<uint32_t>(json_integer_value(json_object_get(facilityJson, "id"))), facilityId);
   AssertTrue(!strcmp(json_string_value(json_object_get(facilityJson, "name")), "kpi-snapshot-facility"));
   AssertTrue(!strcmp(json_string_value(json_object_get(facilityJson, "timeZone")), "UTC"));
   AssertTrue(!strcmp(json_string_value(json_object_get(facilityJson, "timeZoneRule")), "UTC0"));
   AssertTrue(!strcmp(json_string_value(json_object_get(facilityJson, "providerId")), "kpidirect"));
   AssertTrue(!strcmp(json_string_value(json_object_get(json_object_get(json, "server"), "version")), NETXMS_VERSION_STRING_A));
   AssertTrue(json_string_length(json_object_get(json_object_get(json, "server"), "buildTag")) > 0);
   AssertTrue(!strcmp(json_string_value(json_object_get(json_object_get(json, "definitionSet"), "id")), "EED-2026"));
   AssertEquals(static_cast<int>(json_integer_value(json_object_get(json_object_get(json_object_get(json, "definitionSet"), "parameters"), "ncMaxAssetAgeYears"))), 10);

   json_t *window = json_object_get(json, "window");
   AssertEquals(JsonDay(window, "dayFrom"), 20241201);
   AssertEquals(JsonDay(window, "dayTo"), 20241231);
   AssertTrue(fabs(json_real_value(json_object_get(json_object_get(json_object_get(window, "quantities"), "EDC"), "value")) - 1550) < 1e-6);
   AssertTrue(fabs(json_real_value(json_object_get(json_object_get(json_object_get(window, "quantities"), "ERES_PPA"), "value")) - 310) < 1e-6);
   AssertTrue(fabs(json_real_value(json_object_get(json_object_get(json_object_get(window, "kpis"), "PUE"), "value")) - 1.25) < 1e-9);
   AssertTrue(fabs(json_real_value(json_object_get(json_object_get(json_object_get(window, "kpis"), "REF"), "value")) - 0.2) < 1e-9);
   // Window of one month is not one for which rating class is given
   AssertTrue(json_is_false(json_object_get(window, "classApplicable")));
   AssertTrue(json_is_null(json_object_get(window, "pueClass")));
   AssertTrue(json_is_null(json_object_get(window, "wueClass")));

   json_t *days = json_object_get(json, "days");
   AssertEquals(static_cast<int>(json_array_size(days)), 31);
   json_t *day = json_array_get(days, 14);
   AssertEquals(JsonDay(day, "day"), 20241215);
   AssertTrue(!strcmp(json_string_value(json_object_get(day, "state")), "SETTLED"));
   AssertTrue(!strcmp(json_string_value(json_object_get(day, "inputDigest")), "snapshot-test"));
   json_t *eit = json_object_get(json_object_get(day, "components"), "EIT");
   AssertTrue(json_real_value(json_object_get(eit, "value")) == 40);
   AssertEquals(static_cast<int>(json_integer_value(json_object_get(eit, "methodId"))), 7);
   AssertEquals(static_cast<int>(json_integer_value(json_object_get(json_object_get(eit, "basis"), "lowest"))), 2);
   AssertEquals(static_cast<int>(json_object_size(json_object_get(day, "components"))), ENERGY_COMPONENT_COUNT);
   AssertEquals(static_cast<int>(json_array_size(json_object_get(day, "diagnostics"))), 0);
   day = json_array_get(days, 19);
   AssertEquals(JsonDay(day, "day"), 20241220);
   AssertEquals(static_cast<int>(json_array_size(json_object_get(day, "diagnostics"))), 1);
   json_t *diagnosticJson = json_array_get(json_object_get(day, "diagnostics"), 0);
   AssertTrue(!strcmp(json_string_value(json_object_get(diagnosticJson, "code")), "PROXY_USED"));
   AssertTrue(!strcmp(json_string_value(json_object_get(diagnosticJson, "component")), "EIT"));
   AssertTrue(json_real_value(json_object_get(diagnosticJson, "detail")) == 5);

   json_t *bindings = json_object_get(json, "bindings");
   AssertEquals(static_cast<int>(json_array_size(json_object_get(bindings, "valid"))), 1);
   json_t *binding = json_array_get(json_object_get(bindings, "valid"), 0);
   AssertEquals(static_cast<uint32_t>(json_integer_value(json_object_get(binding, "dciId"))), waterDciId);
   AssertTrue(!strcmp(json_string_value(json_object_get(binding, "slot")), "eed.win"));
   AssertTrue(!strcmp(json_string_value(json_object_get(binding, "component")), "WIN"));
   AssertTrue(!strcmp(json_string_value(json_object_get(binding, "role")), "PRIMARY"));
   AssertEquals(static_cast<uint32_t>(json_integer_value(json_object_get(binding, "bindingObjectId"))), facilityId);
   AssertEquals(static_cast<int>(json_array_size(json_object_get(bindings, "rejected"))), 1);
   binding = json_array_get(json_object_get(bindings, "rejected"), 0);
   AssertEquals(static_cast<uint32_t>(json_integer_value(json_object_get(binding, "dciId"))), rejectedDciId);
   AssertTrue(!strcmp(json_string_value(json_object_get(binding, "reason")), "UNIT_SLOT_MISMATCH"));
   AssertEquals(static_cast<int>(json_array_size(json_object_get(bindings, "levels"))), 1);
   AssertTrue(!strcmp(json_string_value(json_object_get(json_array_get(json_object_get(bindings, "levels"), 0), "slot")), "eed.win"));

   AssertTrue(json_is_array(json_object_get(json, "methods")));
   AssertTrue(json_is_array(json_object_get(json, "profile")));
   // Superseded proxy declaration is kept, since settled days may have been computed with it
   json_t *proxies = json_object_get(json, "proxyDeclarations");
   AssertEquals(static_cast<int>(json_array_size(proxies)), 2);
   json_t *proxy = json_array_get(proxies, 0);
   AssertEquals(static_cast<uint32_t>(json_integer_value(json_object_get(proxy, "id"))), proxyId);
   AssertEquals(static_cast<uint32_t>(json_integer_value(json_object_get(proxy, "supersededBy"))), newProxyId);
   AssertTrue(json_object_get_time(proxy, "createdAt") > 0);
   proxy = json_array_get(proxies, 1);
   AssertEquals(static_cast<uint32_t>(json_integer_value(json_object_get(proxy, "id"))), newProxyId);
   AssertEquals(static_cast<uint32_t>(json_integer_value(json_object_get(proxy, "supersededBy"))), static_cast<uint32_t>(0));
   AssertTrue(json_real_value(json_object_get(proxy, "dailyQuantity")) == 6);
   json_t *parameterSets = json_object_get(json, "modelParameterSets");
   AssertEquals(static_cast<int>(json_array_size(parameterSets)), 3);
   json_t *parameterSet = json_array_get(parameterSets, 0);
   AssertEquals(static_cast<uint32_t>(json_integer_value(json_object_get(parameterSet, "id"))), oldSetId);
   AssertTrue(json_is_null(json_object_get(parameterSet, "objectId")));
   parameterSet = json_array_get(parameterSets, 1);
   AssertEquals(static_cast<uint32_t>(json_integer_value(json_object_get(parameterSet, "id"))), setId);
   AssertEquals(static_cast<uint32_t>(json_integer_value(json_object_get(parameterSet, "supersededBy"))), newSetId);
   AssertEquals(json_string_value(json_object_get(parameterSet, "providerId")), "test-declaring");
   AssertTrue(json_real_value(json_object_get(json_object_get(parameterSet, "values"), "base_load")) == 1.5);
   parameterSet = json_array_get(parameterSets, 2);
   AssertEquals(static_cast<uint32_t>(json_integer_value(json_object_get(parameterSet, "id"))), newSetId);
   AssertEquals(static_cast<int64_t>(json_object_get_time(json, "profileAsOf")), static_cast<int64_t>(info.frozenAt));
   AssertEquals(static_cast<int>(json_array_size(json_object_get(json, "declarations"))), 2);

   json_t *ledger = json_object_get(window, "ledger");
   AssertEquals(static_cast<int>(json_array_size(ledger)), 1);
   json_t *contribution = json_array_get(ledger, 0);
   AssertEquals(static_cast<uint32_t>(json_integer_value(json_object_get(json_object_get(contribution, "entry"), "id"))), entryId);
   AssertTrue(json_is_true(json_object_get(contribution, "qualifies")));
   AssertTrue(json_is_true(json_object_get(contribution, "nc")));
   AssertTrue(!strcmp(json_string_value(json_object_get(contribution, "quantity")), "ERES_PPA"));
   AssertTrue(fabs(json_real_value(json_object_get(contribution, "volume")) - 3660) < 1e-6);
   AssertTrue(fabs(json_real_value(json_object_get(contribution, "windowVolume")) - 310) < 1e-6);
   AssertEquals(static_cast<int>(json_integer_value(json_object_get(contribution, "reasonCode"))), 0);
   json_decref(json);
   EndTest();

   StartTest(L"KPI snapshots - ledger counted from entry into operation");

   // Window start as used by the snapshot
   int32_t start;
   AssertTrue(GetKpiWindowStart(*facility, 20240101, 20241231, &start));
   AssertEquals(start, 20241201);
   AssertTrue(GetKpiWindowStart(*facility, 20241210, 20241231, &start));
   AssertEquals(start, 20241210);
   AssertTrue(GetKpiWindowStart(*facility, 20240101, 20241130, &start));   // enters operation after the window
   AssertEquals(start, 0);
   AssertTrue(GetKpiWindowStart(*designFacility, 20240101, 20241231, &start));
   AssertEquals(start, 0);

   // Ledger of the year counted from entry into operation, as in the snapshot (31 of 366 days)
   LedgerTotals totals;
   std::vector<LedgerContribution> contributions;
   AssertTrue(ReadKpiLedgerContributions(facilityId, 20241201, 20241231, *DefaultDefinitionSet(2024), &totals, &contributions));
   AssertEquals(static_cast<int>(contributions.size()), 1);
   AssertTrue(fabs(contributions[0].qualification.volume - 3660) < 1e-6);
   AssertTrue(fabs(totals.eresPpa - 310) < 1e-6);

   // Gap map of November 16 to December 15 counts only 15 days in operation
   json_t *map = BuildGapMap(*facility, 1731715200, 1734307200, 0);
   AssertNotNull(map);
   json_t *mapLedger = json_object_get(map, "ledger");
   AssertEquals(static_cast<int>(json_array_size(mapLedger)), 1);
   AssertTrue(fabs(json_real_value(json_object_get(json_array_get(mapLedger, 0), "windowVolume")) - 150) < 1e-6);
   json_decref(map);

   // Gap map of days before entry into operation has no ledger entries
   map = BuildGapMap(*facility, 1730419200, 1731283200, 0);
   AssertNotNull(map);
   AssertEquals(static_cast<int>(json_array_size(json_object_get(map, "ledger"))), 0);
   json_decref(map);
   EndTest();

   StartTest(L"KPI snapshots - console lists filtered by year");
   wchar_t command[128];
   nx_swprintf(command, 128, L"kpi snapshot list %u 2024", facilityId);
   AssertTrue(OutputContains(command, L"for year 2024"));
   AssertFalse(OutputContains(command, L"No snapshots"));
   nx_swprintf(command, 128, L"kpi snapshot list %u 2023", facilityId);
   AssertTrue(OutputContains(command, L"No snapshots"));
   nx_swprintf(command, 128, L"kpi snapshot list %u", facilityId);
   AssertFalse(OutputContains(command, L"No snapshots"));
   nx_swprintf(command, 128, L"kpi snapshot list %u 24", facilityId);
   AssertTrue(OutputContains(command, L"Invalid or missing reporting year"));

   nx_swprintf(command, 128, L"kpi ledger list %u 2024", facilityId);
   AssertTrue(OutputContains(command, L"entries covering days of year 2024"));
   AssertFalse(OutputContains(command, L"No ledger entries"));
   nx_swprintf(command, 128, L"kpi ledger list %u 2025", facilityId);
   AssertTrue(OutputContains(command, L"No ledger entries"));
   nx_swprintf(command, 128, L"kpi ledger list %u", facilityId);
   AssertFalse(OutputContains(command, L"No ledger entries"));
   nx_swprintf(command, 128, L"kpi ledger list %u x", facilityId);
   AssertTrue(OutputContains(command, L"Invalid or missing reporting year"));
   EndTest();

   StartTest(L"KPI snapshots - changes after freeze");

   // Times of changes are compared with time of freeze in seconds
   ThreadSleepMs(1100);

   // Declaration in effect in the frozen year cannot be replaced; new value from another day can be declared
   AssertEquals(SetFacilityDeclaration(*facility, L"goGranularity", 20200101, L"MONTHLY", nullptr), RCC_INCOMPATIBLE_OPERATION);
   MutableString granularity;
   AssertTrue(GetFacilityDeclaration(*facility, L"goGranularity", 20241231, &granularity));
   AssertTrue(granularity.equals(L"ANNUAL"));
   AssertEquals(SetFacilityDeclaration(*facility, L"entryIntoOperation", 20200101, L"2024-11", nullptr), RCC_INCOMPATIBLE_OPERATION);
   AssertEquals(SetFacilityDeclaration(*facility, L"reportedName", 20200101, L"Snapshot DC", nullptr), RCC_SUCCESS);   // new record
   AssertEquals(SetFacilityDeclaration(*facility, L"reportedName", 20200101, L"Snapshot DC 1", nullptr), RCC_INCOMPATIBLE_OPERATION);
   AssertEquals(SetFacilityDeclaration(*facility, L"dcType", 20250101, L"colocation", nullptr), RCC_SUCCESS);   // effective after the frozen year
   AssertEquals(SetFacilityDeclaration(*facility, L"dcType", 20250101, L"enterprise", nullptr), RCC_SUCCESS);
   AssertTrue(GetKpiSnapshotStatus(*facility, 2024, &status));
   AssertTrue(status.state == KpiSnapshotState::FROZEN);
   AssertTrue(status.stale);   // declaration effective in the year was made

   // Declaration of the design facility is not locked
   AssertEquals(SetFacilityDeclaration(*designFacility, L"entryIntoOperation", 20200101, L"DESIGN:2029", nullptr), RCC_SUCCESS);

   // Correction of the ledger
   entry.quantity = 7320;
   wcscpy(entry.justification, L"final invoice");
   uint32_t newEntryId = 0;
   AssertEquals(SupersedeKpiLedgerEntry(*facility, entryId, entry, nullptr, &newEntryId), RCC_SUCCESS);

   // Automatic freeze never supersedes, stored snapshot is not changed
   FreezeDueKpiSnapshots();
   AssertEquals(CountRows(L"kpi_annual_snapshots", facilityId), 1);
   char *content = ReadContent(id1, &info);
   AssertTrue(!strcmp(content, content1));
   MemFree(content);
   EndTest();

   StartTest(L"KPI snapshots - supersede");

   uint32_t id2 = 0;
   AssertEquals(FreezeKpiSnapshot(*facility, 2024, nullptr, nullptr, &id2), RCC_INVALID_ARGUMENT);   // reason is mandatory
   AssertEquals(FreezeKpiSnapshot(*facility, 2024, L"   ", nullptr, &id2), RCC_INVALID_ARGUMENT);
   AssertEquals(id2, static_cast<uint32_t>(0));
   KpiTestSession session(1, L"admin");
   AssertEquals(FreezeKpiSnapshot(*facility, 2024, L"  ledger corrected by final invoice ", &session, &id2), RCC_SUCCESS);
   AssertTrue(id2 > id1);

   AssertTrue(ReadKpiSnapshots(facilityId, &snapshots));
   AssertEquals(static_cast<int>(snapshots.size()), 2);
   AssertEquals(snapshots[0].id, id1);
   AssertEquals(snapshots[1].id, id2);
   AssertEquals(snapshots[1].version, 2);
   AssertEquals(snapshots[1].supersedes, id1);
   AssertEquals(snapshots[1].reason, L"ledger corrected by final invoice");
   AssertEquals(snapshots[0].frozenBy, 0u);
   AssertEquals(snapshots[1].frozenBy, 1u);

   AssertTrue(GetKpiSnapshotStatus(*facility, 2024, &status));
   AssertTrue(status.state == KpiSnapshotState::FROZEN);
   AssertEquals(status.snapshotId, id2);
   AssertEquals(status.version, 2);
   AssertFalse(status.stale);

   AssertEquals(WaitForEvents(facilityId, EVENT_KPI_SNAPSHOT_SUPERSEDED, 1), 1);
   AssertEquals(WaitForEvents(facilityId, EVENT_KPI_SNAPSHOT_FROZEN, 1), 1);

   // First version is kept as it was; second one has the corrected ledger
   content = ReadContent(id1, &info);
   AssertTrue(!strcmp(content, content1));
   MemFree(content);
   content = ReadContent(id2, &info);
   AssertEquals(info.supersedes, id1);
   json = json_loads(content, 0, nullptr);
   MemFree(content);
   AssertNotNull(json);
   window = json_object_get(json, "window");
   AssertTrue(fabs(json_real_value(json_object_get(json_object_get(json_object_get(window, "quantities"), "ERES_PPA"), "value")) - 620) < 1e-6);
   AssertTrue(fabs(json_real_value(json_object_get(json_object_get(json_object_get(window, "kpis"), "REF"), "value")) - 0.4) < 1e-9);
   AssertEquals(static_cast<int>(json_array_size(json_object_get(window, "ledger"))), 1);
   AssertEquals(static_cast<uint32_t>(json_integer_value(json_object_get(json_object_get(json_array_get(json_object_get(window, "ledger"), 0), "entry"), "id"))), newEntryId);
   AssertEquals(static_cast<int>(json_array_size(json_object_get(json, "declarations"))), 3);   // dcType is effective after the year
   json_decref(json);

   AssertFalse(ReadKpiSnapshot(id2 + 1000, &info, &content));
   EndTest();

   StartTest(L"KPI snapshots - documents for clients");
   json_t *document;
   AssertEquals(GetKpiSnapshotsDocument(*facility, &document), RCC_SUCCESS);
   json_t *headers = json_object_get(document, "snapshots");
   AssertEquals(json_array_size(headers), static_cast<size_t>(2));
   AssertEquals(static_cast<uint32_t>(json_integer_value(json_object_get(json_array_get(headers, 1), "supersedes"))), id1);
   AssertEquals(static_cast<uint32_t>(json_integer_value(json_object_get(json_array_get(headers, 1), "frozenBy"))), 1u);
   json_t *years = json_object_get(document, "years");
   bool found = false;
   for(size_t i = 0; i < json_array_size(years); i++)
   {
      json_t *y = json_array_get(years, i);
      if (json_integer_value(json_object_get(y, "year")) == 2024)
      {
         AssertEquals(json_string_value(json_object_get(y, "status")), "FROZEN");
         AssertEquals(static_cast<uint32_t>(json_integer_value(json_object_get(y, "snapshotId"))), id2);
         found = true;
      }
   }
   AssertTrue(found);
   json_decref(document);

   // Content is served exactly as stored
   json_t *header;
   char *served;
   AssertEquals(GetKpiSnapshot(*facility, id2, &header, &served), RCC_SUCCESS);
   AssertEquals(static_cast<int>(json_integer_value(json_object_get(header, "version"))), 2);
   json_decref(header);
   char *stored = ReadContent(id2, &info);
   AssertTrue(!strcmp(served, stored));
   MemFree(served);
   MemFree(stored);
   AssertEquals(GetKpiSnapshot(*designFacility, id2, &header, &served), RCC_INVALID_ARGUMENT);   // snapshot of another facility

   // Year that has a snapshot cannot be re-frozen without reason; reason is reported
   StringBuffer errorText;
   uint32_t id3;
   AssertEquals(FreezeKpiSnapshot(*facility, 2024, L"", &session, &id3, &errorText), RCC_INVALID_ARGUMENT);
   AssertEquals(errorText.cstr(), L"Reason is required to supersede existing snapshot");
   AssertEquals(FreezeKpiSnapshot(*designFacility, 2024, L"x", &session, &id3, &errorText), RCC_INCOMPATIBLE_OPERATION);
   AssertEquals(errorText.cstr(), L"Year cannot be frozen: facility is in design or not in operation in that year");

   // Qualification is the same from console and API
   AssertEquals(QualifyKpiLedger(*facility, 2024, nullptr, &document), RCC_SUCCESS);
   AssertEquals(json_array_size(json_object_get(document, "contributions")), static_cast<size_t>(1));
   double volume = json_real_value(json_object_get(json_object_get(document, "volumes"), "ERES_PPA"));
   AssertTrue(volume > 0);
   json_decref(document);
   KpiTestConsole console(&session);
   nx_swprintf(command, 128, L"kpi ledger qualify %u 2024", facilityId);
   ProcessConsoleCommand(command, &console);
   wchar_t expected[64];
   nx_swprintf(expected, 64, L"ERES_PPA     %.6g", volume);
   AssertEx(console.getOutput().find(expected) != String::npos, console.getOutput().cstr());
   AssertEquals(QualifyKpiLedger(*facility, 2024, L"NO-SUCH-SET", &document), RCC_INVALID_ARGUMENT);

   // Ledger entries are parsed from the form they are serialized in
   std::vector<LedgerEntry> entries;
   AssertTrue(LoadKpiLedgerEntries(facilityId, &entries));
   json_t *entryJson = LedgerEntryToJson(entries[0]);
   LedgerEntry parsed;
   AssertEquals(LedgerEntryFromJson(entryJson, &parsed, &errorText), RCC_SUCCESS);
   AssertEquals(parsed.periodFrom, entries[0].periodFrom);
   AssertEquals(parsed.periodTo, entries[0].periodTo);
   AssertEquals(parsed.assetCommissioned, entries[0].assetCommissioned);
   AssertTrue(parsed.kind == entries[0].kind);
   AssertTrue(parsed.sameZone == entries[0].sameZone);
   json_object_set_new(entryJson, "sameZone", json_true());
   AssertEquals(LedgerEntryFromJson(entryJson, &parsed, &errorText), RCC_SUCCESS);
   AssertTrue(parsed.sameZone);
   json_object_set_new(entryJson, "sameZone", json_string("yes"));
   AssertEquals(LedgerEntryFromJson(entryJson, &parsed, &errorText), RCC_INVALID_ARGUMENT);
   json_object_del(entryJson, "sameZone");
   AssertEquals(LedgerEntryFromJson(entryJson, &parsed, &errorText), RCC_SUCCESS);
   AssertFalse(parsed.sameZone);
   json_object_set_new(entryJson, "periodTo", json_string("2024-13-01"));
   AssertEquals(LedgerEntryFromJson(entryJson, &parsed, &errorText), RCC_INVALID_ARGUMENT);
   json_decref(entryJson);
   uint32_t newId;
   json_t *request = json_loads("{\"kind\":\"GOO\",\"energyType\":\"RENEWABLE\",\"quantity\":10,\"periodFrom\":\"2024-01-01\",\"periodTo\":\"2024-01-31\",\"justification\":\"\"}", 0, nullptr);
   AssertEquals(AddKpiLedgerEntryFromJson(*facility, request, &session, &newId, &errorText), RCC_INVALID_ARGUMENT);
   AssertEquals(errorText.cstr(), L"Justification is mandatory");
   AssertEquals(SupersedeKpiLedgerEntryFromJson(*designFacility, newEntryId, request, &session, &newId, &errorText), RCC_INVALID_ARGUMENT);
   AssertEquals(errorText.cstr(), L"Facility has no ledger entry with given ID");
   json_decref(request);

   AssertEquals(GetKpiLedgerDocument(*facility, 2024, 2024, &document), RCC_SUCCESS);
   AssertEquals(json_array_size(json_object_get(document, "entries")), static_cast<size_t>(2));   // current and superseded
   json_decref(document);
   AssertEquals(GetKpiLedgerDocument(*facility, 2030, 0, &document), RCC_SUCCESS);
   AssertEquals(json_array_size(json_object_get(document, "entries")), static_cast<size_t>(0));
   json_decref(document);
   EndTest();

   StartTest(L"KPI snapshots - retention after facility is deleted");

   designFacility->deleteObject();
   facility->deleteObject();
   facility.reset();
   ProcessConsoleCommand(L"sync", &console);   // Deleted objects are removed from database by object syncer
   int records = -1;
   for(int i = 0; (i < 1200) && (records != 0); i++)
   {
      ThreadSleepMs(100);
      records = CountRows(L"kpi_daily_records", facilityId);
   }
   AssertEquals(records, 0);   // daily records are deleted with the facility
   AssertEquals(CountRows(L"kpi_annual_snapshots", facilityId), 2);
   AssertEquals(CountRows(L"kpi_ledger_entries", facilityId), 2);
   content = ReadContent(id1, &info);
   AssertTrue(!strcmp(content, content1));
   MemFree(content);
   MemFree(content1);
   EndTest();
}
