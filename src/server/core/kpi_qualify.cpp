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
      L"PRODUCTION_PERIOD_MISSING", L"PERIOD_EXCEEDS_GRANULARITY", L"PRODUCTION_PERIOD_MISMATCH", L"ZONE_NOT_MATCHED", L"ASSET_TOO_OLD"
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
 * Check stricter (_NC) requirement on time matching of guarantee of origin: its covered period and its production
 * period must lie in the same unit of granularity declared for the facility (goGranularity in force on December 31
 * of the reporting year, standing for the most time-granular guarantees of origin issued in the Member State):
 * calendar year, calendar month, or day (ledger has day resolution, so hourly matching is expected to be done before
 * the entry is made). Returns NONE if requirement is met.
 */
static LedgerReason CheckGooTimeMatching(const LedgerEntry& entry, int32_t yearTo, const std::vector<FacilityDeclaration>& declarations)
{
   // Declarations are ordered by key and day
   const wchar_t *granularity = nullptr;
   for(const FacilityDeclaration& d : declarations)
      if (!wcscmp(d.key, L"goGranularity") && (d.effectiveFrom <= yearTo))
         granularity = d.value;
   if (granularity == nullptr)
      return LedgerReason::GRANULARITY_NOT_DECLARED;
   if ((entry.productionFrom == 0) || (entry.productionTo == 0))
      return LedgerReason::PRODUCTION_PERIOD_MISSING;

   // Unit of matching (year, month or day) of a day is YYYYMMDD divided by 10000, 100 or 1
   int32_t divisor = !wcscmp(granularity, L"ANNUAL") ? 10000 : (!wcscmp(granularity, L"MONTHLY") ? 100 : 1);
   int32_t unit = entry.periodFrom / divisor;
   if (entry.periodTo / divisor != unit)
      return LedgerReason::PERIOD_EXCEEDS_GRANULARITY;
   if ((entry.productionFrom / divisor != unit) || (entry.productionTo / divisor != unit))
      return LedgerReason::PRODUCTION_PERIOD_MISMATCH;
   return LedgerReason::NONE;
}

/**
 * Qualify ledger entry for reporting year (facility-local calendar year) under EED-2026 (Delegated Regulation (EU)
 * 2024/1364 as amended by the rating scheme act C(2026) 3472, Annex III point (2)). Requirements that only the
 * operator can know (certificates purchased and cancelled, production in an interconnected bidding zone, no double
 * counting) are confirmed by making the entry. The engine checks:
 *  - entry counts for the part of its covered period that lies in the reporting year, pro rata by days;
 *  - power purchase agreement or guarantee of origin also feeds the stricter _NC quantity if its production asset
 *    was commissioned or substantially refurbished not earlier than January 1 of the year that is
 *    ncMaxAssetAgeYears before the reporting year;
 *  - guarantee of origin feeds the _NC quantity only if, in addition, its production is stated to be in the bidding
 *    zone or Member State of the facility and its production period matches its covered period (CheckGooTimeMatching);
 *  - adjustment adds to (or, when negative, deducts from) energy generated on site and never feeds an _NC quantity.
 * Reason is PERIOD_PARTLY_OUTSIDE when that applies, otherwise the first requirement of _NC that is not met.
 */
LedgerQualification QualifyEed2026(const DefinitionSetParameters& parameters, const LedgerEntry& entry, int reportYear, const std::vector<FacilityDeclaration>& declarations)
{
   LedgerQualification q;
   q.quantity = -1;
   q.nc = false;
   q.volume = 0;
   q.reason = LedgerReason::NONE;

   int32_t yearFrom = reportYear * 10000 + 101;
   int32_t yearTo = reportYear * 10000 + 1231;
   int32_t firstDay, lastDay, firstDayInYear, lastDayInYear;
   if ((entry.periodTo < yearFrom) || (entry.periodFrom > yearTo) ||
       !GetKpiDayNumber(entry.periodFrom, &firstDay) || !GetKpiDayNumber(entry.periodTo, &lastDay) || (firstDay > lastDay) ||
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

   if (entry.kind == LedgerEntryKind::OS_ADJ)
      return q;

   LedgerReason ncFailure = LedgerReason::NONE;
   if (entry.kind == LedgerEntryKind::GOO)
   {
      ncFailure = CheckGooTimeMatching(entry, yearTo, declarations);
      if ((ncFailure == LedgerReason::NONE) && !entry.sameZone)
         ncFailure = LedgerReason::ZONE_NOT_MATCHED;
   }
   if (ncFailure == LedgerReason::NONE)
   {
      if (entry.assetCommissioned == 0)
         ncFailure = LedgerReason::ASSET_AGE_UNKNOWN;
      else if (entry.assetCommissioned < (reportYear - parameters.ncMaxAssetAgeYears) * 10000 + 101)
         ncFailure = LedgerReason::ASSET_TOO_OLD;
   }

   q.nc = (ncFailure == LedgerReason::NONE);
   if (q.reason == LedgerReason::NONE)
      q.reason = ncFailure;
   return q;
}
