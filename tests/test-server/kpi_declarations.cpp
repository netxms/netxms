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
#include <cmath>

/**
 * Get declaration value in force on given day; database failure fails the test
 */
static String Declaration(const Facility& facility, const wchar_t *key, int32_t day)
{
   MutableString value;
   AssertTrue(GetFacilityDeclaration(facility, key, day, &value));
   return value;
}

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
   AssertTrue(Declaration(*facility, L"reportedName", 19990101).equals(L"Riga DC 1"));   // trimmed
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
   for(const wchar_t *key : { L"gridEmissionFactor", L"generatorEmissionFactor" })
   {
      AssertTrue(IsAccepted(*facility, key, L"0"));
      AssertTrue(IsAccepted(*facility, key, L"92.5"));
      AssertTrue(IsAccepted(*facility, key, L" 5000 "));   // trimmed
      AssertFalse(IsAccepted(*facility, key, L"5000.1"));
      AssertFalse(IsAccepted(*facility, key, L"-1"));
      AssertFalse(IsAccepted(*facility, key, L"92,5"));
      AssertFalse(IsAccepted(*facility, key, L"1e3"));
      AssertFalse(IsAccepted(*facility, key, L"92 g"));
      AssertTrue(Declaration(*facility, key, 19990101).equals(L"5000"));
   }
   AssertTrue(IsAccepted(*facility, L"emissionFactorBasis", L"National inventory report 2026, location-based"));

   // Day must be a calendar date
   AssertEquals(SetFacilityDeclaration(*facility, L"dcType", 0, L"x", nullptr), RCC_INVALID_ARGUMENT);
   AssertEquals(SetFacilityDeclaration(*facility, L"dcType", 20261301, L"x", nullptr), RCC_INVALID_ARGUMENT);
   AssertEquals(SetFacilityDeclaration(*facility, L"dcType", 20260230, L"x", nullptr), RCC_INVALID_ARGUMENT);
   AssertEquals(SetFacilityDeclaration(*facility, L"dcType", 2026010, L"x", nullptr), RCC_INVALID_ARGUMENT);
   AssertEquals(SetFacilityDeclaration(*facility, L"dcType", -20260101, L"x", nullptr), RCC_INVALID_ARGUMENT);

   size_t keyCount;
   const wchar_t * const *keys = GetFacilityDeclarationKeys(&keyCount);
   AssertEquals(static_cast<int>(keyCount), 14);
   AssertTrue(Declaration(*facility, L"dcType", 20991231).isEmpty());   // refused declarations stored nothing
   for(size_t i = 0; i < keyCount; i++)
      AssertTrue(Declaration(*otherFacility, keys[i], 20991231).isEmpty());

   EndTest();

   StartTest(L"KPI facility declarations - value in force");

   AssertEquals(SetFacilityDeclaration(*facility, L"certification", 20260101, L"NONE", nullptr), RCC_SUCCESS);
   AssertEquals(SetFacilityDeclaration(*facility, L"certification", 20270301, L"THIRD_PARTY:EN50600", nullptr), RCC_SUCCESS);

   AssertTrue(Declaration(*facility, L"certification", 20251231).equals(L"THIRD_PARTY:EN 50600"));   // from 19990101, set by validation test
   AssertTrue(Declaration(*facility, L"certification", 20260101).equals(L"NONE"));
   AssertTrue(Declaration(*facility, L"certification", 20270228).equals(L"NONE"));
   AssertTrue(Declaration(*facility, L"certification", 20270301).equals(L"THIRD_PARTY:EN50600"));
   AssertTrue(Declaration(*facility, L"certification", 20991231).equals(L"THIRD_PARTY:EN50600"));
   AssertTrue(Declaration(*facility, L"certification", 19981231).isEmpty());   // before the first declaration
   AssertTrue(Declaration(*facility, L"unknownKey", 20270301).isEmpty());

   // Backdated declaration changes only the days between it and the next one
   AssertEquals(SetFacilityDeclaration(*facility, L"certification", 20260601, L"SELF:CoC", nullptr), RCC_SUCCESS);
   AssertTrue(Declaration(*facility, L"certification", 20260531).equals(L"NONE"));
   AssertTrue(Declaration(*facility, L"certification", 20260601).equals(L"SELF:CoC"));
   AssertTrue(Declaration(*facility, L"certification", 20270228).equals(L"SELF:CoC"));
   AssertTrue(Declaration(*facility, L"certification", 20270301).equals(L"THIRD_PARTY:EN50600"));

   // Declaration for the same day replaces the record
   std::vector<FacilityDeclaration> declarations;
   AssertTrue(LoadFacilityDeclarations(facility->getId(), &declarations));
   size_t recordCount = declarations.size();
   AssertEquals(SetFacilityDeclaration(*facility, L"certification", 20260601, L"SELF:ISO", nullptr), RCC_SUCCESS);
   AssertTrue(Declaration(*facility, L"certification", 20260601).equals(L"SELF:ISO"));
   AssertTrue(LoadFacilityDeclarations(facility->getId(), &declarations));
   AssertEquals(static_cast<int>(declarations.size()), static_cast<int>(recordCount));

   // Refused declaration leaves the record in force untouched
   AssertEquals(SetFacilityDeclaration(*facility, L"certification", 20260601, L"bogus", nullptr), RCC_INVALID_ARGUMENT);
   AssertTrue(Declaration(*facility, L"certification", 20260601).equals(L"SELF:ISO"));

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

