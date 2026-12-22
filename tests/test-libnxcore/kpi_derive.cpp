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
** File: kpi_derive.cpp
**
** Unit tests for KPI engine parts that work without a server: digest of computation input,
** window derivation, composition under definition set EED-2026 and rating classes.
**
**/

#include <nms_common.h>
#include <nms_util.h>
#include <nxcpapi.h>
#include <nms_core.h>
#include <testtools.h>
#include <algorithm>
#include <functional>
#include <cmath>

/**
 * Create series for digest test
 */
static ResolvedSeries MakeSeries(uint32_t dciId, const wchar_t *tag, EnergyComponent component)
{
   ResolvedSeries s;
   memset(&s.binding, 0, sizeof(ResolvedBinding));
   wcscpy(s.binding.slotTag, tag);
   wcscpy(s.binding.qualifier, L"A");
   s.binding.component = component;
   s.binding.role = BindingRole::PRIMARY;
   s.binding.kind = SeriesKind::COUNTER;
   s.binding.unitFactor = 0.001;
   s.binding.nominalInterval = 60;
   s.binding.ratedPower = 5000;
   s.binding.measurementBasis = 2;
   s.binding.dciId = dciId;
   s.binding.ownerId = 100;
   s.binding.bindingObjectId = 200;
   s.binding.bindingObjectClass = OBJECT_POWERDOMAIN;
   for(int i = 0; i < 4; i++)
   {
      AttributedSample sample;
      sample.timestamp = Timestamp::fromTime(1770000000 + (3 - i) * 60);   // newest first
      sample.value = 1000.5 + dciId + i;
      if (i == 1)
      {
         sample.attributes.quality = SampleQuality::ESTIMATED;
         sample.attributes.bounded = true;
         sample.attributes.lower = 990;
         sample.attributes.upper = 1010;
         sample.attributes.completeness = 0.75;
         sample.attributes.methodId = 3;
      }
      s.samples.push_back(sample);
   }
   return s;
}

/**
 * Create input for digest test
 */
static ComputationInput MakeInput()
{
   ComputationInput input;
   input.facilityId = 500;
   input.dayStart = 1770000000;
   input.dayEnd = 1770086400;
   input.marginSeconds = 3600;
   input.series.push_back(MakeSeries(11, L"eed.eit", EnergyComponent::EIT));
   input.series.push_back(MakeSeries(12, L"eed.edc", EnergyComponent::EDC_GROSS));
   input.series.push_back(MakeSeries(13, L"eed.win", EnergyComponent::WIN));

   static const wchar_t *tags[] = { L"eed.edc", L"eed.eit", L"eed.win" };
   for(int i = 0; i < 3; i++)
   {
      MeteringProfileEntry e;
      memset(&e, 0, sizeof(e));
      wcscpy(e.slotTag, tags[i]);
      e.component = static_cast<EnergyComponent>(i);
      e.state = SlotState::METERED;
      e.expectedBindings = 1;
      e.summingClass = OBJECT_POWERDOMAIN;
      e.summingDomainType = 3;
      e.measurementBasis = 2;
      input.profile.push_back(e);
   }

   for(uint32_t i = 1; i <= 2; i++)
   {
      ProxyDeclaration p;
      memset(&p, 0, sizeof(p));
      p.id = i;
      wcscpy(p.slotTag, L"eed.eit");
      p.component = EnergyComponent::EIT;
      p.kind = ProxyKind::ADD;
      p.dailyQuantity = 12.5 * i;
      input.proxies.push_back(p);
   }
   return input;
}

#define TZ_RULE "EET-2EEST,M3.5.0/3,M10.5.0/4"

/**
 * Calculate digest of input changed by given function
 */
static std::string DigestOf(const std::function<void (ComputationInput*)>& change, const char *timeZoneRule = TZ_RULE)
{
   ComputationInput input = MakeInput();
   change(&input);
   char digest[65];
   CalculateKpiInputDigest(input, timeZoneRule, digest);
   return std::string(digest);
}

/**
 * Test digest of computation input
 */
