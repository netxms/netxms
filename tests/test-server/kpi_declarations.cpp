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
** File: kpi_declarations.cpp
**
** Tests for facility declarations: validation, insert-only store and value in force on a day.
**
**/

#include <nms_common.h>
#include <nms_util.h>
#include <nxcpapi.h>
#include <nms_core.h>
#include <testtools.h>

/**
 * Check that value is accepted or refused for given key (on a day that does not affect other tests)
 */
static bool IsAccepted(const Facility& facility, const wchar_t *key, const wchar_t *value)
{
   uint32_t rcc = SetFacilityDeclaration(facility, key, 19990101, value, nullptr);
   AssertTrue((rcc == RCC_SUCCESS) || (rcc == RCC_INVALID_ARGUMENT));
   return rcc == RCC_SUCCESS;
}

/**
 * Test facility declarations
 */
void TestKpiFacilityDeclarations()
{
   StartTest(L"KPI facility declarations - validation");

   shared_ptr<Facility> facility = make_shared<Facility>(L"kpi-declared-facility");
   NetObjInsert(facility, true, false);
   shared_ptr<Facility> otherFacility = make_shared<Facility>(L"kpi-undeclared-facility");
   NetObjInsert(otherFacility, true, false);

   AssertFalse(IsAccepted(*facility, L"unknownKey", L"x"));
   AssertFalse(IsAccepted(*facility, L"ReportedName", L"x"));   // keys are case-sensitive
   AssertFalse(IsAccepted(*facility, L"reportedName", L""));
   AssertFalse(IsAccepted(*facility, L"reportedName", L"   "));
   AssertTrue(IsAccepted(*facility, L"reportedName", L"  Riga DC 1  "));
   AssertTrue(GetFacilityDeclaration(*facility, L"reportedName", 19990101).equals(L"Riga DC 1"));   // trimmed
   StringBuffer longValue;
   for(int i = 0; i < 255; i++)
      longValue.append(L'x');
   AssertTrue(IsAccepted(*facility, L"operatorName", longValue));
   longValue.append(L'x');
   AssertFalse(IsAccepted(*facility, L"operatorName", longValue));

   AssertTrue(IsAccepted(*facility, L"locationNuts3", L"LV006"));
   AssertTrue(IsAccepted(*facility, L"locationNuts3", L"FRK26"));
   AssertFalse(IsAccepted(*facility, L"locationNuts3", L"lv006"));
   AssertFalse(IsAccepted(*facility, L"locationNuts3", L"LV06"));
   AssertFalse(IsAccepted(*facility, L"locationNuts3", L"LV0066"));
   AssertFalse(IsAccepted(*facility, L"locationNuts3", L"1V006"));
   AssertFalse(IsAccepted(*facility, L"locationNuts3", L"LV-06"));

   AssertTrue(IsAccepted(*facility, L"entryIntoOperation", L"2019-04"));
   AssertTrue(IsAccepted(*facility, L"entryIntoOperation", L"2020-02-29"));
   AssertTrue(IsAccepted(*facility, L"entryIntoOperation", L"DESIGN:2028"));
   AssertFalse(IsAccepted(*facility, L"entryIntoOperation", L"2019"));
   AssertFalse(IsAccepted(*facility, L"entryIntoOperation", L"2019-13"));
   AssertFalse(IsAccepted(*facility, L"entryIntoOperation", L"2019-00"));
   AssertFalse(IsAccepted(*facility, L"entryIntoOperation", L"2019-4"));
   AssertFalse(IsAccepted(*facility, L"entryIntoOperation", L"2019-02-29"));
   AssertFalse(IsAccepted(*facility, L"entryIntoOperation", L"2019-04-31"));
   AssertFalse(IsAccepted(*facility, L"entryIntoOperation", L"2019/04/01"));
   AssertFalse(IsAccepted(*facility, L"entryIntoOperation", L"DESIGN:28"));
   AssertFalse(IsAccepted(*facility, L"entryIntoOperation", L"design:2028"));
   AssertFalse(IsAccepted(*facility, L"entryIntoOperation", L"DESIGN:2028-01"));

   AssertTrue(IsAccepted(*facility, L"certification", L"NONE"));
   AssertTrue(IsAccepted(*facility, L"certification", L"SELF:CoC"));
   AssertTrue(IsAccepted(*facility, L"certification", L"THIRD_PARTY:EN 50600"));
   AssertFalse(IsAccepted(*facility, L"certification", L"SELF:"));
   AssertFalse(IsAccepted(*facility, L"certification", L"THIRD_PARTY"));
   AssertFalse(IsAccepted(*facility, L"certification", L"none"));
   AssertFalse(IsAccepted(*facility, L"certification", L"EN50600"));

   for(const wchar_t *key : { L"gridFlexibility", L"wasteHeatReuseReady", L"mixedUseBuilding" })
   {
      AssertTrue(IsAccepted(*facility, key, L"YES"));
      AssertTrue(IsAccepted(*facility, key, L"NO"));
      AssertFalse(IsAccepted(*facility, key, L"yes"));
      AssertFalse(IsAccepted(*facility, key, L"1"));
   }
   AssertTrue(IsAccepted(*facility, L"freshwaterBasis", L"NATIONAL"));
   AssertTrue(IsAccepted(*facility, L"freshwaterBasis", L"REGULATION"));
   AssertFalse(IsAccepted(*facility, L"freshwaterBasis", L"LOCAL"));
   for(const wchar_t *value : { L"ANNUAL", L"MONTHLY", L"DAILY", L"HOURLY" })
      AssertTrue(IsAccepted(*facility, L"goGranularity", value));
   AssertFalse(IsAccepted(*facility, L"goGranularity", L"WEEKLY"));

   // Day must be a calendar date
   AssertEquals(SetFacilityDeclaration(*facility, L"dcType", 0, L"x", nullptr), RCC_INVALID_ARGUMENT);
   AssertEquals(SetFacilityDeclaration(*facility, L"dcType", 20261301, L"x", nullptr), RCC_INVALID_ARGUMENT);
   AssertEquals(SetFacilityDeclaration(*facility, L"dcType", 20260230, L"x", nullptr), RCC_INVALID_ARGUMENT);
   AssertEquals(SetFacilityDeclaration(*facility, L"dcType", 2026010, L"x", nullptr), RCC_INVALID_ARGUMENT);
   AssertEquals(SetFacilityDeclaration(*facility, L"dcType", -20260101, L"x", nullptr), RCC_INVALID_ARGUMENT);

   size_t keyCount;
   const wchar_t * const *keys = GetFacilityDeclarationKeys(&keyCount);
   AssertEquals(static_cast<int>(keyCount), 11);
   AssertTrue(GetFacilityDeclaration(*facility, L"dcType", 20991231).isEmpty());   // refused declarations stored nothing
   for(size_t i = 0; i < keyCount; i++)
      AssertTrue(GetFacilityDeclaration(*otherFacility, keys[i], 20991231).isEmpty());

   EndTest();

   StartTest(L"KPI facility declarations - value in force");

   AssertEquals(SetFacilityDeclaration(*facility, L"certification", 20260101, L"NONE", nullptr), RCC_SUCCESS);
   AssertEquals(SetFacilityDeclaration(*facility, L"certification", 20270301, L"THIRD_PARTY:EN50600", nullptr), RCC_SUCCESS);

   AssertTrue(GetFacilityDeclaration(*facility, L"certification", 20251231).equals(L"THIRD_PARTY:EN 50600"));   // from 19990101, set by validation test
   AssertTrue(GetFacilityDeclaration(*facility, L"certification", 20260101).equals(L"NONE"));
   AssertTrue(GetFacilityDeclaration(*facility, L"certification", 20270228).equals(L"NONE"));
   AssertTrue(GetFacilityDeclaration(*facility, L"certification", 20270301).equals(L"THIRD_PARTY:EN50600"));
   AssertTrue(GetFacilityDeclaration(*facility, L"certification", 20991231).equals(L"THIRD_PARTY:EN50600"));
   AssertTrue(GetFacilityDeclaration(*facility, L"certification", 19981231).isEmpty());   // before the first declaration
   AssertTrue(GetFacilityDeclaration(*facility, L"unknownKey", 20270301).isEmpty());

   // Backdated declaration changes only the days between it and the next one
   AssertEquals(SetFacilityDeclaration(*facility, L"certification", 20260601, L"SELF:CoC", nullptr), RCC_SUCCESS);
   AssertTrue(GetFacilityDeclaration(*facility, L"certification", 20260531).equals(L"NONE"));
   AssertTrue(GetFacilityDeclaration(*facility, L"certification", 20260601).equals(L"SELF:CoC"));
   AssertTrue(GetFacilityDeclaration(*facility, L"certification", 20270228).equals(L"SELF:CoC"));
   AssertTrue(GetFacilityDeclaration(*facility, L"certification", 20270301).equals(L"THIRD_PARTY:EN50600"));

   // Declaration for the same day replaces the record
   std::vector<FacilityDeclaration> declarations;
   AssertTrue(LoadFacilityDeclarations(facility->getId(), &declarations));
   size_t recordCount = declarations.size();
   AssertEquals(SetFacilityDeclaration(*facility, L"certification", 20260601, L"SELF:ISO", nullptr), RCC_SUCCESS);
   AssertTrue(GetFacilityDeclaration(*facility, L"certification", 20260601).equals(L"SELF:ISO"));
   AssertTrue(LoadFacilityDeclarations(facility->getId(), &declarations));
   AssertEquals(static_cast<int>(declarations.size()), static_cast<int>(recordCount));

   // Refused declaration leaves the record in force untouched
   AssertEquals(SetFacilityDeclaration(*facility, L"certification", 20260601, L"bogus", nullptr), RCC_INVALID_ARGUMENT);
   AssertTrue(GetFacilityDeclaration(*facility, L"certification", 20260601).equals(L"SELF:ISO"));

   // Records are ordered by key and day; other facility is not affected
   for(size_t i = 1; i < declarations.size(); i++)
   {
      int rc = wcscmp(declarations[i - 1].key, declarations[i].key);
      AssertTrue((rc < 0) || ((rc == 0) && (declarations[i - 1].effectiveFrom < declarations[i].effectiveFrom)));
   }
   int certificationRecords = 0;
   for(const FacilityDeclaration& d : declarations)
   {
      AssertTrue(d.createdAt > 0);
      AssertEquals(d.createdBy, static_cast<uint32_t>(0));
      if (!wcscmp(d.key, L"certification"))
         certificationRecords++;
   }
   AssertEquals(certificationRecords, 4);
   AssertTrue(LoadFacilityDeclarations(otherFacility->getId(), &declarations));
   AssertTrue(declarations.empty());

   EndTest();

   StartTest(L"KPI facility declarations - facility-local day");

   // 2026-06-30 22:30:00 UTC
   time_t t = 1782858600;
   AssertEquals(facility->setTimeZone(L"Pacific/Kiritimati", L"<+14>-14"), RCC_SUCCESS);
   AssertEquals(GetFacilityLocalDay(*facility, t), 20260701);
   AssertEquals(facility->setTimeZone(L"Pacific/Honolulu", L"HST10"), RCC_SUCCESS);
   AssertEquals(GetFacilityLocalDay(*facility, t), 20260630);
   AssertEquals(GetFacilityLocalDay(*facility, t - 86400 * 181), 20251231);

   EndTest();
}
