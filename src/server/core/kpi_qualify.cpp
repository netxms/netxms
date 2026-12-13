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
** File: kpi_qualify.cpp
**
**/

#include "nxcore.h"
#include <algorithm>

/**
 * Get name of ledger entry qualification reason
 */
const wchar_t *LedgerReasonName(LedgerReason reason)
{
   static const wchar_t *names[] =
   {
      L"NONE", L"OUTSIDE_REPORT_YEAR", L"PERIOD_PARTLY_OUTSIDE", L"ASSET_AGE_UNKNOWN", L"GRANULARITY_NOT_DECLARED",
      L"PRODUCTION_PERIOD_MISSING", L"PERIOD_EXCEEDS_GRANULARITY", L"PRODUCTION_PERIOD_MISMATCH"
   };
   int index = static_cast<int>(reason);
   return ((index >= 0) && (index < static_cast<int>(sizeof(names) / sizeof(names[0])))) ? names[index] : L"UNKNOWN";
}

/**
 * Get name of ledger entry kind
 */
const wchar_t *LedgerEntryKindName(LedgerEntryKind kind)
{
   switch(kind)
   {
      case LedgerEntryKind::PPA:
         return L"PPA";
      case LedgerEntryKind::GOO:
         return L"GOO";
      case LedgerEntryKind::OS_ADJ:
         return L"OS_ADJ";
   }
   return L"UNKNOWN";
}

/**
 * Qualify ledger entry for reporting year (facility-local calendar year) under EED-2026:
 *  - entry counts for the part of its covered period that lies in the reporting year, pro rata by days;
 *  - guarantee of origin counts only if its covered period and its production period lie in the same unit of
 *    granularity declared for the facility (goGranularity in force on December 31 of the reporting year): calendar
 *    year, calendar month, or day (ledger has day resolution, so hourly matching is expected to be done before
 *    the entry is made);
 *  - power purchase agreement or guarantee of origin counts as new capacity if production asset was commissioned
 *    not earlier than January 1 of the year that is ncMaxAssetAgeYears before the reporting year;
 *  - adjustment adds to energy generated on site and never counts as new capacity.
 * If several remarks apply to a qualifying entry, PERIOD_PARTLY_OUTSIDE is reported.
 */
LedgerQualification QualifyEed2026(const DefinitionSetParameters& parameters, const LedgerEntry& entry, int reportYear, const std::vector<FacilityDeclaration>& declarations)
{
   LedgerQualification q;
   q.quantity = -1;
   q.newCapacity = false;
   q.volume = 0;
   q.reason = LedgerReason::NONE;

   int32_t yearFrom = reportYear * 10000 + 101;
   int32_t yearTo = reportYear * 10000 + 1231;
   if ((entry.periodTo < yearFrom) || (entry.periodFrom > yearTo))
   {
      q.reason = LedgerReason::OUTSIDE_REPORT_YEAR;
      return q;
   }

   if (entry.kind == LedgerEntryKind::GOO)
   {
      // Declarations are ordered by key and day
      const wchar_t *granularity = nullptr;
      for(const FacilityDeclaration& d : declarations)
         if (!wcscmp(d.key, L"goGranularity") && (d.effectiveFrom <= yearTo))
            granularity = d.value;
      if (granularity == nullptr)
      {
         q.reason = LedgerReason::GRANULARITY_NOT_DECLARED;
         return q;
      }
      if ((entry.productionFrom == 0) || (entry.productionTo == 0))
      {
         q.reason = LedgerReason::PRODUCTION_PERIOD_MISSING;
         return q;
      }

      // Unit of matching (year, month or day) of a day is YYYYMMDD divided by 10000, 100 or 1
      int32_t divisor = !wcscmp(granularity, L"ANNUAL") ? 10000 : (!wcscmp(granularity, L"MONTHLY") ? 100 : 1);
      int32_t unit = entry.periodFrom / divisor;
      if (entry.periodTo / divisor != unit)
      {
         q.reason = LedgerReason::PERIOD_EXCEEDS_GRANULARITY;
         return q;
      }
      if ((entry.productionFrom / divisor != unit) || (entry.productionTo / divisor != unit))
      {
         q.reason = LedgerReason::PRODUCTION_PERIOD_MISMATCH;
         return q;
      }
   }

   int32_t firstDay, lastDay, firstDayInYear, lastDayInYear;
   if (!GetKpiDayNumber(entry.periodFrom, &firstDay) || !GetKpiDayNumber(entry.periodTo, &lastDay) || (firstDay > lastDay) ||
       !GetKpiDayNumber(std::max(entry.periodFrom, yearFrom), &firstDayInYear) || !GetKpiDayNumber(std::min(entry.periodTo, yearTo), &lastDayInYear))
   {
      q.reason = LedgerReason::OUTSIDE_REPORT_YEAR;
      return q;
   }

   bool renewable = (entry.energyType == LedgerEnergyType::RENEWABLE);
   switch(entry.kind)
   {
      case LedgerEntryKind::PPA:
         q.quantity = static_cast<int16_t>(renewable ? RegQuantity::ERES_PPA : RegQuantity::ENUC_PPA);
         break;
      case LedgerEntryKind::GOO:
         q.quantity = static_cast<int16_t>(renewable ? RegQuantity::ERES_GOO : RegQuantity::ENUC_GOO);
         break;
      case LedgerEntryKind::OS_ADJ:
         q.quantity = static_cast<int16_t>(renewable ? RegQuantity::ERES_OS : RegQuantity::ENUC_OS);
         break;
   }

   int32_t days = lastDay - firstDay + 1;
   int32_t daysInYear = lastDayInYear - firstDayInYear + 1;
   if (daysInYear == days)
   {
      q.volume = entry.quantity;
   }
   else
   {
      q.volume = entry.quantity * daysInYear / days;
      q.reason = LedgerReason::PERIOD_PARTLY_OUTSIDE;
   }

   if (entry.kind != LedgerEntryKind::OS_ADJ)
   {
      if (entry.assetCommissioned == 0)
      {
         if (q.reason == LedgerReason::NONE)
            q.reason = LedgerReason::ASSET_AGE_UNKNOWN;
      }
      else
      {
         q.newCapacity = (entry.assetCommissioned >= (reportYear - parameters.ncMaxAssetAgeYears) * 10000 + 101);
      }
   }
   return q;
}
