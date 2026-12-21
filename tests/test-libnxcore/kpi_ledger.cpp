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
** Unit tests for energy attribute ledger parts that work without a server: qualification of entries under
** definition set EED-2026, totals over a window, and their effect on derived KPIs.
**
**/

#include <nms_common.h>
#include <nms_util.h>
#include <nxcpapi.h>
#include <nms_core.h>
#include <testtools.h>
#include <algorithm>
#include <cmath>

/**
 * Compare floating point numbers
 */
static bool IsClose(double a, double b)
{
   return fabs(a - b) <= 1e-9 * std::max(1.0, std::max(fabs(a), fabs(b)));
}

/**
 * Create ledger entry
 */
static LedgerEntry MakeEntry(uint32_t id, LedgerEntryKind kind, LedgerEnergyType energyType, double quantity, int32_t periodFrom, int32_t periodTo,
      int32_t assetCommissioned = 0, int32_t productionFrom = 0, int32_t productionTo = 0, bool sameZone = false)
{
   LedgerEntry e;
   memset(&e, 0, sizeof(e));
   e.id = id;
   e.facilityId = 500;
   e.kind = kind;
   e.energyType = energyType;
   e.quantity = quantity;
   e.periodFrom = periodFrom;
   e.periodTo = periodTo;
   e.assetCommissioned = assetCommissioned;
   e.productionFrom = productionFrom;
   e.productionTo = productionTo;
   e.sameZone = sameZone;
   wcscpy(e.justification, L"test");
   return e;
}

/**
 * Create declaration of granularity of guarantees of origin
 */
static FacilityDeclaration MakeGranularity(int32_t effectiveFrom, const wchar_t *value)
{
   FacilityDeclaration d;
   memset(&d, 0, sizeof(d));
   wcscpy(d.key, L"goGranularity");
   d.effectiveFrom = effectiveFrom;
   wcscpy(d.value, value);
   return d;
}

/**
 * Add records of one day with given IT and total energy
 */
static void AddDay(std::vector<KpiDailyRecord> *records, int32_t day, double eit, double edcGross)
{
   for(int i = 0; i < ENERGY_COMPONENT_COUNT; i++)
   {
      KpiDailyRecord r;
      memset(&r.basis, 0, sizeof(r.basis));
      r.inputDigest[0] = 0;
      r.computedAt = 0;
      r.facilityId = 500;
      r.day = day;
      r.component = static_cast<EnergyComponent>(i);
      r.value = (r.component == EnergyComponent::EIT) ? eit : ((r.component == EnergyComponent::EDC_GROSS) ? edcGross : 0);
      r.attributes.methodId = 1;
      r.state = KpiDayState::SETTLED;
      r.basis.lowest = (r.component == EnergyComponent::EIT) ? 2 : -1;
      r.basis.share[2] = (r.component == EnergyComponent::EIT) ? 1 : 0;
      records->push_back(r);
   }
}

#define QUANTITY(w, q) ((w).quantities[static_cast<int>(RegQuantity::q)])
#define KPI(w, k) ((w).kpis[static_cast<int>(KpiId::k)])
#define QUALIFIES_AS(q, name) ((q).quantity == static_cast<int16_t>(RegQuantity::name))

/**
 * Test energy attribute ledger
 */
