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
** File: kpi_records.cpp
**
** Tests for store of KPI daily records and diagnostics, definition set registry and window derivation from stored records.
**
**/

#include <nms_common.h>
#include <nms_util.h>
#include <nxcpapi.h>
#include <nms_core.h>
#include <testtools.h>
#include <cmath>

/**
 * Fill records of one day: every component has value (component index + 1) * scale
 */
static void FillDay(KpiDailyRecord *records, uint32_t facilityId, int32_t day, double scale, const char *digest)
{
   for(int i = 0; i < ENERGY_COMPONENT_COUNT; i++)
   {
      KpiDailyRecord *r = &records[i];
      r->facilityId = facilityId;
      r->day = day;
      r->component = static_cast<EnergyComponent>(i);
      r->value = (i + 1) * scale;
      r->attributes = SampleAttributes();
      r->attributes.methodId = 7;
      r->state = KpiDayState::PROVISIONAL;
      r->basis.lowest = -1;
      memset(r->basis.share, 0, sizeof(r->basis.share));
      strcpy(r->inputDigest, digest);
      r->computedAt = 1770000000 + i;
   }
   records[0].basis.lowest = 2;
   records[0].basis.share[2] = 0.75;
   records[0].basis.share[3] = 0.25;
}

/**
 * Get number of rows of given facility in given table
 */
static int CountRows(const wchar_t *table, uint32_t facilityId)
{
   wchar_t query[256];
   nx_swprintf(query, 256, L"SELECT count(*) FROM %s WHERE facility_id=%u", table, facilityId);
   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
   DB_RESULT hResult = DBSelect(hdb, query);
   AssertNotNull(hResult);
   int count = DBGetFieldLong(hResult, 0, 0);
   DBFreeResult(hResult);
   DBConnectionPoolReleaseConnection(hdb);
   return count;
}

/**
 * Get clip day of facility; database failure fails the test
 */
static int32_t ClipDay(const Facility& facility, int32_t day)
{
   int32_t clipDay;
   AssertTrue(GetFacilityClipDay(facility, day, &clipDay));
   return clipDay;
}

/**
 * Test store of daily records
 */
