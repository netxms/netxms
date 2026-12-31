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
 * Text shown in audit log as origin of changes made through KPI tools
 */
#define AUDIT_ORIGIN L"AI assistant"

/**
 * Find facility given in "object" argument and check access (read access is always required). Returns error message
 * or empty string.
 */
static std::string FindFacility(json_t *arguments, uint32_t userId, shared_ptr<Facility> *facility, uint64_t requiredRights = OBJECT_ACCESS_READ)
{
   shared_ptr<NetObj> object = FindObjectByNameOrId(arguments, "object", OBJECT_FACILITY);
   if ((object == nullptr) || (object->getObjectClass() != OBJECT_FACILITY))
      return "Facility not found";
   if (!object->checkAccessRights(userId, OBJECT_ACCESS_READ))
      return "Access denied";
   if (!object->checkAccessRights(userId, requiredRights))
   {
      return (requiredRights & OBJECT_ACCESS_MANAGE_KPI) ?
         "Access denied (object access right \"Manage energy KPI\" on the facility is required; it is not part of default administrator rights)" :
         "Access denied (no right to modify the facility)";
   }
   *facility = static_pointer_cast<Facility>(object);
   return std::string();
}

/**
 * Create result of failed KPI request from reason given by the server core, or from request completion code if
 * there is no reason
 */
static AIToolResult KpiRequestError(uint32_t rcc, const StringBuffer& errorText)
{
   if (!errorText.isEmpty())
   {
      char *text = UTF8StringFromWideString(errorText);
      std::string message(text);
      MemFree(text);
      return AIToolResult::error(message);
   }
   switch(rcc)
   {
      case RCC_DB_FAILURE:
         return AIToolResult::error("Database failure");
      case RCC_INVALID_ARGUMENT:
         return AIToolResult::error("Invalid argument");
      case RCC_INVALID_OBJECT_ID:
         return AIToolResult::error("Record with given ID does not exist");
      case RCC_OPERATION_IN_PROGRESS:
         return AIToolResult::error("Another KPI computation is running for the facility");
      default:
         return AIToolResult::error(std::string("Request failed (server error code ") + std::to_string(rcc) + ")");
   }
}

/**
 * Get window of facility-local days from "from" and "to" arguments. Returns error message or empty string.
 */