/**
 * Add proxy declaration and return RCC
 */
static uint32_t AddProxy(const Facility& facility, const wchar_t *slot, ProxyKind kind, double quantity, int32_t from, int32_t to, const wchar_t *justification, uint32_t *id = nullptr)
{
   uint32_t newId = 0;
   uint32_t rcc = AddProxyDeclaration(facility, slot, kind, quantity, from, to, justification, nullptr, &newId);
   if (id != nullptr)
      *id = newId;
   return rcc;
}

/**
 * Get IDs of declarations in force on given day as text ("1,2,3")
 */
static StringBuffer InForce(const Facility& facility, int32_t day)
{
   std::vector<ProxyDeclaration> declarations;
   AssertTrue(GetProxyDeclarationsInForce(facility.getId(), day, &declarations));
   StringBuffer text;
   for(const ProxyDeclaration& d : declarations)
   {
      if (!text.isEmpty())
         text.append(L',');
      text.append(d.id);
   }
   return text;
}

/**
 * Set metering profile record with given state
 */
static void SetSlotState(const Facility& facility, const wchar_t *slot, SlotState state)
{
   MeteringProfileRecord record;
   memset(&record, 0, sizeof(record));
   wcslcpy(record.slotTag, slot, MAX_DCI_TAG_LENGTH);
   record.state = state;
   record.expectedBindings = (state == SlotState::METERED) ? 1 : 0;
   record.summingDomainType = -1;
   AssertEquals(SetMeteringProfileRecord(facility, record, nullptr), RCC_SUCCESS);
}

/**
 * Test proxy declarations
 */
