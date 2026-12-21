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
** File: kpi_api.cpp
**
**/

#include "nxcore.h"

/**
 * Get window of facility-local days from request parameters ("YYYY-MM-DD", nullptr or empty string for default).
 * Default last day is the day before current facility-local day, default first day is January 1 of the year of the
 * last day. Returns RCC_INVALID_ARGUMENT if a day is not valid, first day is after the last one, or window is longer
 * than KPI_MAX_DAYS_PER_REQUEST.
 */
uint32_t GetKpiDayRange(const Facility& facility, const char *from, const char *to, int32_t *dayFrom, int32_t *dayTo)
{
   if ((to != nullptr) && (*to != 0))
   {
      if (!ParseKpiDay(to, dayTo))
         return RCC_INVALID_ARGUMENT;
   }
   else
   {
      *dayTo = AddDaysToKpiDay(GetFacilityLocalDay(facility, time(nullptr)), -1);
   }

   if ((from != nullptr) && (*from != 0))
   {
      if (!ParseKpiDay(from, dayFrom))
         return RCC_INVALID_ARGUMENT;
   }
   else
   {
      *dayFrom = (*dayTo / 10000) * 10000 + 101;
   }

   if ((*dayFrom > *dayTo) || (AddDaysToKpiDay(*dayFrom, KPI_MAX_DAYS_PER_REQUEST) <= *dayTo))
      return RCC_INVALID_ARGUMENT;
   return RCC_SUCCESS;
}

/**
 * Get KPI engine status document of facility: state of the engine and state of annual snapshot of each reporting
 * year from the year of the first daily record to the current one
 */
uint32_t GetKpiStatusDocument(const Facility& facility, json_t **document)
{
   KpiEngineStatus status;
   std::vector<std::pair<int32_t, KpiDayState>> days;
   if (!GetKpiEngineStatus(facility, &status) || !ReadKpiDayStates(facility.getId(), &days))
      return RCC_DB_FAILURE;

   json_t *snapshots = json_array();
   if (!days.empty())
   {
      int32_t currentYear = GetFacilityLocalDay(facility, time(nullptr)) / 10000;
      for(int32_t year = std::max(days.front().first / 10000, currentYear - 50); year <= currentYear; year++)
      {
         KpiSnapshotStatus snapshotStatus;
         if (!GetKpiSnapshotStatus(facility, year, &snapshotStatus))
         {
            json_decref(snapshots);
            return RCC_DB_FAILURE;
         }
         json_array_append_new(snapshots, KpiSnapshotStatusToJson(year, snapshotStatus));
      }
   }

   *document = KpiEngineStatusToJson(status);
   json_object_set_new(*document, "facilityId", json_integer(facility.getId()));
   json_object_set_new(*document, "firstDay", !days.empty() ? KpiDayToJson(days.front().first) : json_null());
   json_object_set_new(*document, "snapshots", snapshots);
   return RCC_SUCCESS;
}

/**
 * Get daily records of facility for window of facility-local days, with or without diagnostics of each day
 */
uint32_t GetKpiDailyRecordsDocument(const Facility& facility, int32_t dayFrom, int32_t dayTo, bool diagnostics, json_t **document)
{
   std::vector<KpiDailyRecord> records;
   std::vector<std::pair<int32_t, ComputationDiagnostic>> dayDiagnostics;
   if (!ReadKpiDailyRecords(facility.getId(), dayFrom, dayTo, &records) ||
       (diagnostics && !ReadKpiDailyDiagnostics(facility.getId(), dayFrom, dayTo, &dayDiagnostics)))
      return RCC_DB_FAILURE;
   *document = KpiDailyRecordsToJson(records, diagnostics ? &dayDiagnostics : nullptr, nullptr);
   return RCC_SUCCESS;
}

/**
 * Derive KPI of facility for window of facility-local days under given definition set (set in force for the year of
 * the last day if ID is null or empty). Returns RCC_INVALID_ARGUMENT for unknown definition set and
 * RCC_INCOMPATIBLE_OPERATION if facility is in design on the last day or window lies before its entry into operation.
 */
uint32_t DeriveKpiWindowDocument(const Facility& facility, int32_t dayFrom, int32_t dayTo, const wchar_t *setId, json_t **document)
{
   const RegulatoryDefinitionSet *set = nullptr;
   if ((setId != nullptr) && (*setId != 0))
   {
      set = FindDefinitionSet(setId);
      if (set == nullptr)
         return RCC_INVALID_ARGUMENT;
   }

   int32_t start, clipDay;
   if (!GetKpiWindowStart(facility, dayFrom, dayTo, &start) || !GetFacilityClipDay(facility, dayTo, &clipDay))
      return RCC_DB_FAILURE;
   if (start == 0)
      return RCC_INCOMPATIBLE_OPERATION;

   KpiWindow window;
   if (!DeriveKpiWindow(facility, dayFrom, dayTo, set, &window))
      return RCC_DB_FAILURE;
   *document = KpiWindowToJson(window);
   json_object_set_new(*document, "facilityId", json_integer(facility.getId()));
   json_object_set_new(*document, "clipDay", KpiDayToJson(clipDay));
   return RCC_SUCCESS;
}

/**
 * Get gap map of facility for window of facility-local days as seen by given user. Returns RCC_INVALID_ARGUMENT if
 * the window starts in the future.
 */
uint32_t GetKpiGapMapDocument(const Facility& facility, int32_t dayFrom, int32_t dayTo, uint32_t userId, json_t **document)
{
   time_t from = GetFacilityLocalDayStart(facility, dayFrom);
   time_t lastDayStart = GetFacilityLocalDayStart(facility, dayTo);
   if ((from == static_cast<time_t>(-1)) || (lastDayStart == static_cast<time_t>(-1)) || (from >= time(nullptr)))
      return RCC_INVALID_ARGUMENT;

   // Window ends at the start of the day following the last one; local day is 23 to 25 hours long
   time_t to = GetFacilityLocalDayStart(facility, GetFacilityLocalDay(facility, lastDayStart + 36 * 3600));
   *document = BuildGapMap(facility, from, to, userId);
   return (*document != nullptr) ? RCC_SUCCESS : RCC_DB_FAILURE;
}
