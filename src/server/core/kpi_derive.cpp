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
** File: kpi_derive.cpp
**
**/

#include "nxcore.h"
#include <cmath>
#include <algorithm>

#define DEBUG_TAG L"kpi.derive"

/**
 * Get number of days since 1970-01-01 for given date of proleptic Gregorian calendar
 */
static int32_t DaysFromDate(int32_t year, int32_t month, int32_t day)
{
   year -= (month <= 2) ? 1 : 0;
   int32_t era = ((year >= 0) ? year : year - 399) / 400;
   int32_t yearOfEra = year - era * 400;
   int32_t dayOfYear = (153 * (month + ((month > 2) ? -3 : 9)) + 2) / 5 + day - 1;
   int32_t dayOfEra = yearOfEra * 365 + yearOfEra / 4 - yearOfEra / 100 + dayOfYear;
   return era * 146097 + dayOfEra - 719468;
}

/**
 * Get date (YYYYMMDD) for given number of days since 1970-01-01
 */
static int32_t DateFromDays(int32_t days)
{
   days += 719468;
   int32_t era = ((days >= 0) ? days : days - 146096) / 146097;
   int32_t dayOfEra = days - era * 146097;
   int32_t yearOfEra = (dayOfEra - dayOfEra / 1460 + dayOfEra / 36524 - dayOfEra / 146096) / 365;
   int32_t dayOfYear = dayOfEra - (365 * yearOfEra + yearOfEra / 4 - yearOfEra / 100);
   int32_t mp = (5 * dayOfYear + 2) / 153;
   int32_t day = dayOfYear - (153 * mp + 2) / 5 + 1;
   int32_t month = mp + ((mp < 10) ? 3 : -9);
   int32_t year = yearOfEra + era * 400 + ((month <= 2) ? 1 : 0);
   return year * 10000 + month * 100 + day;
}

/**
 * Get number of days since 1970-01-01 for given day (YYYYMMDD). Returns false if day is not a valid calendar date.
 */
bool GetKpiDayNumber(int32_t day, int32_t *number)
{
   if ((day < 19000101) || (day > 99991231))
      return false;
   *number = DaysFromDate(day / 10000, (day / 100) % 100, day % 100);
   return DateFromDays(*number) == day;
}

/**
 * Get day (YYYYMMDD) that is given number of days after (or, for negative number, before) given day.
 * Returns 0 if given day is not a valid calendar date.
 */
int32_t AddDaysToKpiDay(int32_t day, int32_t count)
{
   int32_t number;
   return GetKpiDayNumber(day, &number) ? DateFromDays(number + count) : 0;
}

/**
 * Check if window is one for which rating class is given: calendar year or 12 months ending on the last day of the window
 */
static bool IsClassWindow(int32_t dayFrom, int32_t dayTo)
{
   if ((dayFrom % 10000 == 101) && (dayTo % 10000 == 1231) && (dayFrom / 10000 == dayTo / 10000))
      return true;

   // 12 months ending on the last day: window starts one year before the day after the last day
   // (on March 1 if the day after the last day is February 29)
   int32_t nextDay = DateFromDays(DaysFromDate(dayTo / 10000, (dayTo / 100) % 100, dayTo % 100) + 1);
   int32_t firstDay = nextDay - 10000;
   if (firstDay % 10000 == 229)
      firstDay += 72;   // year before a leap year has no February 29
   return firstDay == dayFrom;
}

/**
 * Add bounds of daily record to bounds of component total. Linear interval sum: bounds of all days are taken as
 * fully correlated. Total has no bounds if any day has none.
 */
static void AggregateBounds(ComponentTotal *total, const KpiDailyRecord& record)
{
   if (!record.attributes.bounded)
   {
      total->bounded = false;
   }
   else if (total->bounded)
   {
      total->lower += record.attributes.lower;
      total->upper += record.attributes.upper;
   }
}

/**
 * Derive rating class for KPI value
 */
static void DeriveClass(const RegulatoryDefinitionSet& set, KpiId kpi, const KpiValue& value, RatingClass *ratingClass)
{
   memset(ratingClass, 0, sizeof(RatingClass));
   if (value.undefined != Undefined::NONE)
      return;

   ratingClass->value = set.classify(kpi, value.value, &ratingClass->margin);
   if (ratingClass->value == 0)
      return;

   ratingClass->defined = true;
   ratingClass->low = value.bounded ? set.classify(kpi, value.lower, nullptr) : ratingClass->value;
   ratingClass->high = value.bounded ? set.classify(kpi, value.upper, nullptr) : ratingClass->value;
}