void TestKpiDailyRecords()
{
   StartTest(L"KPI daily records - store");

   shared_ptr<Facility> facility = make_shared<Facility>(L"kpi-records-facility");
   NetObjInsert(facility, true, false);
   uint32_t id = facility->getId();

   static const char *digest1 = "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";
   static const char *digest2 = "fedcba9876543210fedcba9876543210fedcba9876543210fedcba9876543210";

   KpiDailyRecord day1[ENERGY_COMPONENT_COUNT];
   FillDay(day1, id, 20260301, 10.125, digest1);
   day1[1].attributes.quality = SampleQuality::ESTIMATED;
   day1[1].attributes.bounded = true;
   day1[1].attributes.lower = 0;      // bound equal to zero is a bound
   day1[1].attributes.upper = 25.5;
   day1[1].attributes.completeness = 0.875;
   day1[4].value = NAN;
   day1[4].attributes.quality = SampleQuality::MISSING;
   day1[4].attributes.completeness = 0;

   std::vector<ComputationDiagnostic> diagnostics;
   ComputationDiagnostic d;
   d.component = -1;
   d.dciId = 1234;
   d.code = ComputationDiagnosticCode::COUNTER_DECREASE;
   d.from = 1770000100;
   d.to = 1770000200;
   d.detail = 42.5;
   diagnostics.push_back(d);
   d.component = static_cast<int16_t>(EnergyComponent::HU);
   d.dciId = 0;
   d.code = ComputationDiagnosticCode::SLOT_ABSENT;
   d.from = 0;
   d.to = 0;
   d.detail = NAN;
   diagnostics.push_back(d);
   AssertTrue(WriteKpiDailyRecords(day1, diagnostics));

   KpiDailyRecord day2[ENERGY_COMPONENT_COUNT];
   FillDay(day2, id, 20260302, 20, digest1);
   AssertTrue(WriteKpiDailyRecords(day2, std::vector<ComputationDiagnostic>()));

   std::vector<KpiDailyRecord> records;
   AssertTrue(ReadKpiDailyRecords(id, 20260301, 20260301, &records));
   AssertEquals(records.size(), ENERGY_COMPONENT_COUNT);
   for(int i = 0; i < ENERGY_COMPONENT_COUNT; i++)
   {
      const KpiDailyRecord& r = records[i];
      AssertEquals(r.facilityId, id);
      AssertEquals(r.day, 20260301);
      AssertEquals(static_cast<int>(r.component), i);
      AssertTrue(r.state == KpiDayState::PROVISIONAL);
      AssertEquals(r.attributes.methodId, static_cast<uint32_t>(7));
      AssertEquals(r.inputDigest, digest1);
      AssertEquals(static_cast<int64_t>(r.computedAt), static_cast<int64_t>(1770000000 + i));
      if (i == 4)
      {
         AssertTrue(r.attributes.quality == SampleQuality::MISSING);
         AssertTrue(std::isnan(r.value));
         AssertFalse(r.attributes.bounded);
         AssertTrue(r.attributes.completeness == 0);
      }
      else
      {
         AssertTrue(r.value == (i + 1) * 10.125);
      }
   }
   AssertTrue(records[1].attributes.quality == SampleQuality::ESTIMATED);
   AssertTrue(records[1].attributes.bounded);
   AssertTrue((records[1].attributes.lower == 0) && (records[1].attributes.upper == 25.5));
   AssertTrue(records[1].attributes.completeness == 0.875);
   AssertTrue(records[0].attributes.quality == SampleQuality::MEASURED);
   AssertFalse(records[0].attributes.bounded);
   AssertEquals(static_cast<int>(records[0].basis.lowest), 2);
   AssertTrue((records[0].basis.share[0] == 0) && (records[0].basis.share[2] == 0.75) && (records[0].basis.share[3] == 0.25));
   AssertEquals(static_cast<int>(records[1].basis.lowest), -1);

   std::vector<ComputationDiagnostic> storedDiagnostics;
   AssertTrue(ReadKpiDailyDiagnostics(id, 20260301, &storedDiagnostics));
   AssertEquals(storedDiagnostics.size(), 2);
   AssertEquals(static_cast<int>(storedDiagnostics[0].component), -1);
   AssertEquals(storedDiagnostics[0].dciId, static_cast<uint32_t>(1234));
   AssertTrue(storedDiagnostics[0].code == ComputationDiagnosticCode::COUNTER_DECREASE);
   AssertEquals(static_cast<int64_t>(storedDiagnostics[0].from), static_cast<int64_t>(1770000100));
   AssertEquals(static_cast<int64_t>(storedDiagnostics[0].to), static_cast<int64_t>(1770000200));
   AssertTrue(storedDiagnostics[0].detail == 42.5);
   AssertEquals(static_cast<int>(storedDiagnostics[1].component), static_cast<int>(EnergyComponent::HU));
   AssertTrue(storedDiagnostics[1].code == ComputationDiagnosticCode::SLOT_ABSENT);
   AssertTrue(std::isnan(storedDiagnostics[1].detail));
   AssertTrue(ReadKpiDailyDiagnostics(id, 20260302, &storedDiagnostics));
   AssertTrue(storedDiagnostics.empty());

   AssertTrue(ReadKpiDailyRecords(id, 20260301, 20260302, &records));
   AssertEquals(records.size(), 2 * ENERGY_COMPONENT_COUNT);
   AssertEquals(records[ENERGY_COMPONENT_COUNT].day, 20260302);
   AssertTrue(ReadKpiDailyRecords(id, 20260303, 20260331, &records));
   AssertTrue(records.empty());

   EndTest();

   StartTest(L"KPI daily records - replacement and settlement");

   // Records and diagnostics of the day are replaced together
   FillDay(day1, id, 20260301, 11, digest2);
   diagnostics.erase(diagnostics.begin());
   AssertTrue(WriteKpiDailyRecords(day1, diagnostics));
   AssertTrue(ReadKpiDailyRecords(id, 20260301, 20260302, &records));
   AssertEquals(records.size(), 2 * ENERGY_COMPONENT_COUNT);
   AssertTrue(records[4].attributes.quality == SampleQuality::MEASURED);
   AssertTrue(records[4].value == 55);
   AssertFalse(records[1].attributes.bounded);
   AssertEquals(records[0].inputDigest, digest2);
   AssertEquals(records[ENERGY_COMPONENT_COUNT].inputDigest, digest1);
   AssertTrue(ReadKpiDailyDiagnostics(id, 20260301, &storedDiagnostics));
   AssertEquals(storedDiagnostics.size(), 1);
   AssertTrue(storedDiagnostics[0].code == ComputationDiagnosticCode::SLOT_ABSENT);

   AssertTrue(SettleKpiDay(id, 20260301));
   AssertTrue(ReadKpiDailyRecords(id, 20260301, 20260302, &records));
   for(int i = 0; i < 2 * ENERGY_COMPONENT_COUNT; i++)
      AssertTrue(records[i].state == ((i < ENERGY_COMPONENT_COUNT) ? KpiDayState::SETTLED : KpiDayState::PROVISIONAL));

   EndTest();

   StartTest(L"KPI daily records - window derivation");

   // EIT 11 + 20, EDC_GROSS 22 + 40, HU 55 + 100: EDC is negative, which is a value like any other
   KpiWindow w;
   AssertTrue(DeriveKpiWindow(*facility, 20260301, 20260302, nullptr, &w));
   AssertEquals(w.facilityId, id);
   AssertEquals(w.setId, L"EED-2026");
   AssertEquals(w.dayFrom, 20260301);
   AssertEquals(w.components[static_cast<int>(EnergyComponent::EIT)].daysMissing, 0);
   AssertTrue(w.components[static_cast<int>(EnergyComponent::EIT)].value == 31);
   AssertTrue(w.kpis[static_cast<int>(KpiId::PUE)].undefined == Undefined::NONE);
   AssertTrue(fabs(w.kpis[static_cast<int>(KpiId::PUE)].value - (62.0 - 155.0) / 31.0) < 1e-9);
   AssertTrue(DeriveKpiWindow(*facility, 20260301, 20260302, FindDefinitionSet(L"eed-2026"), &w));

   AssertTrue(DeriveKpiWindow(*facility, 20260301, 20260303, nullptr, &w));
   AssertEquals(w.components[static_cast<int>(EnergyComponent::EIT)].daysMissing, 1);
   AssertTrue(w.kpis[static_cast<int>(KpiId::PUE)].undefined == Undefined::MISSING_INPUT);

   AssertFalse(DeriveKpiWindow(*facility, 20260302, 20260301, nullptr, &w));
   AssertFalse(DeriveKpiWindow(*facility, 20260230, 20260302, nullptr, &w));

   // Days before entry into operation are outside of the window
   AssertEquals(ClipDay(*facility, 20260302), 0);
   AssertEquals(SetFacilityDeclaration(*facility, L"entryIntoOperation", 20200101, L"2026-03-02", nullptr), RCC_SUCCESS);
   AssertEquals(ClipDay(*facility, 20260302), 20260302);
   AssertTrue(DeriveKpiWindow(*facility, 20260301, 20260302, nullptr, &w));
   AssertEquals(w.dayFrom, 20260302);
   AssertEquals(w.components[static_cast<int>(EnergyComponent::EIT)].daysTotal, 1);
   AssertTrue(w.components[static_cast<int>(EnergyComponent::EIT)].value == 20);
   AssertFalse(DeriveKpiWindow(*facility, 20260301, 20260301, nullptr, &w));

   // Facility in design has no KPI
   AssertEquals(SetFacilityDeclaration(*facility, L"entryIntoOperation", 20260310, L"DESIGN:2027", nullptr), RCC_SUCCESS);
   AssertEquals(ClipDay(*facility, 20260310), -1);
   AssertFalse(DeriveKpiWindow(*facility, 20260302, 20260310, nullptr, &w));
   AssertTrue(DeriveKpiWindow(*facility, 20260302, 20260309, nullptr, &w));

   EndTest();

   StartTest(L"KPI daily records - definition set registry");
   {
      // Registered on server start
      DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
      DB_RESULT hResult = DBSelect(hdb, L"SELECT set_id,version,parameters FROM kpi_definition_sets");
      AssertNotNull(hResult);
      AssertEquals(DBGetNumRows(hResult), 1);
      wchar_t buffer[1024];
      AssertEquals(DBGetField(hResult, 0, 0, buffer, 1024), L"EED-2026");
      AssertEquals(DBGetField(hResult, 0, 1, buffer, 1024), FindDefinitionSet(L"EED-2026")->version());
      DBGetField(hResult, 0, 2, buffer, 1024);
      AssertNotNull(wcsstr(buffer, L"\"minimumEitBasis\":2"));
      DBFreeResult(hResult);
      DBConnectionPoolReleaseConnection(hdb);
   }
   EndTest();

   StartTest(L"KPI daily records - facility deletion");
   AssertEquals(CountRows(L"kpi_daily_records", id), 2 * ENERGY_COMPONENT_COUNT);
   AssertEquals(CountRows(L"kpi_daily_diagnostics", id), 1);

   // Database part of object deletion, which otherwise runs in the background after the object is deleted
   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
   AssertTrue(facility->deleteFromDatabase(hdb));
   DBConnectionPoolReleaseConnection(hdb);
   AssertEquals(CountRows(L"kpi_daily_records", id), 0);
   AssertEquals(CountRows(L"kpi_daily_diagnostics", id), 0);
   facility->deleteObject();
   EndTest();
}
