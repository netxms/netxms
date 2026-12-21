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
** File: kpi.cpp
**
**/

#include "aitools.h"

/**
 * Longest window (in days) accepted by KPI tools
 */
#define MAX_TOOL_WINDOW_DAYS 366

/**
 * Find facility given in "object" argument and check read access. Returns error message or empty string.
 */
static std::string FindFacility(json_t *arguments, uint32_t userId, shared_ptr<Facility> *facility)
{
   shared_ptr<NetObj> object = FindObjectByNameOrId(arguments, "object", OBJECT_FACILITY);
   if ((object == nullptr) || (object->getObjectClass() != OBJECT_FACILITY))
      return "Facility not found";
   if (!object->checkAccessRights(userId, OBJECT_ACCESS_READ))
      return "Access denied";
   *facility = static_pointer_cast<Facility>(object);
   return std::string();
}

/**
 * Get window of facility-local days from "from" and "to" arguments. Returns error message or empty string.
 */
static std::string GetWindow(json_t *arguments, const Facility& facility, int32_t *dayFrom, int32_t *dayTo)
{
   if (GetKpiDayRange(facility, json_object_get_string_utf8(arguments, "from", nullptr), json_object_get_string_utf8(arguments, "to", nullptr), dayFrom, dayTo) != RCC_SUCCESS)
      return "Invalid window (days must be given as YYYY-MM-DD, first day not after the last one)";
   if (AddDaysToKpiDay(*dayFrom, MAX_TOOL_WINDOW_DAYS) <= *dayTo)
      return "Window is longer than one year; request one reporting year or less at a time";
   return std::string();
}

/**
 * Handler for get-facility-kpi tool
 */
AIToolResult F_GetFacilityKpi(json_t *arguments, uint32_t userId)
{
   shared_ptr<Facility> facility;
   std::string error = FindFacility(arguments, userId, &facility);
   if (!error.empty())
      return AIToolResult::error(error);

   int32_t dayFrom, dayTo;
   error = GetWindow(arguments, *facility, &dayFrom, &dayTo);
   if (!error.empty())
      return AIToolResult::error(error);

   json_t *status;
   uint32_t rcc = GetKpiStatusDocument(*facility, &status);
   if (rcc != RCC_SUCCESS)
      return AIToolResult::error("Cannot read KPI engine state (database failure)");

   json_t *output = json_object();
   json_object_set_new(output, "facilityId", json_integer(facility->getId()));
   json_object_set_new(output, "facilityName", json_string_w(facility->getName()));
   json_object_set_new(output, "status", status);

   json_t *window = nullptr;
   String setId = json_object_get_string(arguments, "definitionSet", L"");
   rcc = DeriveKpiWindowDocument(*facility, dayFrom, dayTo, setId, &window);
   if (rcc == RCC_SUCCESS)
   {
      json_object_set_new(output, "window", window);
   }
   else if (rcc == RCC_INCOMPATIBLE_OPERATION)
   {
      json_object_set_new(output, "window", json_null());
      json_object_set_new(output, "windowNote", json_string("Facility is in design or not in operation in the requested window"));
   }
   else
   {
      json_decref(output);
      return AIToolResult::error((rcc == RCC_INVALID_ARGUMENT) ? "Unknown definition set" : "Cannot derive KPI window (database failure)");
   }
   return JsonToString(output);
}

/**
 * Handler for get-kpi-gap-map tool
 */
AIToolResult F_GetKpiGapMap(json_t *arguments, uint32_t userId)
{
   shared_ptr<Facility> facility;
   std::string error = FindFacility(arguments, userId, &facility);
   if (!error.empty())
      return AIToolResult::error(error);

   int32_t dayFrom, dayTo;
   error = GetWindow(arguments, *facility, &dayFrom, &dayTo);
   if (!error.empty())
      return AIToolResult::error(error);

   json_t *map;
   uint32_t rcc = GetKpiGapMapDocument(*facility, dayFrom, dayTo, userId, &map);
   if (rcc == RCC_INVALID_ARGUMENT)
      return AIToolResult::error("Window must not start in the future");
   if (rcc != RCC_SUCCESS)
      return AIToolResult::error("Cannot build gap map (database failure)");
   return JsonToString(map);
}