/**
 * Derive KPI for window of days (YYYYMMDD, inclusive) from daily records, which should be given for that window
 * (records of other days are ignored). Day without a record counts as day with all components missing.
 * Numerator and denominator of each KPI are totals over the whole window, so KPI is undefined for window with
 * a missing day in any component it needs. Carbon emissions are not derived (see DeriveCarbonWindow).
 */
void DeriveKpiWindowFromRecords(const std::vector<KpiDailyRecord>& records, int32_t dayFrom, int32_t dayTo,
      const RegulatoryDefinitionSet& set, const LedgerTotals& ledger, KpiWindow *out)
{
   out->facilityId = records.empty() ? 0 : records[0].facilityId;
   out->dayFrom = dayFrom;
   out->dayTo = dayTo;
   wcslcpy(out->setId, set.id(), 32);
   wcslcpy(out->setVersion, set.version(), 32);
   out->ledger.clear();
   out->ledgerEntryIds.clear();
   out->carbon = CarbonWindow();

   int32_t firstDay, lastDay;
   int32_t daysTotal = (GetKpiDayNumber(dayFrom, &firstDay) && GetKpiDayNumber(dayTo, &lastDay) && (firstDay <= lastDay)) ? lastDay - firstDay + 1 : 0;

   int32_t daysWithValue[ENERGY_COMPONENT_COUNT];
   double completeness[ENERGY_COMPONENT_COUNT];
   for(int i = 0; i < ENERGY_COMPONENT_COUNT; i++)
   {
      ComponentTotal *total = &out->components[i];
      total->value = 0;
      total->quality = SampleQuality::MEASURED;
      total->bounded = true;
      total->lower = 0;
      total->upper = 0;
      daysWithValue[i] = 0;
      completeness[i] = 0;
   }

   out->eitBasis.lowest = -1;
   double basisEnergy[4] = { 0, 0, 0, 0 };
   bool basisSeen = false;

   for(const KpiDailyRecord& r : records)
   {
      int index = static_cast<int>(r.component);
      if ((r.day < dayFrom) || (r.day > dayTo) || (index < 0) || (index >= ENERGY_COMPONENT_COUNT) || (r.attributes.quality == SampleQuality::MISSING))
         continue;

      ComponentTotal *total = &out->components[index];
      total->value += r.value;
      if (r.attributes.quality > total->quality)
         total->quality = r.attributes.quality;
      AggregateBounds(total, r);
      completeness[index] += r.attributes.completeness;
      daysWithValue[index]++;

      if (r.component == EnergyComponent::EIT)
      {
         if (!basisSeen || (r.basis.lowest < out->eitBasis.lowest))
            out->eitBasis.lowest = r.basis.lowest;
         basisSeen = true;
         for(int i = 0; i < 4; i++)
            basisEnergy[i] += r.basis.share[i] * r.value;
      }
   }

   for(int i = 0; i < ENERGY_COMPONENT_COUNT; i++)
   {
      ComponentTotal *total = &out->components[i];
      total->daysTotal = daysTotal;
      total->daysMissing = daysTotal - daysWithValue[i];
      total->completeness = (daysTotal > 0) ? completeness[i] / daysTotal : 0;
      if (daysWithValue[i] == 0)
      {
         total->value = NAN;
         total->quality = SampleQuality::MISSING;
         total->bounded = false;
      }
      if (!total->bounded)
      {
         total->lower = 0;
         total->upper = 0;
      }
   }

   double eit = out->components[static_cast<int>(EnergyComponent::EIT)].value;
   for(int i = 0; i < 4; i++)
      out->eitBasis.share[i] = (basisSeen && (eit > 0)) ? basisEnergy[i] / eit : 0;

   for(int i = 0; i < REG_QUANTITY_COUNT; i++)
   {
      out->quantities[i].undefined = Undefined::NOT_IN_SET;
      out->quantities[i].value = NAN;
      out->quantities[i].bounded = false;
      out->quantities[i].lower = 0;
      out->quantities[i].upper = 0;
   }
   for(int i = 0; i < KPI_COUNT; i++)
      out->kpis[i] = out->quantities[0];
   set.compose(out->components, ledger, out);

   out->nonConformantBasis = (out->eitBasis.lowest < set.parameters().minimumEitBasis);

   // Deduction of exactly all generation can give small negative number because of rounding, so difference below 1 Wh is ignored
   const KpiValue& onSiteRenewable = out->quantities[static_cast<int>(RegQuantity::ERES_OS)];
   out->negativeOnSiteRenewable = (onSiteRenewable.undefined == Undefined::NONE) && (onSiteRenewable.value < -0.001);

   out->classApplicable = (daysTotal > 0) && IsClassWindow(dayFrom, dayTo);
   memset(&out->pueClass, 0, sizeof(RatingClass));
   memset(&out->wueClass, 0, sizeof(RatingClass));
   if (out->classApplicable)
   {
      DeriveClass(set, KpiId::PUE, out->kpis[static_cast<int>(KpiId::PUE)], &out->pueClass);
      DeriveClass(set, KpiId::WUE, out->kpis[static_cast<int>(KpiId::WUE)], &out->wueClass);
   }
}