void TestKpiInputDigest()
{
   StartTest(_T("KPI input digest - format and order independence"));

   std::string reference = DigestOf([] (ComputationInput *input) { });
   AssertEquals(reference.length(), 64);
   AssertTrue(reference.find_first_not_of("0123456789abcdef") == std::string::npos);
   AssertTrue(reference == DigestOf([] (ComputationInput *input) { }));

   AssertTrue(reference == DigestOf([] (ComputationInput *input) {
      std::reverse(input->series.begin(), input->series.end());
      for(ResolvedSeries& s : input->series)
         std::reverse(s.samples.begin(), s.samples.end());
      std::swap(input->series[0].samples[0], input->series[0].samples[2]);
      std::reverse(input->profile.begin(), input->profile.end());
      std::reverse(input->proxies.begin(), input->proxies.end());
   }));

   // Bounds of a sample without bounds are not defined and do not take part
   AssertTrue(reference == DigestOf([] (ComputationInput *input) { input->series[0].samples[0].attributes.lower = 42; input->series[0].samples[0].attributes.upper = 43; }));

   // All NaN values are the same value
   std::string withNaN = DigestOf([] (ComputationInput *input) { input->series[0].samples[0].value = NAN; });
   AssertTrue(withNaN != reference);
   AssertTrue(withNaN == DigestOf([] (ComputationInput *input) { input->series[0].samples[0].value = -NAN; }));
   AssertTrue(withNaN == DigestOf([] (ComputationInput *input) {
      uint64_t bits = _ULL(0x7FF0000000000123);
      memcpy(&input->series[0].samples[0].value, &bits, sizeof(bits));
   }));

   EndTest();

   StartTest(_T("KPI input digest - sensitivity to every field"));

   static const std::function<void (ComputationInput*)> changes[] =
   {
      [] (ComputationInput *input) { input->facilityId++; },
      [] (ComputationInput *input) { input->dayStart++; },
      [] (ComputationInput *input) { input->dayEnd++; },
      [] (ComputationInput *input) { input->marginSeconds++; },
      [] (ComputationInput *input) { input->series.pop_back(); },
      [] (ComputationInput *input) { input->series[1].binding.slotTag[0] = L'x'; },
      [] (ComputationInput *input) { input->series[1].binding.qualifier[0] = L'B'; },
      [] (ComputationInput *input) { input->series[1].binding.qualifier[0] = 0; },
      [] (ComputationInput *input) { input->series[1].binding.component = EnergyComponent::HU; },
      [] (ComputationInput *input) { input->series[1].binding.role = BindingRole::AUXILIARY; },
      [] (ComputationInput *input) { input->series[1].binding.kind = SeriesKind::RATE; },
      [] (ComputationInput *input) { input->series[1].binding.unitFactor = 1; },
      [] (ComputationInput *input) { input->series[1].binding.nominalInterval++; },
      [] (ComputationInput *input) { input->series[1].binding.ratedPower++; },
      [] (ComputationInput *input) { input->series[1].binding.measurementBasis++; },
      [] (ComputationInput *input) { input->series[1].binding.dciId = 99; },
      [] (ComputationInput *input) { input->series[1].binding.ownerId++; },
      [] (ComputationInput *input) { input->series[1].binding.bindingObjectId++; },
      [] (ComputationInput *input) { input->series[1].binding.bindingObjectClass = OBJECT_RACK; },
      [] (ComputationInput *input) { input->series[1].samples.pop_back(); },
      [] (ComputationInput *input) { input->series[1].samples[1].timestamp = Timestamp::fromMilliseconds(input->series[1].samples[1].timestamp.asMilliseconds() + 1); },
      [] (ComputationInput *input) { input->series[1].samples[1].value += 0.001; },
      [] (ComputationInput *input) { input->series[1].samples[1].attributes.quality = SampleQuality::PROXY; },
      [] (ComputationInput *input) { input->series[1].samples[1].attributes.bounded = false; },
      [] (ComputationInput *input) { input->series[1].samples[1].attributes.lower -= 1; },
      [] (ComputationInput *input) { input->series[1].samples[1].attributes.upper += 1; },
      [] (ComputationInput *input) { input->series[1].samples[1].attributes.completeness = 0.5; },
      [] (ComputationInput *input) { input->series[1].samples[1].attributes.methodId++; },
      [] (ComputationInput *input) { input->series[1].samples[0].attributes.bounded = true; },
      [] (ComputationInput *input) { std::swap(input->series[0].samples, input->series[1].samples); },
      [] (ComputationInput *input) { input->profile.pop_back(); },
      [] (ComputationInput *input) { input->profile[1].slotTag[4] = L'x'; },
      [] (ComputationInput *input) { input->profile[1].component = EnergyComponent::REUSE; },
      [] (ComputationInput *input) { input->profile[1].state = SlotState::LEVEL_AMBIGUOUS; },
      [] (ComputationInput *input) { input->profile[1].expectedBindings++; },
      [] (ComputationInput *input) { input->profile[1].summingClass = OBJECT_RACK; },
      [] (ComputationInput *input) { input->profile[1].summingDomainType = -1; },
      [] (ComputationInput *input) { input->profile[1].measurementBasis = 3; },
      [] (ComputationInput *input) { input->proxies.pop_back(); },
      [] (ComputationInput *input) { input->proxies[1].id = 7; },
      [] (ComputationInput *input) { input->proxies[1].slotTag[4] = L'x'; },
      [] (ComputationInput *input) { input->proxies[1].component = EnergyComponent::REUSE; },
      [] (ComputationInput *input) { input->proxies[1].kind = ProxyKind::DEDUCT; },
      [] (ComputationInput *input) { input->proxies[1].dailyQuantity += 0.5; }
   };

   std::vector<std::string> digests;
   digests.push_back(reference);
   for(const std::function<void (ComputationInput*)>& change : changes)
   {
      std::string digest = DigestOf(change);
      AssertTrue(std::find(digests.begin(), digests.end(), digest) == digests.end());
      digests.push_back(digest);
   }
   AssertTrue(std::find(digests.begin(), digests.end(), DigestOf([] (ComputationInput *input) { }, "UTC0")) == digests.end());

   EndTest();
}

