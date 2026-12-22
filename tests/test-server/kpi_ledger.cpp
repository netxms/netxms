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
** File: kpi_ledger.cpp
**
** Tests for energy attribute ledger: validation, append-only store with supersede chain, and derivation
** of a window from stored entries.
**
**/

#include <nms_common.h>
#include <nms_util.h>
#include <nxcpapi.h>
#include <nms_core.h>
#include <testtools.h>
#include <cmath>

/**
 * Create valid ledger entry: power purchase agreement for renewable energy over 2026
 */
static LedgerEntry MakeEntry(double quantity)
{
   LedgerEntry e;
   memset(&e, 0, sizeof(e));
   e.kind = LedgerEntryKind::PPA;
   e.energyType = LedgerEnergyType::RENEWABLE;
   e.quantity = quantity;
   e.periodFrom = 20260101;
   e.periodTo = 20261231;
   e.assetCommissioned = 20200515;
   wcscpy(e.externalRef, L"PPA-2026/17");
   wcscpy(e.justification, L"  contract with wind farm  ");
   return e;
}

/**
 * Check that entry is refused
 */
static void AssertRefused(const Facility& facility, const LedgerEntry& entry)
{
   uint32_t id = 0;
   AssertEquals(AddKpiLedgerEntry(facility, entry, nullptr, &id), RCC_INVALID_ARGUMENT);
   AssertEquals(id, static_cast<uint32_t>(0));
}

/**
 * Test energy attribute ledger store
 */