/**
 * Get first day of window of facility-local days (YYYYMMDD, inclusive) that is in operation: days before entry of
 * the facility into operation (by declaration in force on the last day of the window) are outside the window.
 * Start is 0 if no day of the window is in operation (facility is in design on the last day, or enters operation
 * after it). Window derivation, qualification of ledger entries and gap map use the same start, so that ledger
 * volumes are counted alike everywhere. Returns false on database failure.
 */
bool GetKpiWindowStart(const Facility& facility, int32_t dayFrom, int32_t dayTo, int32_t *start)
{
   int32_t clipDay;
   if (!GetFacilityClipDay(facility, dayTo, &clipDay))
      return false;
   if (clipDay > dayFrom)
      dayFrom = clipDay;
   *start = ((clipDay == -1) || (dayFrom > dayTo)) ? 0 : dayFrom;
   return true;
}

/**
 * Derive KPI of facility for window of facility-local days (YYYYMMDD, inclusive) from stored daily records under
 * given definition set (set in force for the year of the last day if not given) and current entries of energy
 * attribute ledger, and carbon emissions with emission factors declared for the facility. Days before entry of the facility into operation are outside the window. Computation providers are not called and nothing is stored.
 * Returns false if window is not valid, lies before entry into operation, facility is in design on the last day,
 * or on database failure.
 */
bool DeriveKpiWindow(const Facility& facility, int32_t dayFrom, int32_t dayTo, const RegulatoryDefinitionSet *set, KpiWindow *out)
{
   int32_t firstDay, lastDay;
   if (!GetKpiDayNumber(dayFrom, &firstDay) || !GetKpiDayNumber(dayTo, &lastDay) || (firstDay > lastDay))
      return false;

   int32_t start;
   if (!GetKpiWindowStart(facility, dayFrom, dayTo, &start))
      return false;
   if (start == 0)
   {
      nxlog_debug_tag(DEBUG_TAG, 5, L"Facility %s [%u] is not in operation in days %d - %d", facility.getName(), facility.getId(), dayFrom, dayTo);
      return false;
   }
   dayFrom = start;

   std::vector<KpiDailyRecord> records;
   if (!ReadKpiDailyRecords(facility.getId(), dayFrom, dayTo, &records))
      return false;

   if (set == nullptr)
      set = DefaultDefinitionSet(dayTo / 10000);

   LedgerTotals ledger;
   std::vector<LedgerContribution> contributions;
   if (!ReadKpiLedgerContributions(facility.getId(), dayFrom, dayTo, *set, &ledger, &contributions))
      return false;

   std::vector<FacilityDeclaration> declarations;
   if (!LoadFacilityDeclarations(facility.getId(), &declarations))
      return false;

   DeriveKpiWindowFromRecords(records, dayFrom, dayTo, *set, ledger, out);
   DeriveCarbonWindow(records, dayFrom, dayTo, declarations, &out->carbon);
   out->facilityId = facility.getId();
   for(const LedgerContribution& c : contributions)
      if ((c.windowVolume > 0) && (std::find(out->ledgerEntryIds.begin(), out->ledgerEntryIds.end(), c.entry.id) == out->ledgerEntryIds.end()))
         out->ledgerEntryIds.push_back(c.entry.id);
   out->ledger = std::move(contributions);
   nxlog_debug_tag(DEBUG_TAG, 6, L"KPI of facility %s [%u] derived for days %d - %d under definition set %s version %s (%d records)",
      facility.getName(), facility.getId(), dayFrom, dayTo, set->id(), set->version(), static_cast<int>(records.size()));
   return true;
}