void TestKpiLedger()
{
   const RegulatoryDefinitionSet *set = FindDefinitionSet(L"EED-2026");
   AssertNotNull(set);
   AssertEquals(set->parameters().ncMaxAssetAgeYears, 10);

   const LedgerEntryKind PPA = LedgerEntryKind::PPA, GOO = LedgerEntryKind::GOO, OS_ADJ = LedgerEntryKind::OS_ADJ;
   const LedgerEnergyType RES = LedgerEnergyType::RENEWABLE, NUC = LedgerEnergyType::NUCLEAR;

   std::vector<FacilityDeclaration> none;
   std::vector<FacilityDeclaration> annual;
   annual.push_back(MakeGranularity(20200101, L"ANNUAL"));

   StartTest(_T("KPI ledger - kinds and energy types"));
   {
      LedgerQualification q = set->qualify(MakeEntry(1, PPA, RES, 1000, 20260101, 20261231), 2026, none);
      AssertTrue(QUALIFIES_AS(q, ERES_PPA));
      AssertTrue(IsClose(q.volume, 1000));
      AssertFalse(q.nc);
      AssertTrue(q.reason == LedgerReason::ASSET_AGE_UNKNOWN);

      q = set->qualify(MakeEntry(2, PPA, NUC, 1000, 20260101, 20261231, 20200101), 2026, none);
      AssertTrue(QUALIFIES_AS(q, ENUC_PPA));
      AssertTrue(q.reason == LedgerReason::NONE);

      q = set->qualify(MakeEntry(3, GOO, RES, 1000, 20260101, 20261231, 20200101, 20260101, 20261231), 2026, annual);
      AssertTrue(QUALIFIES_AS(q, ERES_GOO));
      q = set->qualify(MakeEntry(4, GOO, NUC, 1000, 20260101, 20261231, 20200101, 20260101, 20261231), 2026, annual);
      AssertTrue(QUALIFIES_AS(q, ENUC_GOO));

      // Adjustment adds to (or deducts from) energy generated on site and never feeds _NC quantities
      q = set->qualify(MakeEntry(5, OS_ADJ, RES, 50, 20260101, 20261231), 2026, none);
      AssertTrue(QUALIFIES_AS(q, ERES_OS));
      AssertTrue(IsClose(q.volume, 50));
      AssertFalse(q.nc);
      AssertTrue(q.reason == LedgerReason::NONE);
      q = set->qualify(MakeEntry(6, OS_ADJ, NUC, 50, 20260101, 20261231), 2026, none);
      AssertTrue(QUALIFIES_AS(q, ENUC_OS));
      q = set->qualify(MakeEntry(7, OS_ADJ, RES, -30, 20260101, 20261231), 2026, none);
      AssertTrue(QUALIFIES_AS(q, ERES_OS) && IsClose(q.volume, -30) && !q.nc && (q.reason == LedgerReason::NONE));

      AssertEquals(LedgerReasonName(LedgerReason::PRODUCTION_PERIOD_MISMATCH), L"PRODUCTION_PERIOD_MISMATCH");
      AssertEquals(LedgerReasonName(static_cast<LedgerReason>(99)), L"UNKNOWN");
      AssertEquals(static_cast<int>(LedgerReason::PRODUCTION_PERIOD_MISMATCH), 7);   // stored in snapshots
      AssertEquals(LedgerReasonName(LedgerReason::ZONE_NOT_MATCHED), L"ZONE_NOT_MATCHED");
      AssertEquals(LedgerReasonName(LedgerReason::ASSET_TOO_OLD), L"ASSET_TOO_OLD");
      AssertEquals(static_cast<int>(LedgerReason::ASSET_TOO_OLD), 9);
      AssertEquals(LedgerEntryKindName(GOO), L"GOO");
   }
   EndTest();

   StartTest(_T("KPI ledger - reporting year boundary"));
   {
      // 31 days in each year
      LedgerEntry e = MakeEntry(1, PPA, RES, 620, 20251201, 20260131, 20200101);
      LedgerQualification q = set->qualify(e, 2026, none);
      AssertTrue(QUALIFIES_AS(q, ERES_PPA));
      AssertTrue(IsClose(q.volume, 310));
      AssertTrue(q.reason == LedgerReason::PERIOD_PARTLY_OUTSIDE);
      q = set->qualify(e, 2025, none);
      AssertTrue(IsClose(q.volume, 310));
      q = set->qualify(e, 2027, none);
      AssertEquals(static_cast<int>(q.quantity), -1);
      AssertTrue(IsClose(q.volume, 0));
      AssertTrue(q.reason == LedgerReason::OUTSIDE_REPORT_YEAR);
      q = set->qualify(e, 2024, none);
      AssertTrue(q.reason == LedgerReason::OUTSIDE_REPORT_YEAR);

      // Leap year: 366 days, of them 60 in January and February
      q = set->qualify(MakeEntry(2, PPA, RES, 366, 20240101, 20241231, 20200101), 2024, none);
      AssertTrue(IsClose(q.volume, 366) && (q.reason == LedgerReason::NONE));
      q = set->qualify(MakeEntry(3, PPA, RES, 91, 20231201, 20240229, 20200101), 2024, none);
      AssertTrue(IsClose(q.volume, 60));
   }
   EndTest();

   StartTest(_T("KPI ledger - stricter (_NC) requirements"));
   {
      // For 2026 asset meets the age requirement if commissioned on January 1, 2016 or later
      LedgerQualification q = set->qualify(MakeEntry(1, PPA, RES, 100, 20260101, 20261231, 20160101), 2026, none);
      AssertTrue(q.nc && (q.reason == LedgerReason::NONE));
      q = set->qualify(MakeEntry(2, PPA, RES, 100, 20260101, 20261231, 20151231), 2026, none);
      AssertTrue(QUALIFIES_AS(q, ERES_PPA));
      AssertFalse(q.nc);
      AssertTrue(q.reason == LedgerReason::ASSET_TOO_OLD);
      q = set->qualify(MakeEntry(3, PPA, RES, 100, 20270101, 20271231, 20160101), 2027, none);
      AssertFalse(q.nc);
      AssertTrue(q.reason == LedgerReason::ASSET_TOO_OLD);
      q = set->qualify(MakeEntry(4, GOO, NUC, 100, 20260101, 20261231, 20250601, 20260101, 20261231, true), 2026, annual);
      AssertTrue(q.nc && (q.reason == LedgerReason::NONE));
      q = set->qualify(MakeEntry(5, GOO, NUC, 100, 20260101, 20261231, 0, 20260101, 20261231, true), 2026, annual);
      AssertTrue(QUALIFIES_AS(q, ENUC_GOO) && !q.nc && (q.reason == LedgerReason::ASSET_AGE_UNKNOWN));

      // Guarantee of origin from outside of bidding zone and Member State of the facility counts, but not for _NC
      q = set->qualify(MakeEntry(6, GOO, RES, 100, 20260101, 20261231, 20250601, 20260101, 20261231), 2026, annual);
      AssertTrue(QUALIFIES_AS(q, ERES_GOO) && IsClose(q.volume, 100) && !q.nc && (q.reason == LedgerReason::ZONE_NOT_MATCHED));

      // Pro rata remark takes precedence over failed _NC requirement
      q = set->qualify(MakeEntry(7, PPA, RES, 620, 20251201, 20260131, 20100101), 2026, none);
      AssertTrue(IsClose(q.volume, 310) && !q.nc && (q.reason == LedgerReason::PERIOD_PARTLY_OUTSIDE));
   }
   EndTest();

   StartTest(_T("KPI ledger - temporal matching of guarantees of origin"));
   {
      // Guarantee of origin that does not match in time counts in full, but not for _NC
      LedgerQualification q = set->qualify(MakeEntry(1, GOO, RES, 100, 20260101, 20261231, 20200101, 20260101, 20261231, true), 2026, none);
      AssertTrue(QUALIFIES_AS(q, ERES_GOO) && IsClose(q.volume, 100) && !q.nc);
      AssertTrue(q.reason == LedgerReason::GRANULARITY_NOT_DECLARED);

      // Declaration that takes effect after the reporting year does not count
      std::vector<FacilityDeclaration> late;
      late.push_back(MakeGranularity(20270101, L"ANNUAL"));
      q = set->qualify(MakeEntry(1, GOO, RES, 100, 20260101, 20261231, 20200101, 20260101, 20261231, true), 2026, late);
      AssertTrue(q.reason == LedgerReason::GRANULARITY_NOT_DECLARED);

      q = set->qualify(MakeEntry(2, GOO, RES, 100, 20260101, 20261231, 20200101, 0, 0, true), 2026, annual);
      AssertTrue(QUALIFIES_AS(q, ERES_GOO) && !q.nc && (q.reason == LedgerReason::PRODUCTION_PERIOD_MISSING));

      // Annual: covered period and production period within the same calendar year
      q = set->qualify(MakeEntry(3, GOO, RES, 100, 20260201, 20261130, 20200101, 20260301, 20260930, true), 2026, annual);
      AssertTrue(QUALIFIES_AS(q, ERES_GOO) && IsClose(q.volume, 100) && q.nc && (q.reason == LedgerReason::NONE));
      q = set->qualify(MakeEntry(4, GOO, RES, 100, 20260101, 20261231, 20200101, 20250101, 20251231, true), 2026, annual);
      AssertTrue(QUALIFIES_AS(q, ERES_GOO) && !q.nc && (q.reason == LedgerReason::PRODUCTION_PERIOD_MISMATCH));
      q = set->qualify(MakeEntry(5, GOO, RES, 100, 20260101, 20261231, 20200101, 20251201, 20260131, true), 2026, annual);
      AssertTrue(q.reason == LedgerReason::PRODUCTION_PERIOD_MISMATCH);
      // Covered period across the year boundary: pro rata remark is reported, _NC is still refused
      q = set->qualify(MakeEntry(6, GOO, RES, 100, 20251201, 20260131, 20200101, 20260101, 20260131, true), 2026, annual);
      AssertTrue(QUALIFIES_AS(q, ERES_GOO) && IsClose(q.volume, 50) && !q.nc && (q.reason == LedgerReason::PERIOD_PARTLY_OUTSIDE));
      q = set->qualify(MakeEntry(6, GOO, RES, 100, 20260101, 20260331, 20200101, 20260101, 20260331, true), 2026, std::vector<FacilityDeclaration>(1, MakeGranularity(20200101, L"MONTHLY")));
      AssertTrue(QUALIFIES_AS(q, ERES_GOO) && IsClose(q.volume, 100) && !q.nc && (q.reason == LedgerReason::PERIOD_EXCEEDS_GRANULARITY));

      // Granularity in force on December 31 of the reporting year: annual for 2026, monthly from 2027
      std::vector<FacilityDeclaration> changed = annual;
      changed.push_back(MakeGranularity(20270701, L"MONTHLY"));
      q = set->qualify(MakeEntry(7, GOO, RES, 100, 20260101, 20261231, 20200101, 20260101, 20261231, true), 2026, changed);
      AssertTrue(QUALIFIES_AS(q, ERES_GOO));
      q = set->qualify(MakeEntry(8, GOO, RES, 100, 20270101, 20271231, 20200101, 20270101, 20271231, true), 2027, changed);
      AssertTrue(q.reason == LedgerReason::PERIOD_EXCEEDS_GRANULARITY);
      q = set->qualify(MakeEntry(9, GOO, RES, 100, 20270301, 20270331, 20200101, 20270305, 20270320, true), 2027, changed);
      AssertTrue(QUALIFIES_AS(q, ERES_GOO) && IsClose(q.volume, 100) && q.nc);
      q = set->qualify(MakeEntry(10, GOO, RES, 100, 20270301, 20270331, 20200101, 20270401, 20270430, true), 2027, changed);
      AssertTrue(q.reason == LedgerReason::PRODUCTION_PERIOD_MISMATCH);
      q = set->qualify(MakeEntry(11, GOO, RES, 100, 20270301, 20270331, 20200101, 20260301, 20260331, true), 2027, changed);
      AssertTrue(q.reason == LedgerReason::PRODUCTION_PERIOD_MISMATCH);

      // Daily and hourly: one day
      for(const wchar_t *value : { L"DAILY", L"HOURLY" })
      {
         std::vector<FacilityDeclaration> daily;
         daily.push_back(MakeGranularity(20200101, value));
         q = set->qualify(MakeEntry(12, GOO, RES, 100, 20260305, 20260305, 20200101, 20260305, 20260305, true), 2026, daily);
         AssertTrue(QUALIFIES_AS(q, ERES_GOO) && IsClose(q.volume, 100) && q.nc);
         q = set->qualify(MakeEntry(13, GOO, RES, 100, 20260305, 20260306, 20200101, 20260305, 20260305, true), 2026, daily);
         AssertTrue(q.reason == LedgerReason::PERIOD_EXCEEDS_GRANULARITY);
         q = set->qualify(MakeEntry(14, GOO, RES, 100, 20260305, 20260305, 20200101, 20260304, 20260305, true), 2026, daily);
         AssertTrue(q.reason == LedgerReason::PRODUCTION_PERIOD_MISMATCH);
      }

      // Granularity does not apply to power purchase agreements
      q = set->qualify(MakeEntry(15, PPA, RES, 100, 20260101, 20261231, 20200101), 2026, none);
      AssertTrue(QUALIFIES_AS(q, ERES_PPA));
   }
   EndTest();

   StartTest(_T("KPI ledger - totals and KPIs"));
   {
      std::vector<LedgerEntry> entries;
      entries.push_back(MakeEntry(1, PPA, RES, 3650, 20260101, 20261231, 20200101));
      entries.push_back(MakeEntry(2, GOO, RES, 1825, 20260101, 20261231, 20100101, 20260101, 20261231));
      entries.push_back(MakeEntry(3, PPA, NUC, 7300, 20260101, 20261231));
      entries.push_back(MakeEntry(4, OS_ADJ, RES, 365, 20260101, 20261231));
      entries.push_back(MakeEntry(5, PPA, RES, 99999, 20260101, 20261231, 20200101));
      entries[4].supersededBy = 6;
      entries.push_back(MakeEntry(7, GOO, NUC, 365, 20260101, 20261231, 20200101));   // no production period: counts, not for _NC

      LedgerTotals totals;
      std::vector<LedgerContribution> contributions;
      SumLedgerEntries(entries, annual, *set, 20260101, 20261231, &totals, &contributions);
      AssertEquals(static_cast<int>(contributions.size()), 5);   // superseded entry is left out
      AssertTrue(IsClose(totals.eresPpa, 3650) && IsClose(totals.eresPpaNc, 3650));
      AssertTrue(IsClose(totals.eresGoo, 1825) && IsClose(totals.eresGooNc, 0));
      AssertTrue(IsClose(totals.enucPpa, 7300) && IsClose(totals.enucPpaNc, 0));
      AssertTrue(IsClose(totals.enucGoo, 365) && IsClose(totals.enucGooNc, 0));
      AssertTrue(IsClose(totals.osAdjRes, 365) && IsClose(totals.osAdjNuc, 0));
      AssertEquals(contributions[4].entry.id, static_cast<uint32_t>(7));
      AssertEquals(contributions[4].reportYear, 2026);
      AssertTrue(contributions[4].qualification.reason == LedgerReason::PRODUCTION_PERIOD_MISSING);
      AssertTrue(IsClose(contributions[4].windowVolume, 365));
      AssertTrue(IsClose(contributions[0].windowVolume, 3650));

      // Two days get 2/365 of volumes of the year
      SumLedgerEntries(entries, annual, *set, 20260301, 20260302, &totals, &contributions);
      AssertEquals(static_cast<int>(contributions.size()), 5);
      AssertTrue(IsClose(totals.eresPpa, 20) && IsClose(totals.eresPpaNc, 20) && IsClose(totals.eresGoo, 10) && IsClose(totals.enucPpa, 40) && IsClose(totals.enucGoo, 2) && IsClose(totals.osAdjRes, 2));
      AssertTrue(IsClose(contributions[0].qualification.volume, 3650) && IsClose(contributions[0].windowVolume, 20));

      std::vector<KpiDailyRecord> records;
      AddDay(&records, 20260301, 40, 50);
      AddDay(&records, 20260302, 40, 50);
      KpiWindow w;
      DeriveKpiWindowFromRecords(records, 20260301, 20260302, *set, LedgerTotals(), &w);
      AssertTrue(IsClose(QUANTITY(w, EDC).value, 100));
      AssertTrue(IsClose(KPI(w, REF).value, 0) && IsClose(KPI(w, LEEF).value, 0));
      AssertTrue(w.ledger.empty());

      DeriveKpiWindowFromRecords(records, 20260301, 20260302, *set, totals, &w);
      AssertTrue(IsClose(QUANTITY(w, ERES_PPA).value, 20) && IsClose(QUANTITY(w, ERES_PPA_NC).value, 20));
      AssertTrue(IsClose(QUANTITY(w, ERES_GOO).value, 10) && IsClose(QUANTITY(w, ERES_GOO_NC).value, 0));
      AssertTrue(IsClose(QUANTITY(w, ENUC_PPA).value, 40));
      AssertTrue(IsClose(QUANTITY(w, ERES_OS).value, 2));
      AssertTrue(IsClose(QUANTITY(w, ENUC_GOO).value, 2) && IsClose(QUANTITY(w, ENUC_GOO_NC).value, 0));
      AssertTrue(IsClose(QUANTITY(w, ERES_TOT).value, 32) && IsClose(QUANTITY(w, ELE_TOT).value, 74));
      AssertTrue(IsClose(KPI(w, REF).value, 0.32) && IsClose(KPI(w, LEEF).value, 0.74));

      // Negative adjustment deducts metered on-site generation whose guarantees of origin are not owned and cancelled
      std::vector<LedgerEntry> deduction = entries;
      deduction.push_back(MakeEntry(9, OS_ADJ, RES, -1095, 20260101, 20261231));
      LedgerTotals deductionTotals;
      SumLedgerEntries(deduction, annual, *set, 20260301, 20260302, &deductionTotals, &contributions);
      AssertTrue(IsClose(deductionTotals.osAdjRes, -4));
      DeriveKpiWindowFromRecords(records, 20260301, 20260302, *set, deductionTotals, &w);
      AssertTrue(IsClose(QUANTITY(w, ERES_OS).value, -4) && IsClose(QUANTITY(w, ERES_TOT).value, 26));

      // REF is limited to 1
      entries.push_back(MakeEntry(8, PPA, RES, 365000, 20260101, 20261231, 20200101));
      SumLedgerEntries(entries, annual, *set, 20260301, 20260302, &totals, &contributions);
      DeriveKpiWindowFromRecords(records, 20260301, 20260302, *set, totals, &w);
      AssertTrue(IsClose(QUANTITY(w, ERES_TOT).value, 2032));
      AssertTrue(IsClose(KPI(w, REF).value, 1));
      AssertTrue(KPI(w, LEEF).value > 1);
   }
   EndTest();

   StartTest(_T("KPI ledger - share of a window"));
   {
      std::vector<LedgerEntry> entries;
      entries.push_back(MakeEntry(1, PPA, RES, 3650, 20260101, 20261231, 20200101));
      LedgerTotals totals;
      std::vector<LedgerContribution> contributions;

      // Month gets its share by days
      SumLedgerEntries(entries, none, *set, 20260101, 20260131, &totals, &contributions);
      AssertTrue(IsClose(totals.eresPpa, 310));
      SumLedgerEntries(entries, none, *set, 20260201, 20260228, &totals, &contributions);
      AssertTrue(IsClose(totals.eresPpa, 280));

      // Window that does not touch covered period
      SumLedgerEntries(entries, none, *set, 20250101, 20251231, &totals, &contributions);
      AssertTrue(contributions.empty() && IsClose(totals.eresPpa, 0));

      // Window over two years: one contribution per entry and year
      entries.push_back(MakeEntry(2, PPA, RES, 7300, 20250101, 20251231, 20200101));
      SumLedgerEntries(entries, none, *set, 20251201, 20260131, &totals, &contributions);
      AssertEquals(static_cast<int>(contributions.size()), 2);
      AssertEquals(contributions[0].reportYear, 2026);
      AssertEquals(contributions[1].reportYear, 2025);
      AssertTrue(IsClose(contributions[0].windowVolume, 310) && IsClose(contributions[1].windowVolume, 620));
      AssertTrue(IsClose(totals.eresPpa, 930));

      // Entry over two years (184 days in 2025, 181 in 2026): qualified for each year, 31 days of each in the window
      entries.clear();
      entries.push_back(MakeEntry(3, PPA, NUC, 3650, 20250701, 20260630, 20200101));
      SumLedgerEntries(entries, none, *set, 20251201, 20260131, &totals, &contributions);
      AssertEquals(static_cast<int>(contributions.size()), 2);
      AssertEquals(contributions[0].reportYear, 2025);
      AssertTrue(IsClose(contributions[0].qualification.volume, 1840) && IsClose(contributions[0].windowVolume, 310));
      AssertTrue(contributions[0].qualification.reason == LedgerReason::PERIOD_PARTLY_OUTSIDE);
      AssertEquals(contributions[1].reportYear, 2026);
      AssertTrue(IsClose(contributions[1].qualification.volume, 1810) && IsClose(contributions[1].windowVolume, 310));
      AssertTrue(IsClose(totals.enucPpa, 620) && IsClose(totals.enucPpaNc, 620));

      // Calendar year gets exactly the volume qualifying in that year
      SumLedgerEntries(entries, none, *set, 20260101, 20261231, &totals, &contributions);
      AssertTrue(IsClose(totals.enucPpa, 1810));
   }
   EndTest();
}