void TestKpiLedgerStore()
{
   StartTest(L"KPI ledger - validation");

   shared_ptr<Facility> facility = make_shared<Facility>(L"kpi-ledger-facility");
   NetObjInsert(facility, true, false);
   shared_ptr<Facility> otherFacility = make_shared<Facility>(L"kpi-ledger-other-facility");
   NetObjInsert(otherFacility, true, false);

   LedgerEntry e = MakeEntry(-1);
   AssertRefused(*facility, e);
   e = MakeEntry(NAN);
   AssertRefused(*facility, e);
   e = MakeEntry(INFINITY);
   AssertRefused(*facility, e);
   e = MakeEntry(100);
   e.kind = static_cast<LedgerEntryKind>('7');
   AssertRefused(*facility, e);
   e = MakeEntry(100);
   e.energyType = static_cast<LedgerEnergyType>('2');
   AssertRefused(*facility, e);
   e = MakeEntry(100);
   e.periodFrom = 20260230;
   AssertRefused(*facility, e);
   e = MakeEntry(100);
   e.periodTo = 20251231;   // before the first day
   AssertRefused(*facility, e);
   e = MakeEntry(100);
   e.periodTo = 0;
   AssertRefused(*facility, e);
   e = MakeEntry(100);
   e.assetCommissioned = 20201301;
   AssertRefused(*facility, e);
   e = MakeEntry(100);
   e.productionFrom = 20260101;   // production period only for guarantees of origin
   e.productionTo = 20261231;
   AssertRefused(*facility, e);
   e = MakeEntry(100);
   e.kind = LedgerEntryKind::GOO;
   e.productionFrom = 20260101;   // half of production period
   AssertRefused(*facility, e);
   e.productionTo = 20251231;
   AssertRefused(*facility, e);
   e = MakeEntry(100);
   e.kind = LedgerEntryKind::OS_ADJ;   // adjustment has no production asset
   AssertRefused(*facility, e);
   e = MakeEntry(-100);
   e.kind = LedgerEntryKind::OS_ADJ;   // no metered nuclear generation to deduct from
   e.energyType = LedgerEnergyType::NUCLEAR;
   e.assetCommissioned = 0;
   AssertRefused(*facility, e);
   e = MakeEntry(100);
   wcscpy(e.justification, L"   ");
   AssertRefused(*facility, e);
   e = MakeEntry(100);
   e.sameZone = true;   // bidding zone or Member State of production only for guarantees of origin
   AssertRefused(*facility, e);

   std::vector<LedgerEntry> entries;
   AssertTrue(LoadKpiLedgerEntries(facility->getId(), &entries));
   AssertTrue(entries.empty());
   EndTest();

   StartTest(L"KPI ledger - add and supersede");

   uint32_t id1 = 0, id2 = 0, id3 = 0, id4 = 0;
   AssertEquals(AddKpiLedgerEntry(*facility, MakeEntry(3650), nullptr, &id1), RCC_SUCCESS);
   AssertTrue(id1 != 0);

   e = MakeEntry(1000);
   e.kind = LedgerEntryKind::GOO;
   e.energyType = LedgerEnergyType::NUCLEAR;
   e.assetCommissioned = 20250101;
   e.productionFrom = 20260301;
   e.productionTo = 20260331;
   e.sameZone = true;
   e.externalRef[0] = 0;
   AssertEquals(AddKpiLedgerEntry(*facility, e, nullptr, &id2), RCC_SUCCESS);
   AssertEquals(id2, id1 + 1);

   // Entry of another facility and entry over the end of the year
   e = MakeEntry(620);
   e.periodFrom = 20261201;
   e.periodTo = 20270131;
   AssertEquals(AddKpiLedgerEntry(*otherFacility, MakeEntry(77), nullptr, &id3), RCC_SUCCESS);
   AssertEquals(AddKpiLedgerEntry(*facility, e, nullptr, &id4), RCC_SUCCESS);

   AssertTrue(LoadKpiLedgerEntries(facility->getId(), &entries));
   AssertEquals(static_cast<int>(entries.size()), 3);
   AssertEquals(entries[0].id, id1);
   AssertEquals(entries[0].facilityId, facility->getId());
   AssertTrue(entries[0].kind == LedgerEntryKind::PPA);
   AssertTrue(entries[0].energyType == LedgerEnergyType::RENEWABLE);
   AssertTrue(entries[0].quantity == 3650);
   AssertEquals(entries[0].periodFrom, 20260101);
   AssertEquals(entries[0].periodTo, 20261231);
   AssertEquals(entries[0].assetCommissioned, 20200515);
   AssertEquals(entries[0].productionFrom, 0);
   AssertFalse(entries[0].sameZone);
   AssertEquals(entries[0].externalRef, L"PPA-2026/17");
   AssertEquals(entries[0].justification, L"contract with wind farm");   // trimmed
   AssertEquals(entries[0].createdBy, static_cast<uint32_t>(0));
   AssertTrue(entries[0].createdAt >= time(nullptr) - 60);
   AssertEquals(entries[0].supersededBy, static_cast<uint32_t>(0));
   AssertTrue(entries[1].kind == LedgerEntryKind::GOO);
   AssertTrue(entries[1].energyType == LedgerEnergyType::NUCLEAR);
   AssertEquals(entries[1].productionFrom, 20260301);
   AssertEquals(entries[1].productionTo, 20260331);
   AssertTrue(entries[1].sameZone);
   AssertEquals(entries[1].externalRef, L"");

   // Correction: new entry, old one stays and points to it
   uint32_t id5 = 0, id6 = 0;
   e = MakeEntry(7300);
   e.assetCommissioned = 20100101;
   wcscpy(e.justification, L"quantity corrected by final invoice");
   AssertEquals(SupersedeKpiLedgerEntry(*facility, id1, e, nullptr, &id5), RCC_SUCCESS);
   AssertTrue(id5 > id4);
   AssertEquals(SupersedeKpiLedgerEntry(*facility, id1, e, nullptr, &id6), RCC_INVALID_ARGUMENT);   // already superseded
   AssertEquals(SupersedeKpiLedgerEntry(*facility, id5 + 1000, e, nullptr, &id6), RCC_INVALID_ARGUMENT);
   e.quantity = -5;
   AssertEquals(SupersedeKpiLedgerEntry(*facility, id5, e, nullptr, &id6), RCC_INVALID_ARGUMENT);
   AssertEquals(id6, static_cast<uint32_t>(0));

   AssertTrue(LoadKpiLedgerEntries(facility->getId(), &entries));
   AssertEquals(static_cast<int>(entries.size()), 4);
   AssertEquals(entries[0].supersededBy, id5);
   AssertTrue(entries[0].quantity == 3650);
   AssertEquals(entries[3].id, id5);
   AssertEquals(entries[3].facilityId, facility->getId());
   AssertTrue(entries[3].quantity == 7300);
   AssertEquals(entries[3].supersededBy, static_cast<uint32_t>(0));
   EndTest();

   StartTest(L"KPI ledger - current entries of a range");

   AssertTrue(ReadKpiLedgerEntries(facility->getId(), 20260101, 20261231, &entries));
   AssertEquals(static_cast<int>(entries.size()), 3);   // superseded entry is left out
   AssertEquals(entries[0].id, id2);
   AssertEquals(entries[1].id, id4);
   AssertEquals(entries[2].id, id5);
   AssertTrue(ReadKpiLedgerEntries(facility->getId(), 20270101, 20270115, &entries));
   AssertEquals(static_cast<int>(entries.size()), 1);
   AssertEquals(entries[0].id, id4);
   AssertTrue(ReadKpiLedgerEntries(facility->getId(), 20270201, 20271231, &entries));
   AssertTrue(entries.empty());
   AssertTrue(ReadKpiLedgerEntries(facility->getId(), 20250101, 20260101, &entries));
   AssertEquals(static_cast<int>(entries.size()), 2);
   AssertTrue(ReadKpiLedgerEntries(otherFacility->getId(), 20260101, 20261231, &entries));
   AssertEquals(static_cast<int>(entries.size()), 1);
   AssertEquals(entries[0].id, id3);
   EndTest();

   StartTest(L"KPI ledger - derivation of a window");

   // Two settled days with EDC of 50 kWh each
   for(int32_t day = 20260301; day <= 20260302; day++)
   {
      KpiDailyRecord records[ENERGY_COMPONENT_COUNT];
      for(int i = 0; i < ENERGY_COMPONENT_COUNT; i++)
      {
         KpiDailyRecord *r = &records[i];
         r->facilityId = facility->getId();
         r->day = day;
         r->component = static_cast<EnergyComponent>(i);
         r->value = (r->component == EnergyComponent::EIT) ? 40 : ((r->component == EnergyComponent::EDC_GROSS) ? 50 : 0);
         r->attributes = SampleAttributes();
         r->attributes.methodId = 7;
         r->state = KpiDayState::SETTLED;
         r->basis.lowest = (i == 0) ? 2 : -1;
         memset(r->basis.share, 0, sizeof(r->basis.share));
         strcpy(r->inputDigest, "ledger-test");
         r->computedAt = 1770000000;
      }
      AssertTrue(WriteKpiDailyRecords(records, std::vector<ComputationDiagnostic>()));
   }

   // Guarantee of origin counts without declared granularity (1000 * 2 / 365), but not for _NC
   KpiWindow w;
   AssertTrue(DeriveKpiWindow(*facility, 20260301, 20260302, nullptr, &w));
   AssertEquals(static_cast<int>(w.ledger.size()), 2);   // entries 2 and 5; entry 4 does not cover the window
   AssertEquals(w.ledger[0].entry.id, id2);
   AssertTrue(w.ledger[0].qualification.reason == LedgerReason::GRANULARITY_NOT_DECLARED);
   AssertFalse(w.ledger[0].qualification.nc);
   AssertEquals(static_cast<int>(w.ledgerEntryIds.size()), 2);
   AssertTrue(fabs(w.quantities[static_cast<int>(RegQuantity::ERES_PPA)].value - 40) < 1e-9);   // 7300 * 2 / 365
   AssertTrue(fabs(w.quantities[static_cast<int>(RegQuantity::ERES_PPA_NC)].value) < 1e-9);    // asset of 2010
   AssertTrue(fabs(w.quantities[static_cast<int>(RegQuantity::ENUC_GOO)].value - 2000.0 / 365) < 1e-9);
   AssertTrue(fabs(w.quantities[static_cast<int>(RegQuantity::ENUC_GOO_NC)].value) < 1e-9);
   AssertTrue(fabs(w.kpis[static_cast<int>(KpiId::REF)].value - 0.4) < 1e-9);
   AssertTrue(fabs(w.kpis[static_cast<int>(KpiId::LEEF)].value - (40 + 2000.0 / 365) / 100) < 1e-9);

   // With annual granularity it meets the stricter requirements as well
   AssertEquals(SetFacilityDeclaration(*facility, L"goGranularity", 20260101, L"ANNUAL", nullptr), RCC_SUCCESS);
   AssertTrue(DeriveKpiWindow(*facility, 20260301, 20260302, nullptr, &w));
   AssertEquals(static_cast<int>(w.ledgerEntryIds.size()), 2);
   AssertTrue(w.ledger[0].qualification.nc && (w.ledger[0].qualification.reason == LedgerReason::NONE));
   AssertTrue(fabs(w.quantities[static_cast<int>(RegQuantity::ENUC_GOO)].value - 2000.0 / 365) < 1e-9);
   AssertTrue(fabs(w.quantities[static_cast<int>(RegQuantity::ENUC_GOO_NC)].value - 2000.0 / 365) < 1e-9);
   AssertTrue(fabs(w.kpis[static_cast<int>(KpiId::REF)].value - 0.4) < 1e-9);
   AssertTrue(fabs(w.kpis[static_cast<int>(KpiId::LEEF)].value - (40 + 2000.0 / 365) / 100) < 1e-9);

   // Negative on-site adjustment is stored as given
   uint32_t id7 = 0;
   e = MakeEntry(-10);
   e.kind = LedgerEntryKind::OS_ADJ;
   e.assetCommissioned = 0;
   AssertEquals(AddKpiLedgerEntry(*otherFacility, e, nullptr, &id7), RCC_SUCCESS);
   bool found = false;
   LedgerEntry stored;
   AssertTrue(FindKpiLedgerEntry(id7, &stored, &found));
   AssertTrue(found && (stored.quantity == -10) && (stored.kind == LedgerEntryKind::OS_ADJ));

   // Facility without entries
   AssertTrue(LoadKpiLedgerEntries(otherFacility->getId() + 100000, &entries));
   AssertTrue(entries.empty());
   EndTest();

   otherFacility->deleteObject();
   facility->deleteObject();
}