/**
 * Compare floating point numbers
 */
static bool IsClose(double a, double b)
{
   return fabs(a - b) <= 1e-9 * std::max(1.0, std::max(fabs(a), fabs(b)));
}

/**
 * Add daily record with a value
 */
static void AddRecord(std::vector<KpiDailyRecord> *records, int32_t day, EnergyComponent component, double value, double lower = NAN, double upper = NAN,
      SampleQuality quality = SampleQuality::MEASURED, double completeness = 1)
{
   KpiDailyRecord r;
   memset(&r.basis, 0, sizeof(r.basis));
   r.inputDigest[0] = 0;
   r.computedAt = 0;
   r.facilityId = 500;
   r.day = day;
   r.component = component;
   r.value = value;
   r.attributes.quality = quality;
   r.attributes.bounded = !std::isnan(lower);
   r.attributes.lower = r.attributes.bounded ? lower : 0;
   r.attributes.upper = r.attributes.bounded ? upper : 0;
   r.attributes.completeness = (quality == SampleQuality::MISSING) ? 0 : completeness;
   r.attributes.methodId = 1;
   r.state = KpiDayState::SETTLED;
   r.basis.lowest = -1;
   if (component == EnergyComponent::EIT)
   {
      r.basis.lowest = 2;
      r.basis.share[2] = 1;
   }
   records->push_back(r);
}

/**
 * Add records of one day: given energy components, everything else is declared zero (not applicable)
 */
static void AddDay(std::vector<KpiDailyRecord> *records, int32_t day, double eit, double edcGross, double hu = 0, double reuse = 0, double winFre = 0, double resOs = 0)
{
   AddRecord(records, day, EnergyComponent::EIT, eit, eit, eit);
   AddRecord(records, day, EnergyComponent::EDC_GROSS, edcGross, edcGross, edcGross);
   AddRecord(records, day, EnergyComponent::EDC_BG, 0, 0, 0);
   AddRecord(records, day, EnergyComponent::RES_OS, resOs, resOs, resOs);
   AddRecord(records, day, EnergyComponent::HU, hu, hu, hu);
   AddRecord(records, day, EnergyComponent::WIN, winFre, winFre, winFre);
   AddRecord(records, day, EnergyComponent::WIN_FRE, winFre, winFre, winFre);
   AddRecord(records, day, EnergyComponent::REUSE, reuse, reuse, reuse);
}

/**
 * Find record of given day and component
 */
static KpiDailyRecord *FindRecord(std::vector<KpiDailyRecord> *records, int32_t day, EnergyComponent component)
{
   for(KpiDailyRecord& r : *records)
      if ((r.day == day) && (r.component == component))
         return &r;
   return nullptr;
}

/**
 * Add records for every day of given range within one year (same values every day)
 */
static void AddDays(std::vector<KpiDailyRecord> *records, int32_t dayFrom, int32_t dayTo, double eit, double edcGross, double winFre)
{
   static const int daysInMonth[] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
   for(int32_t day = dayFrom; day <= dayTo; )
   {
      AddDay(records, day, eit, edcGross, 0, 0, winFre);
      int year = day / 10000, month = (day / 100) % 100, dayOfMonth = day % 100;
      bool leapYear = ((year % 4 == 0) && (year % 100 != 0)) || (year % 400 == 0);
      if (dayOfMonth < daysInMonth[month - 1] + (((month == 2) && leapYear) ? 1 : 0))
         day++;
      else if (month < 12)
         day = year * 10000 + (month + 1) * 100 + 1;
      else
         day = (year + 1) * 10000 + 101;
   }
}

#define TOTAL(w, c) ((w).components[static_cast<int>(EnergyComponent::c)])
#define QUANTITY(w, q) ((w).quantities[static_cast<int>(RegQuantity::q)])
#define KPI(w, k) ((w).kpis[static_cast<int>(KpiId::k)])

/**
 * Test window derivation, composition and rating classes
 */