static std::string GetWindow(json_t *arguments, const Facility& facility, int32_t *dayFrom, int32_t *dayTo)
{
   if (GetKpiDayRangeFromJson(facility, arguments, dayFrom, dayTo, nullptr) != RCC_SUCCESS)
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

/**
 * Handler for get-kpi-configuration tool
 */
AIToolResult F_GetKpiConfiguration(json_t *arguments, uint32_t userId)
{
   shared_ptr<Facility> facility;
   std::string error = FindFacility(arguments, userId, &facility);
   if (!error.empty())
      return AIToolResult::error(error);

   json_t *status, *configuration;
   if (GetKpiStatusDocument(*facility, &status) != RCC_SUCCESS)
      return AIToolResult::error("Cannot read KPI engine state (database failure)");
   if (GetKpiConfigurationDocument(*facility, userId, &configuration) != RCC_SUCCESS)
   {
      json_decref(status);
      return AIToolResult::error("Cannot read KPI configuration (database failure)");
   }

   json_t *output = json_object();
   json_object_set_new(output, "facilityId", json_integer(facility->getId()));
   json_object_set_new(output, "facilityName", json_string_w(facility->getName()));

   TimeZoneRule rule;
   SharedString timeZone = facility->getTimeZone();
   json_object_set_new(output, "timeZone", (facility->getTimeZoneRule(&rule) && !timeZone.isEmpty()) ? json_string_w(timeZone.cstr()) : json_null());
   SharedString providerId = facility->getProviderId();
   json_object_set_new(output, "providerId", !providerId.isEmpty() ? json_string_w(providerId.cstr()) : json_null());
   json_object_set_new(output, "settlementLag", json_integer(facility->getSettlementLag()));
   json_object_set_new(output, "canManageKpi", json_boolean(facility->checkAccessRights(userId, OBJECT_ACCESS_MANAGE_KPI)));
   json_object_set_new(output, "canModifyFacility", json_boolean(facility->checkAccessRights(userId, OBJECT_ACCESS_MODIFY)));
   json_object_set_new(output, "status", status);

   json_object_set(output, "profile", json_object_get(configuration, "profile"));
   json_object_set(output, "declarations", json_object_get(configuration, "declarations"));
   json_object_set(output, "proxies", json_object_get(configuration, "proxies"));
   json_object_set(output, "modelParameterSets", json_object_get(configuration, "modelParameterSets"));
   json_decref(configuration);

   // Only slots that are computed and slots for additional provider input are described; other catalog tags feed nothing
   // and are listed by tag
   json_t *catalog = GetKpiCatalog();
   json_t *slots = json_array();
   json_t *contextSlots = json_array();
   json_t *ignoredTags = json_array();
   size_t index;
   json_t *slot;
   json_array_foreach(json_object_get(catalog, "slots"), index, slot)
   {
      if (!strcmp(json_object_get_string_utf8(slot, "tier", ""), "FIRST_CLASS"))
      {
         json_object_del(slot, "tier");
         json_array_append(slots, slot);
      }
      else if (!strcmp(json_object_get_string_utf8(slot, "tier", ""), "CONTEXT"))
      {
         json_object_del(slot, "tier");
         json_array_append(contextSlots, slot);
      }
      else
      {
         json_array_append(ignoredTags, json_object_get(slot, "tag"));
      }
   }
   json_object_set_new(output, "slots", slots);
   json_object_set_new(output, "contextSlots", contextSlots);
   json_object_set_new(output, "ignoredTags", ignoredTags);
   json_object_set(output, "providers", json_object_get(catalog, "providers"));
   json_object_set(output, "declarationKeys", json_object_get(catalog, "declarationKeys"));
   json_decref(catalog);
   return JsonToString(output);
}

/**
 * Handler for find-kpi-meter-candidates tool
 */
AIToolResult F_FindKpiMeterCandidates(json_t *arguments, uint32_t userId)
{
   shared_ptr<Facility> facility;
   std::string error = FindFacility(arguments, userId, &facility);
   if (!error.empty())
      return AIToolResult::error(error);

   json_t *request = json_object();
   if (json_object_get(arguments, "scope") != nullptr)
   {
      shared_ptr<NetObj> scope = FindObjectByNameOrId(arguments, "scope");
      if ((scope == nullptr) || !scope->checkAccessRights(userId, OBJECT_ACCESS_READ))
      {
         json_decref(request);
         return AIToolResult::error("Scope object not found");
      }
      json_object_set_new(request, "scope", json_integer(scope->getId()));
   }
   static const char *elements[] = { "quantity", "binding" };
   for(const char *e : elements)
      if (json_is_string(json_object_get(arguments, e)))
         json_object_set(request, e, json_object_get(arguments, e));
   json_object_set_new(request, "limit", json_integer(json_object_get_int32(arguments, "limit", 200)));

   json_t *document;
   StringBuffer errorText;
   uint32_t rcc = GetKpiMeterCandidatesDocument(*facility, request, userId, &document, &errorText);
   json_decref(request);
   if (rcc != RCC_SUCCESS)
      return KpiRequestError(rcc, errorText);
   return JsonToString(document);
}

/**
 * Handler for bind-kpi-meters tool
 */
AIToolResult F_BindKpiMeters(json_t *arguments, uint32_t userId)
{
   shared_ptr<Facility> facility;
   std::string error = FindFacility(arguments, userId, &facility);
   if (!error.empty())
      return AIToolResult::error(error);

   json_t *meters = json_object_get_array_ex(arguments, "meters");
   if (meters == nullptr)
      return AIToolResult::error("List of meters must be provided");

   json_t *request = json_object();
   json_object_set_new(request, "meters", meters);
   json_object_set_new(request, "validateOnly", json_boolean(json_object_get_boolean(arguments, "validateOnly", false)));

   DetachedClientSession session(userId, AUDIT_ORIGIN);
   json_t *document;
   StringBuffer errorText;
   uint32_t rcc = BindKpiMetersFromJson(*facility, request, &session, &document, &errorText);
   json_decref(request);
   if (rcc != RCC_SUCCESS)
      return KpiRequestError(rcc, errorText);

   // Request failed if no element passed
   bool failed = true;
   size_t index;
   json_t *result;
   json_array_foreach(json_object_get(document, "meters"), index, result)
   {
      const char *status = json_object_get_string_utf8(result, "status", "");
      if (strcmp(status, "FAILED") && strcmp(status, "REJECTED"))
         failed = false;
   }
   return AIToolResult(JsonToString(document), failed);
}

/**
 * Replace number given as string in element of JSON object with number. Types of elements within nested objects are
 * not described to the model by tool schema, and core functions that parse KPI documents are strict.
 */
static void CoerceNumber(json_t *object, const char *key, bool integer)
{
   json_t *value = json_object_get(object, key);
   if (!json_is_string(value))
      return;
   const char *text = json_string_value(value);
   char *eptr;
   if (integer)
   {
      long long n = strtoll(text, &eptr, 10);
      if ((*text != 0) && (*eptr == 0))
         json_object_set_new(object, key, json_integer(n));
   }
   else
   {
      double d = strtod(text, &eptr);
      if ((*text != 0) && (*eptr == 0))
         json_object_set_new(object, key, json_real(d));
   }
}

/**
 * Create copy of metering profile record given to the tool in the form expected by the server core: summing level
 * given as JSON text or as "<class>[:<power domain type>]" becomes an object
 */
static json_t *NormalizeProfileRecord(json_t *record)
{
   json_t *copy = json_copy(record);
   CoerceNumber(copy, "expectedBindings", true);

   json_t *level = json_object_get(copy, "summingLevel");
   if (json_is_string(level))
   {
      const char *text = json_string_value(level);
      if (*text == '{')
      {
         json_t *parsed = json_loads(text, 0, nullptr);
         if (parsed != nullptr)
            json_object_set_new(copy, "summingLevel", parsed);
      }
      else if (*text != 0)
      {
         char className[64];
         strlcpy(className, text, sizeof(className));
         char *separator = strchr(className, ':');
         if (separator != nullptr)
            *separator = 0;
         json_t *parsed = json_object();
         json_object_set_new(parsed, "class", json_string(className));
         if (separator != nullptr)
            json_object_set_new(parsed, "domainType", json_string(separator + 1));
         json_object_set_new(copy, "summingLevel", parsed);
      }
      else
      {
         json_object_del(copy, "summingLevel");
      }
   }
   return copy;
}

/**
 * Handler for set-kpi-metering-profile tool
 */
AIToolResult F_SetKpiMeteringProfile(json_t *arguments, uint32_t userId)
{
   shared_ptr<Facility> facility;
   std::string error = FindFacility(arguments, userId, &facility, OBJECT_ACCESS_MANAGE_KPI);
   if (!error.empty())
      return AIToolResult::error(error);

   json_t *records = json_object_get_array_ex(arguments, "records");
   if ((records == nullptr) || (json_array_size(records) == 0))
   {
      json_decref(records);
      return AIToolResult::error("List of metering profile records must be provided");
   }

   DetachedClientSession session(userId, AUDIT_ORIGIN);
   bool failed = true;
   json_t *results = json_array();
   size_t index;
   json_t *record;
   json_array_foreach(records, index, record)
   {
      String slot = json_object_get_string(record, "slot", L"");
      json_t *result = json_object();
      json_object_set_new(result, "slot", json_string_w(slot));

      StringBuffer errorText;
      json_t *request = json_is_object(record) ? NormalizeProfileRecord(record) : json_incref(record);
      uint32_t rcc = SetKpiProfileRecordFromJson(*facility, slot, request, &session, &errorText);
      json_decref(request);
      if (rcc == RCC_SUCCESS)
      {
         failed = false;
         json_object_set_new(result, "status", json_string("SET"));
      }
      else
      {
         json_object_set_new(result, "status", json_string("FAILED"));
         json_object_set_new(result, "error", json_string(KpiRequestError(rcc, errorText).text.c_str()));
      }
      json_array_append_new(results, result);
   }
   json_decref(records);

   json_t *output = json_object();
   json_object_set_new(output, "facilityId", json_integer(facility->getId()));
   json_object_set_new(output, "records", results);
   return AIToolResult(JsonToString(output), failed);
}

/**
 * Handler for set-kpi-declaration tool
 */
AIToolResult F_SetKpiDeclaration(json_t *arguments, uint32_t userId)
{
   shared_ptr<Facility> facility;
   std::string error = FindFacility(arguments, userId, &facility, OBJECT_ACCESS_MANAGE_KPI);
   if (!error.empty())
      return AIToolResult::error(error);

   DetachedClientSession session(userId, AUDIT_ORIGIN);
   StringBuffer errorText;
   uint32_t rcc = SetKpiDeclarationFromJson(*facility, arguments, &session, &errorText);
   if (rcc != RCC_SUCCESS)
      return KpiRequestError(rcc, errorText);
   return "Declaration set";
}

/**
 * Create result of successful proxy declaration request
 */
static AIToolResult ProxyRequestResult(const char *action, uint32_t id)
{
   char buffer[128];
   snprintf(buffer, sizeof(buffer), "Proxy declaration %s; ID of the declaration in force is %u", action, id);
   return std::string(buffer);
}

/**
 * Handler for add-kpi-proxy tool
 */
AIToolResult F_AddKpiProxy(json_t *arguments, uint32_t userId)
{
   shared_ptr<Facility> facility;
   std::string error = FindFacility(arguments, userId, &facility, OBJECT_ACCESS_MANAGE_KPI);
   if (!error.empty())
      return AIToolResult::error(error);

   json_t *request = json_copy(arguments);
   CoerceNumber(request, "dailyQuantity", false);
   DetachedClientSession session(userId, AUDIT_ORIGIN);
   uint32_t id;
   StringBuffer errorText;
   uint32_t rcc = AddKpiProxyFromJson(*facility, request, &session, &id, &errorText);
   json_decref(request);
   if (rcc != RCC_SUCCESS)
      return KpiRequestError(rcc, errorText);
   return ProxyRequestResult("added", id);
}

/**
 * Handler for supersede-kpi-proxy tool
 */
AIToolResult F_SupersedeKpiProxy(json_t *arguments, uint32_t userId)
{
   shared_ptr<Facility> facility;
   std::string error = FindFacility(arguments, userId, &facility, OBJECT_ACCESS_MANAGE_KPI);
   if (!error.empty())
      return AIToolResult::error(error);

   uint32_t id = json_object_get_uint32(arguments, "id", 0);
   if (id == 0)
      return AIToolResult::error("ID of proxy declaration must be provided");

   json_t *request = json_copy(arguments);
   CoerceNumber(request, "dailyQuantity", false);
   DetachedClientSession session(userId, AUDIT_ORIGIN);
   uint32_t newId;
   StringBuffer errorText;
   uint32_t rcc = SupersedeKpiProxyFromJson(*facility, id, request, &session, &newId, &errorText);
   json_decref(request);
   if (rcc != RCC_SUCCESS)
      return KpiRequestError(rcc, errorText);
   return ProxyRequestResult("superseded", newId);
}

/**
 * Handler for end-kpi-proxy tool
 */
AIToolResult F_EndKpiProxy(json_t *arguments, uint32_t userId)
{
   shared_ptr<Facility> facility;
   std::string error = FindFacility(arguments, userId, &facility, OBJECT_ACCESS_MANAGE_KPI);
   if (!error.empty())
      return AIToolResult::error(error);

   uint32_t id = json_object_get_uint32(arguments, "id", 0);
   if (id == 0)
      return AIToolResult::error("ID of proxy declaration must be provided");

   DetachedClientSession session(userId, AUDIT_ORIGIN);
   uint32_t newId;
   StringBuffer errorText;
   uint32_t rcc = EndKpiProxyFromJson(*facility, id, arguments, &session, &newId, &errorText);
   if (rcc != RCC_SUCCESS)
      return KpiRequestError(rcc, errorText);
   return ProxyRequestResult("ended", newId);
}

/**
 * Handler for set-kpi-computation-provider tool
 */
AIToolResult F_SetKpiComputationProvider(json_t *arguments, uint32_t userId)
{
   shared_ptr<Facility> facility;
   std::string error = FindFacility(arguments, userId, &facility, OBJECT_ACCESS_MODIFY);
   if (!error.empty())
      return AIToolResult::error(error);

   json_t *attributes = json_object();
   const char *provider = json_object_get_string_utf8(arguments, "provider", nullptr);
   if (provider != nullptr)
   {
      if (!stricmp(provider, "none"))
      {
         json_object_set_new(attributes, "providerId", json_null());
      }
      else
      {
         if (FindComputationProvider(String(provider, "utf-8")) == nullptr)
         {
            json_decref(attributes);
            return AIToolResult::error("Computation provider is not registered (its server module is not loaded)");
         }
         json_object_set_new(attributes, "providerId", json_string(provider));
      }
   }
   json_t *settlementLag = json_object_get(arguments, "settlementLag");
   if ((settlementLag != nullptr) && !json_is_null(settlementLag))
   {
      int32_t days = json_object_get_int32(arguments, "settlementLag", -1);
      if ((days < 0) || (days > 365))
      {
         json_decref(attributes);
         return AIToolResult::error("Settlement lag must be a number of days from 0 to 365");
      }
      json_object_set_new(attributes, "settlementLag", json_integer(days));
   }
   if (json_object_size(attributes) == 0)
   {
      json_decref(attributes);
      return AIToolResult::error("Provider or settlement lag must be provided");
   }

   json_t *oldValue = json_object();
   json_object_set_new(oldValue, "providerId", json_string_w(facility->getProviderId().cstr()));
   json_object_set_new(oldValue, "settlementLag", json_integer(facility->getSettlementLag()));

   json_t *request = json_object();
   json_object_set_new(request, "facility", attributes);
   DetachedClientSession session(userId, AUDIT_ORIGIN);
   uint32_t rcc = facility->NetObj::modifyFromJSON(request, &session);   // AutoBindTarget has method of the same name
   json_decref(request);
   if (rcc != RCC_SUCCESS)
   {
      json_decref(oldValue);
      return KpiRequestError(rcc, StringBuffer());
   }

   json_t *newValue = json_object();
   json_object_set_new(newValue, "providerId", json_string_w(facility->getProviderId().cstr()));
   json_object_set_new(newValue, "settlementLag", json_integer(facility->getSettlementLag()));
   session.writeAuditLogWithValues(AUDIT_OBJECTS, true, facility->getId(), oldValue, newValue, L"KPI computation settings of facility %s changed", facility->getName());
   json_decref(oldValue);
   return JsonToString(newValue);
}

/**
 * Start computation of days given in "from" and "to" arguments; recomputation if reason is given
 */
static AIToolResult StartComputation(json_t *arguments, uint32_t userId, bool recompute)
{
   shared_ptr<Facility> facility;
   std::string error = FindFacility(arguments, userId, &facility, OBJECT_ACCESS_MANAGE_KPI);
   if (!error.empty())
      return AIToolResult::error(error);

   int32_t dayFrom, dayTo;
   StringBuffer errorText;
   uint32_t rcc = GetKpiComputationRangeFromJson(*facility, arguments, &dayFrom, &dayTo, &errorText);
   if (rcc != RCC_SUCCESS)
      return KpiRequestError(rcc, errorText);

   DetachedClientSession session(userId, AUDIT_ORIGIN);
   json_t *document;
   rcc = recompute ?
      StartKpiRecomputation(facility, dayFrom, dayTo, json_object_get_string(arguments, "reason", L""), &session, &document, &errorText) :
      StartKpiComputation(facility, dayFrom, dayTo, &session, &document, &errorText);
   if (rcc != RCC_SUCCESS)
      return KpiRequestError(rcc, errorText);
   return JsonToString(document);
}

/**
 * Handler for compute-kpi-days tool
 */
AIToolResult F_ComputeKpiDays(json_t *arguments, uint32_t userId)
{
   return StartComputation(arguments, userId, false);
}

/**
 * Handler for recompute-kpi-days tool
 */
AIToolResult F_RecomputeKpiDays(json_t *arguments, uint32_t userId)
{
   return StartComputation(arguments, userId, true);
}