void TestKpiProxyDeclarations()
{
   StartTest(L"KPI proxy declarations - validation");

   shared_ptr<Facility> facility = make_shared<Facility>(L"kpi-proxy-facility");
   NetObjInsert(facility, true, false);
   shared_ptr<Facility> otherFacility = make_shared<Facility>(L"kpi-proxy-other-facility");
   NetObjInsert(otherFacility, true, false);

   AssertEquals(AddProxy(*facility, L"eed.unknown", ProxyKind::ADD, 10, 20260101, 0, L"x"), RCC_INVALID_ARGUMENT);
   AssertEquals(AddProxy(*facility, L"power.feed", ProxyKind::ADD, 10, 20260101, 0, L"x"), RCC_INVALID_ARGUMENT);   // feeds no component
   AssertEquals(AddProxy(*facility, L"eed.ren", ProxyKind::ADD, 10, 20260101, 0, L"x"), RCC_INVALID_ARGUMENT);   // retired
   AssertEquals(AddProxy(*facility, L"eed.eit/A", ProxyKind::ADD, 10, 20260101, 0, L"x"), RCC_INVALID_ARGUMENT);
   AssertEquals(AddProxy(*facility, L"eed.eit", ProxyKind::ADD, -0.5, 20260101, 0, L"x"), RCC_INVALID_ARGUMENT);
   AssertEquals(AddProxy(*facility, L"eed.eit", ProxyKind::ADD, NAN, 20260101, 0, L"x"), RCC_INVALID_ARGUMENT);
   AssertEquals(AddProxy(*facility, L"eed.eit", ProxyKind::ADD, INFINITY, 20260101, 0, L"x"), RCC_INVALID_ARGUMENT);
   AssertEquals(AddProxy(*facility, L"eed.eit", static_cast<ProxyKind>('X'), 10, 20260101, 0, L"x"), RCC_INVALID_ARGUMENT);
   AssertEquals(AddProxy(*facility, L"eed.eit", ProxyKind::ADD, 10, 20260230, 0, L"x"), RCC_INVALID_ARGUMENT);
   AssertEquals(AddProxy(*facility, L"eed.eit", ProxyKind::ADD, 10, 0, 0, L"x"), RCC_INVALID_ARGUMENT);
   AssertEquals(AddProxy(*facility, L"eed.eit", ProxyKind::ADD, 10, 20260101, 20261301, L"x"), RCC_INVALID_ARGUMENT);
   AssertEquals(AddProxy(*facility, L"eed.eit", ProxyKind::ADD, 10, 20260201, 20260131, L"x"), RCC_INVALID_ARGUMENT);   // ends before it starts
   AssertEquals(AddProxy(*facility, L"eed.eit", ProxyKind::ADD, 10, 20260101, 0, L""), RCC_INVALID_ARGUMENT);
   AssertEquals(AddProxy(*facility, L"eed.eit", ProxyKind::ADD, 10, 20260101, 0, L"   "), RCC_INVALID_ARGUMENT);
   StringBuffer longText;
   for(int i = 0; i < 1024; i++)
      longText.append(L'x');
   AssertEquals(AddProxy(*facility, L"eed.eit", ProxyKind::ADD, 10, 20260101, 0, longText), RCC_INVALID_ARGUMENT);

   // Deduction needs a metered slot
   AssertEquals(AddProxy(*facility, L"eed.eit", ProxyKind::DEDUCT, 10, 20260101, 0, L"x"), RCC_INVALID_ARGUMENT);   // no profile record
   SetSlotState(*facility, L"eed.eit", SlotState::PROXIED);
   AssertEquals(AddProxy(*facility, L"eed.eit", ProxyKind::DEDUCT, 10, 20260101, 0, L"x"), RCC_INVALID_ARGUMENT);

   std::vector<ProxyDeclarationRecord> records;
   AssertTrue(LoadProxyDeclarations(facility->getId(), &records));
   AssertTrue(records.empty());
   AssertTrue(InForce(*facility, 20260101).isEmpty());

   EndTest();

   StartTest(L"KPI proxy declarations - add and in-force query");

   uint32_t open, bounded, singleDay, deduct, other;
   AssertEquals(AddProxy(*facility, L"eed.eit", ProxyKind::ADD, 120.5, 20260110, 0, L"  unmetered office floor  ", &open), RCC_SUCCESS);
   AssertEquals(AddProxy(*facility, L"eed.eit", ProxyKind::ADD, 0, 20260201, 20260228, L"overlapping, zero", &bounded), RCC_SUCCESS);
   AssertEquals(AddProxy(*facility, L"eed.win", ProxyKind::ADD, 3, 20260215, 20260215, L"tanker delivery", &singleDay), RCC_SUCCESS);
   SetSlotState(*facility, L"eed.edc", SlotState::METERED);
   AssertEquals(AddProxy(*facility, L"eed.edc", ProxyKind::DEDUCT, 40, 20260301, 0, L"tenant behind main meter", &deduct), RCC_SUCCESS);
   AssertEquals(AddProxy(*otherFacility, L"eed.eit", ProxyKind::ADD, 1, 20260101, 0, L"other", &other), RCC_SUCCESS);
   AssertTrue((open < bounded) && (bounded < singleDay) && (singleDay < deduct) && (deduct < other));

   AssertTrue(LoadProxyDeclarations(facility->getId(), &records));
   AssertEquals(static_cast<int>(records.size()), 4);
   AssertEquals(records[0].id, open);
   AssertEquals(records[0].facilityId, facility->getId());
   AssertEquals(records[0].slotTag, L"eed.eit");
   AssertTrue(records[0].kind == ProxyKind::ADD);
   AssertTrue(records[0].dailyQuantity == 120.5);
   AssertEquals(records[0].validFrom, 20260110);
   AssertEquals(records[0].validTo, 0);
   AssertEquals(records[0].justification, L"unmetered office floor");   // trimmed
   AssertEquals(records[0].supersededBy, static_cast<uint32_t>(0));
   AssertTrue(records[0].createdAt > 0);
   AssertTrue(records[3].kind == ProxyKind::DEDUCT);

   // Day boundaries, both inclusive
   AssertTrue(InForce(*facility, 20260109).isEmpty());
   AssertTrue(InForce(*facility, 20260110).equals(StringBuffer().append(open)));
   AssertTrue(InForce(*facility, 20260131).equals(StringBuffer().append(open)));
   AssertTrue(InForce(*facility, 20260201).equals(StringBuffer().append(open).append(L',').append(bounded)));
   AssertTrue(InForce(*facility, 20260214).equals(StringBuffer().append(open).append(L',').append(bounded)));
   AssertTrue(InForce(*facility, 20260215).equals(StringBuffer().append(open).append(L',').append(bounded).append(L',').append(singleDay)));
   AssertTrue(InForce(*facility, 20260216).equals(StringBuffer().append(open).append(L',').append(bounded)));
   AssertTrue(InForce(*facility, 20260228).equals(StringBuffer().append(open).append(L',').append(bounded)));
   AssertTrue(InForce(*facility, 20260301).equals(StringBuffer().append(open).append(L',').append(deduct)));
   AssertTrue(InForce(*facility, 20991231).equals(StringBuffer().append(open).append(L',').append(deduct)));
   AssertTrue(InForce(*otherFacility, 20260301).equals(StringBuffer().append(other)));

   std::vector<ProxyDeclaration> inForce;
   AssertTrue(GetProxyDeclarationsInForce(facility->getId(), 20260301, &inForce));
   AssertEquals(static_cast<int>(inForce.size()), 2);
   AssertEquals(inForce[0].slotTag, L"eed.eit");
   AssertTrue(inForce[0].component == EnergyComponent::EIT);
   AssertTrue(inForce[0].kind == ProxyKind::ADD);
   AssertTrue(inForce[0].dailyQuantity == 120.5);
   AssertTrue(inForce[1].component == EnergyComponent::EDC_GROSS);
   AssertTrue(inForce[1].kind == ProxyKind::DEDUCT);

   EndTest();

   StartTest(L"KPI proxy declarations - supersede and end");

   // New quantity from 1 April: old declaration is no longer in force on any day
   uint32_t replacement = 0;
   AssertEquals(SupersedeProxyDeclaration(*facility, open, 150, 20260110, 0, L"floor extended", nullptr, &replacement), RCC_SUCCESS);
   AssertTrue(replacement > other);
   AssertTrue(InForce(*facility, 20260110).equals(StringBuffer().append(replacement)));
   AssertTrue(LoadProxyDeclarations(facility->getId(), &records));
   AssertEquals(static_cast<int>(records.size()), 5);
   AssertEquals(records[0].supersededBy, replacement);
   AssertTrue(records[0].dailyQuantity == 120.5);   // superseded record is otherwise untouched
   AssertEquals(records[0].justification, L"unmetered office floor");
   AssertEquals(records[4].id, replacement);
   AssertEquals(records[4].slotTag, L"eed.eit");
   AssertTrue(records[4].kind == ProxyKind::ADD);
   AssertTrue(records[4].dailyQuantity == 150);
   AssertEquals(records[4].supersededBy, static_cast<uint32_t>(0));

   // Record can be superseded once; invalid content supersedes nothing
   uint32_t ignored = 0;
   AssertEquals(SupersedeProxyDeclaration(*facility, open, 1, 20260110, 0, L"again", nullptr, &ignored), RCC_INVALID_ARGUMENT);
   AssertEquals(SupersedeProxyDeclaration(*facility, replacement, -1, 20260110, 0, L"negative", nullptr, &ignored), RCC_INVALID_ARGUMENT);
   AssertEquals(SupersedeProxyDeclaration(*facility, replacement, 1, 20260110, 0, L"", nullptr, &ignored), RCC_INVALID_ARGUMENT);
   AssertEquals(SupersedeProxyDeclaration(*facility, 4000000000U, 1, 20260110, 0, L"missing", nullptr, &ignored), RCC_INVALID_ARGUMENT);
   StringBuffer errorText;
   AssertEquals(SupersedeProxyDeclaration(*otherFacility, replacement, 1, 20260110, 0, L"other facility", nullptr, &ignored, &errorText), RCC_INVALID_ARGUMENT);
   AssertEquals(errorText.cstr(), L"Facility has no proxy declaration with given ID");
   AssertTrue(InForce(*facility, 20260110).equals(StringBuffer().append(replacement)));

   // End on 30 June: in force through that day
   uint32_t ended = 0;
   AssertEquals(EndProxyDeclaration(*facility, replacement, 20260630, nullptr, &ended), RCC_SUCCESS);
   AssertTrue(InForce(*facility, 20260630).equals(StringBuffer().append(deduct).append(L',').append(ended)));
   AssertTrue(InForce(*facility, 20260701).equals(StringBuffer().append(deduct)));
   AssertTrue(LoadProxyDeclarations(facility->getId(), &records));
   AssertEquals(static_cast<int>(records.size()), 6);
   AssertEquals(records[5].id, ended);
   AssertTrue(records[5].dailyQuantity == 150);
   AssertEquals(records[5].validFrom, 20260110);
   AssertEquals(records[5].validTo, 20260630);
   AssertEquals(records[5].justification, L"floor extended");
   AssertEquals(records[4].supersededBy, ended);

   AssertEquals(EndProxyDeclaration(*facility, replacement, 20260731, nullptr, &ignored), RCC_INVALID_ARGUMENT);   // already superseded
   AssertEquals(EndProxyDeclaration(*facility, ended, 20260109, nullptr, &ignored), RCC_INVALID_ARGUMENT);   // before the first day
   AssertEquals(EndProxyDeclaration(*facility, ended, 0, nullptr, &ignored), RCC_INVALID_ARGUMENT);
   AssertEquals(EndProxyDeclaration(*facility, ended, 20260631, nullptr, &ignored), RCC_INVALID_ARGUMENT);
   AssertEquals(EndProxyDeclaration(*facility, 4000000000U, 20260630, nullptr, &ignored), RCC_INVALID_ARGUMENT);

   // Deduction cannot be continued once the slot is no longer metered
   SetSlotState(*facility, L"eed.edc", SlotState::ABSENT);
   AssertEquals(SupersedeProxyDeclaration(*facility, deduct, 50, 20260301, 0, L"more tenants", nullptr, &ignored), RCC_INVALID_ARGUMENT);
   AssertTrue(InForce(*facility, 20260701).equals(StringBuffer().append(deduct)));

   // It can still be ended, but not extended
   uint32_t endedDeduct = 0;
   AssertEquals(EndProxyDeclaration(*facility, deduct, 20260731, nullptr, &endedDeduct), RCC_SUCCESS);
   AssertTrue(InForce(*facility, 20260731).equals(StringBuffer().append(endedDeduct)));
   AssertTrue(InForce(*facility, 20260801).isEmpty());
   AssertEquals(EndProxyDeclaration(*facility, endedDeduct, 20260831, nullptr, &ignored), RCC_INVALID_ARGUMENT);
   AssertEquals(EndProxyDeclaration(*facility, endedDeduct, 20260630, nullptr, &ignored), RCC_SUCCESS);

   AssertTrue(LoadProxyDeclarations(otherFacility->getId(), &records));
   AssertEquals(static_cast<int>(records.size()), 1);

   EndTest();
}