void TestKpiDerivation()
{
   const RegulatoryDefinitionSet *set = FindDefinitionSet(L"EED-2026");
   AssertNotNull(set);
   AssertTrue(DefaultDefinitionSet(2026) == set);
   AssertNull(FindDefinitionSet(L"EED-1999"));

   StartTest(_T("KPI derivation - composition with bounds"));
   {
      std::vector<KpiDailyRecord> records;
      AddDay(&records, 20260301, 80, 100, 10, 27, 0.4, 30);
      AddDay(&records, 20260302, 160, 200, 20, 54, 0.8, 60);
      AddDay(&records, 20260303, 1000, 1000);   // outside of the window
      FindRecord(&records, 20260301, EnergyComponent::EDC_GROSS)->attributes.lower = 95;
      FindRecord(&records, 20260301, EnergyComponent::EDC_GROSS)->attributes.upper = 105;
      FindRecord(&records, 20260302, EnergyComponent::EDC_GROSS)->attributes.lower = 190;
      FindRecord(&records, 20260302, EnergyComponent::EDC_GROSS)->attributes.upper = 210;
      FindRecord(&records, 20260301, EnergyComponent::HU)->attributes.lower = 8;
      FindRecord(&records, 20260301, EnergyComponent::HU)->attributes.upper = 12;
      FindRecord(&records, 20260302, EnergyComponent::HU)->attributes.lower = 18;
      FindRecord(&records, 20260302, EnergyComponent::HU)->attributes.upper = 22;
      FindRecord(&records, 20260301, EnergyComponent::EIT)->attributes.lower = 78;
      FindRecord(&records, 20260301, EnergyComponent::EIT)->attributes.upper = 82;
      FindRecord(&records, 20260302, EnergyComponent::EIT)->attributes.lower = 156;
      FindRecord(&records, 20260302, EnergyComponent::EIT)->attributes.upper = 164;
      FindRecord(&records, 20260302, EnergyComponent::EIT)->attributes.quality = SampleQuality::PROXY;
      FindRecord(&records, 20260302, EnergyComponent::EIT)->attributes.completeness = 0.5;

      KpiWindow w;
      DeriveKpiWindowFromRecords(records, 20260301, 20260302, *set, LedgerTotals(), &w);
      AssertEquals(w.facilityId, static_cast<uint32_t>(500));
      AssertEquals(w.setId, L"EED-2026");
      AssertEquals(w.setVersion, set->version());
      AssertEquals(TOTAL(w, EDC_GROSS).daysTotal, 2);
      AssertEquals(TOTAL(w, EDC_GROSS).daysMissing, 0);
      AssertTrue(IsClose(TOTAL(w, EDC_GROSS).value, 300));
      AssertTrue(TOTAL(w, EDC_GROSS).bounded);
      AssertTrue(IsClose(TOTAL(w, EDC_GROSS).lower, 285) && IsClose(TOTAL(w, EDC_GROSS).upper, 315));
      AssertTrue(TOTAL(w, EIT).quality == SampleQuality::PROXY);
      AssertTrue(IsClose(TOTAL(w, EIT).completeness, 0.75));
      AssertTrue(TOTAL(w, EDC_GROSS).quality == SampleQuality::MEASURED);

      // EDC = EDC_GROSS - HU: [285 - 34, 315 - 26]
      AssertTrue(QUANTITY(w, EDC).undefined == Undefined::NONE);
      AssertTrue(IsClose(QUANTITY(w, EDC).value, 270));
      AssertTrue(QUANTITY(w, EDC).bounded);
      AssertTrue(IsClose(QUANTITY(w, EDC).lower, 251) && IsClose(QUANTITY(w, EDC).upper, 289));

      AssertTrue(KPI(w, PUE).undefined == Undefined::NONE);
      AssertTrue(IsClose(KPI(w, PUE).value, 270.0 / 240.0));
      AssertTrue(IsClose(KPI(w, PUE).lower, 251.0 / 246.0) && IsClose(KPI(w, PUE).upper, 289.0 / 234.0));
      AssertTrue(IsClose(KPI(w, WUE).value, 1.2 / 240.0 * 1000));
      AssertTrue(IsClose(KPI(w, ERF).value, 81.0 / 270.0));
      AssertTrue(IsClose(KPI(w, ERF).lower, 81.0 / 289.0) && IsClose(KPI(w, ERF).upper, 81.0 / 251.0));
      AssertTrue(IsClose(QUANTITY(w, ERES_OS).value, 90) && IsClose(QUANTITY(w, ERES_TOT).value, 90) && IsClose(QUANTITY(w, ELE_TOT).value, 90));
      AssertTrue(IsClose(KPI(w, REF).value, 90.0 / 270.0));
      AssertTrue(IsClose(KPI(w, LEEF).value, 90.0 / 270.0));
      AssertTrue(IsClose(QUANTITY(w, ERES_PPA).value, 0) && (QUANTITY(w, ERES_PPA).undefined == Undefined::NONE));

      AssertFalse(w.classApplicable);
      AssertFalse(w.pueClass.defined);
      AssertEquals(static_cast<int>(w.eitBasis.lowest), 2);
      AssertTrue(IsClose(w.eitBasis.share[2], 1));
      AssertFalse(w.nonConformantBasis);
      AssertTrue(w.ledgerEntryIds.empty());

      // Ledger volumes are exact and added to renewable and low emission totals; REF is limited to 1, LEEF is not
      LedgerTotals ledger;
      ledger.eresPpa = 100;
      ledger.eresGoo = 50;
      ledger.osAdjRes = 10;
      ledger.enucPpa = 200;
      DeriveKpiWindowFromRecords(records, 20260301, 20260302, *set, ledger, &w);
      AssertTrue(IsClose(QUANTITY(w, ERES_OS).value, 100) && IsClose(QUANTITY(w, ERES_TOT).value, 250) && IsClose(QUANTITY(w, ELE_TOT).value, 450));
      AssertTrue(IsClose(KPI(w, REF).value, 250.0 / 270.0));
      AssertTrue(IsClose(KPI(w, REF).lower, 250.0 / 289.0) && IsClose(KPI(w, REF).upper, 250.0 / 251.0));
      AssertTrue(IsClose(KPI(w, LEEF).value, 450.0 / 270.0));
      ledger.eresGoo = 500;
      DeriveKpiWindowFromRecords(records, 20260301, 20260302, *set, ledger, &w);
      AssertTrue(IsClose(KPI(w, REF).value, 1) && IsClose(KPI(w, REF).lower, 1) && IsClose(KPI(w, REF).upper, 1));
      AssertTrue(KPI(w, LEEF).value > 1);
      AssertFalse(w.negativeOnSiteRenewable);

      // Deduction larger than on-site generation is not limited but flagged
      LedgerTotals deduction;
      deduction.osAdjRes = -90;
      DeriveKpiWindowFromRecords(records, 20260301, 20260302, *set, deduction, &w);
      AssertTrue(IsClose(QUANTITY(w, ERES_OS).value, 0));
      AssertFalse(w.negativeOnSiteRenewable);
      deduction.osAdjRes = -100;
      DeriveKpiWindowFromRecords(records, 20260301, 20260302, *set, deduction, &w);
      AssertTrue(IsClose(QUANTITY(w, ERES_OS).value, -10));
      AssertTrue(w.negativeOnSiteRenewable);

      // Input without bounds gives result without bounds
      FindRecord(&records, 20260302, EnergyComponent::HU)->attributes.bounded = false;
      DeriveKpiWindowFromRecords(records, 20260301, 20260302, *set, LedgerTotals(), &w);
      AssertFalse(TOTAL(w, HU).bounded);
      AssertTrue(IsClose(QUANTITY(w, EDC).value, 270));
      AssertFalse(QUANTITY(w, EDC).bounded);
      AssertFalse(KPI(w, PUE).bounded);
      AssertTrue(IsClose(KPI(w, PUE).value, 270.0 / 240.0));
      AssertTrue(KPI(w, WUE).bounded);
   }
   EndTest();

   StartTest(_T("KPI derivation - zero denominator"));
   {
      std::vector<KpiDailyRecord> records;
      AddDay(&records, 20260301, 0, 100, 0, 5);
      KpiWindow w;
      DeriveKpiWindowFromRecords(records, 20260301, 20260301, *set, LedgerTotals(), &w);
      AssertTrue(KPI(w, PUE).undefined == Undefined::ZERO_DENOMINATOR);
      AssertTrue(KPI(w, WUE).undefined == Undefined::ZERO_DENOMINATOR);
      AssertTrue(std::isnan(KPI(w, PUE).value));
      AssertTrue(KPI(w, ERF).undefined == Undefined::NONE);
      AssertTrue(IsClose(KPI(w, ERF).value, 0.05));

      // Interval of denominator contains zero
      FindRecord(&records, 20260301, EnergyComponent::EIT)->value = 5;
      FindRecord(&records, 20260301, EnergyComponent::EIT)->attributes.lower = 0;
      FindRecord(&records, 20260301, EnergyComponent::EIT)->attributes.upper = 10;
      DeriveKpiWindowFromRecords(records, 20260301, 20260301, *set, LedgerTotals(), &w);
      AssertTrue(KPI(w, PUE).undefined == Undefined::ZERO_DENOMINATOR);

      // EDC = EDC_GROSS - HU with interval containing zero: every KPI with EDC as denominator is undefined
      FindRecord(&records, 20260301, EnergyComponent::EIT)->attributes.lower = 4;
      FindRecord(&records, 20260301, EnergyComponent::HU)->value = 90;
      FindRecord(&records, 20260301, EnergyComponent::HU)->attributes.lower = 80;
      FindRecord(&records, 20260301, EnergyComponent::HU)->attributes.upper = 100;
      DeriveKpiWindowFromRecords(records, 20260301, 20260301, *set, LedgerTotals(), &w);
      AssertTrue(QUANTITY(w, EDC).undefined == Undefined::NONE);
      AssertTrue(KPI(w, PUE).undefined == Undefined::NONE);
      AssertTrue(IsClose(KPI(w, PUE).value, 2) && IsClose(KPI(w, PUE).lower, 0) && IsClose(KPI(w, PUE).upper, 5));
      AssertTrue(KPI(w, ERF).undefined == Undefined::ZERO_DENOMINATOR);
      AssertTrue(KPI(w, REF).undefined == Undefined::ZERO_DENOMINATOR);
      AssertTrue(KPI(w, LEEF).undefined == Undefined::ZERO_DENOMINATOR);
   }
   EndTest();

   StartTest(_T("KPI derivation - missing days"));
   {
      std::vector<KpiDailyRecord> records;
      AddDay(&records, 20260301, 80, 100, 0, 10);
      AddDay(&records, 20260302, 80, 100, 0, 10);
      AddDay(&records, 20260304, 80, 100, 0, 10);   // no records at all for March 3
      KpiDailyRecord *eit = FindRecord(&records, 20260302, EnergyComponent::EIT);
      eit->value = NAN;
      eit->attributes.quality = SampleQuality::MISSING;
      eit->attributes.bounded = false;
      eit->attributes.completeness = 0;

      KpiWindow w;
      DeriveKpiWindowFromRecords(records, 20260301, 20260302, *set, LedgerTotals(), &w);
      AssertEquals(TOTAL(w, EIT).daysTotal, 2);
      AssertEquals(TOTAL(w, EIT).daysMissing, 1);
      AssertTrue(IsClose(TOTAL(w, EIT).value, 80));
      AssertTrue(IsClose(TOTAL(w, EIT).completeness, 0.5));
      AssertTrue(TOTAL(w, EIT).quality == SampleQuality::MEASURED);
      AssertEquals(TOTAL(w, EDC_GROSS).daysMissing, 0);
      AssertTrue(QUANTITY(w, EIT).undefined == Undefined::MISSING_INPUT);
      AssertTrue(KPI(w, PUE).undefined == Undefined::MISSING_INPUT);
      AssertTrue(KPI(w, WUE).undefined == Undefined::MISSING_INPUT);
      AssertTrue(KPI(w, ERF).undefined == Undefined::NONE);
      AssertTrue(IsClose(KPI(w, ERF).value, 0.1));

      // Day without records is missing in every component
      DeriveKpiWindowFromRecords(records, 20260301, 20260304, *set, LedgerTotals(), &w);
      AssertEquals(TOTAL(w, EIT).daysTotal, 4);
      AssertEquals(TOTAL(w, EIT).daysMissing, 2);
      AssertEquals(TOTAL(w, EDC_GROSS).daysMissing, 1);
      AssertTrue(IsClose(TOTAL(w, EDC_GROSS).value, 300));
      AssertTrue(IsClose(TOTAL(w, EDC_GROSS).completeness, 0.75));
      AssertTrue(KPI(w, ERF).undefined == Undefined::MISSING_INPUT);
      AssertTrue(QUANTITY(w, ERES_PPA).undefined == Undefined::NONE);

      // Component without any value
      DeriveKpiWindowFromRecords(records, 20260302, 20260302, *set, LedgerTotals(), &w);
      AssertTrue(TOTAL(w, EIT).quality == SampleQuality::MISSING);
      AssertTrue(std::isnan(TOTAL(w, EIT).value));
      AssertFalse(TOTAL(w, EIT).bounded);
      AssertEquals(static_cast<int>(w.eitBasis.lowest), -1);
      AssertTrue(w.nonConformantBasis);

      // Window of months crossing a leap day
      DeriveKpiWindowFromRecords(records, 20240201, 20240331, *set, LedgerTotals(), &w);
      AssertEquals(TOTAL(w, EIT).daysTotal, 60);
      AssertEquals(TOTAL(w, EIT).daysMissing, 60);

      // Invalid window has no days
      DeriveKpiWindowFromRecords(records, 20260302, 20260301, *set, LedgerTotals(), &w);
      AssertEquals(TOTAL(w, EIT).daysTotal, 0);
      AssertTrue(KPI(w, PUE).undefined == Undefined::MISSING_INPUT);
      AssertFalse(w.classApplicable);
   }
   EndTest();

   StartTest(_T("KPI derivation - declared zeros"));
   {
      // Components declared as not applicable are exact zeros: KPI built on them are defined and equal to zero
      std::vector<KpiDailyRecord> records;
      AddDay(&records, 20260301, 80, 100);
      KpiWindow w;
      DeriveKpiWindowFromRecords(records, 20260301, 20260301, *set, LedgerTotals(), &w);
      AssertTrue(KPI(w, ERF).undefined == Undefined::NONE);
      AssertTrue(KPI(w, ERF).value == 0);
      AssertTrue(KPI(w, ERF).bounded && (KPI(w, ERF).lower == 0) && (KPI(w, ERF).upper == 0));
      AssertTrue((KPI(w, WUE).undefined == Undefined::NONE) && (KPI(w, WUE).value == 0));
      AssertTrue((KPI(w, REF).undefined == Undefined::NONE) && (KPI(w, REF).value == 0));
      AssertTrue(IsClose(KPI(w, PUE).value, 1.25));
      AssertTrue(KPI(w, PUE).bounded && IsClose(KPI(w, PUE).lower, 1.25) && IsClose(KPI(w, PUE).upper, 1.25));
   }
   EndTest();

   StartTest(_T("KPI derivation - EIT basis"));
   {
      std::vector<KpiDailyRecord> records;
      AddDay(&records, 20260301, 100, 150);
      AddDay(&records, 20260302, 300, 450);
      KpiDailyRecord *eit = FindRecord(&records, 20260302, EnergyComponent::EIT);
      eit->basis.lowest = 1;
      eit->basis.share[1] = 0.5;
      eit->basis.share[2] = 0.5;

      KpiWindow w;
      DeriveKpiWindowFromRecords(records, 20260301, 20260302, *set, LedgerTotals(), &w);
      AssertEquals(static_cast<int>(w.eitBasis.lowest), 1);
      AssertTrue(IsClose(w.eitBasis.share[0], 0) && IsClose(w.eitBasis.share[1], 0.375) && IsClose(w.eitBasis.share[2], 0.625) && IsClose(w.eitBasis.share[3], 0));
      AssertTrue(w.nonConformantBasis);
      AssertTrue(KPI(w, PUE).undefined == Undefined::NONE);   // KPI are computed anyway
      AssertTrue(IsClose(KPI(w, PUE).value, 1.5));

      DeriveKpiWindowFromRecords(records, 20260301, 20260301, *set, LedgerTotals(), &w);
      AssertEquals(static_cast<int>(w.eitBasis.lowest), 2);
      AssertFalse(w.nonConformantBasis);
   }
   EndTest();

   StartTest(_T("KPI derivation - rating classes"));
   {
      double margin;
      AssertTrue(set->classify(KpiId::PUE, 1.0, &margin) == 'A');
      AssertTrue(IsClose(margin, 0.15));
      AssertTrue(set->classify(KpiId::PUE, 1.15, &margin) == 'A');   // thresholds are inclusive
      AssertTrue(margin == 0);
      AssertTrue(set->classify(KpiId::PUE, 1.1500001, nullptr) == 'B');
      AssertTrue(set->classify(KpiId::PUE, 1.25, nullptr) == 'B');
      AssertTrue(set->classify(KpiId::PUE, 1.35, nullptr) == 'C');
      AssertTrue(set->classify(KpiId::PUE, 1.5, nullptr) == 'D');
      AssertTrue(set->classify(KpiId::PUE, 1.7, nullptr) == 'E');
      AssertTrue(set->classify(KpiId::PUE, 1.9, nullptr) == 'F');
      AssertTrue(set->classify(KpiId::PUE, 1.9000001, nullptr) == 'G');
      AssertTrue(set->classify(KpiId::PUE, 3, &margin) == 'G');
      AssertTrue(IsClose(margin, 1.1));
      AssertTrue(set->classify(KpiId::PUE, 1.22, &margin) == 'B');
      AssertTrue(IsClose(margin, 0.03));
      AssertTrue(set->classify(KpiId::WUE, 0, nullptr) == 'A');
      AssertTrue(set->classify(KpiId::WUE, 0.1, nullptr) == 'A');
      AssertTrue(set->classify(KpiId::WUE, 0.2, nullptr) == 'B');
      AssertTrue(set->classify(KpiId::WUE, 0.4, nullptr) == 'C');
      AssertTrue(set->classify(KpiId::WUE, 0.6, nullptr) == 'D');
      AssertTrue(set->classify(KpiId::WUE, 0.8, nullptr) == 'E');
      AssertTrue(set->classify(KpiId::WUE, 1.0, nullptr) == 'F');
      AssertTrue(set->classify(KpiId::WUE, 1.01, nullptr) == 'G');
      AssertTrue(set->classify(KpiId::ERF, 0.5, nullptr) == 0);
      AssertTrue(set->classify(KpiId::REF, 0.5, nullptr) == 0);
      AssertTrue(set->classify(KpiId::LEEF, 0.5, nullptr) == 0);

      // Calendar year with PUE exactly at the threshold of class A and WUE within class B
      std::vector<KpiDailyRecord> records;
      AddDays(&records, 20250101, 20251231, 100, 115, 0.015);
      KpiWindow w;
      DeriveKpiWindowFromRecords(records, 20250101, 20251231, *set, LedgerTotals(), &w);
      AssertEquals(TOTAL(w, EIT).daysTotal, 365);
      AssertEquals(TOTAL(w, EIT).daysMissing, 0);
      AssertTrue(w.classApplicable);
      AssertTrue(w.pueClass.defined);
      AssertTrue((w.pueClass.value == 'A') && (w.pueClass.low == 'A') && (w.pueClass.high == 'A'));
      AssertTrue(w.pueClass.margin < 1e-9);
      AssertTrue(w.wueClass.defined);
      AssertTrue(w.wueClass.value == 'B');

      // Classes of bounds
      for(KpiDailyRecord& r : records)
      {
         if (r.component == EnergyComponent::EDC_GROSS)
         {
            r.value = 130;
            r.attributes.lower = 114;
            r.attributes.upper = 140;
         }
      }
      DeriveKpiWindowFromRecords(records, 20250101, 20251231, *set, LedgerTotals(), &w);
      AssertTrue((w.pueClass.value == 'C') && (w.pueClass.low == 'A') && (w.pueClass.high == 'D'));
      AssertTrue(IsClose(w.pueClass.margin, 0.05));

      // KPI without bounds: classes of bounds are the class of the value
      for(KpiDailyRecord& r : records)
         if (r.component == EnergyComponent::EDC_GROSS)
            r.attributes.bounded = false;
      DeriveKpiWindowFromRecords(records, 20250101, 20251231, *set, LedgerTotals(), &w);
      AssertTrue((w.pueClass.value == 'C') && (w.pueClass.low == 'C') && (w.pueClass.high == 'C'));

      // Class is not defined for undefined KPI
      FindRecord(&records, 20250615, EnergyComponent::EIT)->attributes.quality = SampleQuality::MISSING;
      DeriveKpiWindowFromRecords(records, 20250101, 20251231, *set, LedgerTotals(), &w);
      AssertTrue(w.classApplicable);
      AssertFalse(w.pueClass.defined);
      AssertFalse(w.wueClass.defined);
      FindRecord(&records, 20250615, EnergyComponent::EIT)->attributes.quality = SampleQuality::MEASURED;

      // Class is given only for calendar year and for 12 months ending on the last day
      DeriveKpiWindowFromRecords(records, 20250101, 20251230, *set, LedgerTotals(), &w);
      AssertFalse(w.classApplicable);
      AssertFalse(w.pueClass.defined);
      DeriveKpiWindowFromRecords(records, 20250102, 20251231, *set, LedgerTotals(), &w);
      AssertFalse(w.classApplicable);
      DeriveKpiWindowFromRecords(records, 20250101, 20250131, *set, LedgerTotals(), &w);
      AssertFalse(w.classApplicable);

      AddDays(&records, 20260101, 20260310, 100, 130, 0.02);
      DeriveKpiWindowFromRecords(records, 20250311, 20260310, *set, LedgerTotals(), &w);
      AssertEquals(TOTAL(w, EIT).daysTotal, 365);
      AssertEquals(TOTAL(w, EIT).daysMissing, 0);
      AssertTrue(w.classApplicable);
      AssertTrue(w.pueClass.defined);
      DeriveKpiWindowFromRecords(records, 20250310, 20260310, *set, LedgerTotals(), &w);
      AssertFalse(w.classApplicable);
      DeriveKpiWindowFromRecords(records, 20250312, 20260310, *set, LedgerTotals(), &w);
      AssertFalse(w.classApplicable);

      // 12 months ending on and starting after a leap day
      DeriveKpiWindowFromRecords(records, 20230301, 20240229, *set, LedgerTotals(), &w);
      AssertEquals(TOTAL(w, EIT).daysTotal, 366);
      AssertTrue(w.classApplicable);
      DeriveKpiWindowFromRecords(records, 20240301, 20250228, *set, LedgerTotals(), &w);
      AssertEquals(TOTAL(w, EIT).daysTotal, 365);
      AssertTrue(w.classApplicable);
      DeriveKpiWindowFromRecords(records, 20240229, 20250228, *set, LedgerTotals(), &w);
      AssertFalse(w.classApplicable);
      DeriveKpiWindowFromRecords(records, 20240101, 20241231, *set, LedgerTotals(), &w);
      AssertEquals(TOTAL(w, EIT).daysTotal, 366);
      AssertTrue(w.classApplicable);
      DeriveKpiWindowFromRecords(records, 20230301, 20240228, *set, LedgerTotals(), &w);
      AssertEquals(TOTAL(w, EIT).daysTotal, 365);
      AssertTrue(w.classApplicable);
   }
   EndTest();

   StartTest(_T("KPI derivation - entry into operation"));
   AssertEquals(ParseEntryIntoOperation(L""), 0);
   AssertEquals(ParseEntryIntoOperation(L"2025-03"), 20250301);
   AssertEquals(ParseEntryIntoOperation(L"2025-03-15"), 20250315);
   AssertEquals(ParseEntryIntoOperation(L"DESIGN:2027"), -1);
   AssertEquals(ParseEntryIntoOperation(L"garbage"), 0);
   EndTest();
}
