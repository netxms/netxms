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

#include "webapi.h"

/**
 * Handler for GET /v1/kpi/catalog
 */
int H_KpiCatalog(Context *context)
{
   json_t *catalog = GetKpiCatalog();
   context->setResponseData(catalog);
   json_decref(catalog);
   return 200;
}

/**
 * Find facility given by URL placeholder "object-id" and check given access rights. Returns nullptr and sets HTTP
 * response code if facility cannot be used (400 if object is not a facility).
 */
static shared_ptr<Facility> FindFacility(Context *context, uint64_t requiredRights, int *httpCode)
{
   shared_ptr<NetObj> object = FindObjectById(context->getPlaceholderValueAsUInt32(L"object-id"));
   if (object == nullptr)
   {
      *httpCode = 404;
      return shared_ptr<Facility>();
   }
   if (!object->checkAccessRights(context->getUserId(), requiredRights))
   {
      *httpCode = 403;
      return shared_ptr<Facility>();
   }
   if (object->getObjectClass() != OBJECT_FACILITY)
   {
      context->setErrorResponse("Object is not a facility");
      *httpCode = 400;
      return shared_ptr<Facility>();
   }
   return static_pointer_cast<Facility>(object);
}

/**
 * Send KPI document or error for given RCC. Takes ownership of the document. Reason of rejected request is taken
 * from error text if it is not empty.
 */
static int KpiResponse(Context *context, uint32_t rcc, json_t *document, const StringBuffer& errorText = StringBuffer(), int successCode = 200)
{
   int httpCode;
   switch(rcc)
   {
      case RCC_SUCCESS:
         if (document != nullptr)
            context->setResponseData(document);
         httpCode = successCode;
         break;
      case RCC_INVALID_ARGUMENT:
         context->setErrorResponse(!errorText.isEmpty() ? errorText.cstr() : L"Invalid request parameters");
         httpCode = 400;
         break;
      case RCC_ACCESS_DENIED:
         httpCode = 403;
         break;
      case RCC_INVALID_OBJECT_ID:
         httpCode = 404;
         break;
      case RCC_INCOMPATIBLE_OPERATION:
         context->setErrorResponse(!errorText.isEmpty() ? errorText.cstr() : L"Operation is not possible in current state of the facility");
         httpCode = 409;
         break;
      case RCC_OPERATION_IN_PROGRESS:
         context->setErrorResponse("Computation of daily KPI records is running for the facility");
         httpCode = 409;
         break;
      case RCC_DB_FAILURE:
         context->setErrorResponse("Database failure");
         httpCode = 500;
         break;
      default:
         context->setErrorResponse(!errorText.isEmpty() ? errorText.cstr() : L"Internal error");
         httpCode = 500;
         break;
   }
   json_decref(document);
   return httpCode;
}

/**
 * Get day range from query parameters "from" and "to"
 */
static inline uint32_t GetQueryDayRange(Context *context, const Facility& facility, int32_t *dayFrom, int32_t *dayTo)
{
   return GetKpiDayRange(facility, context->getQueryParameter("from"), context->getQueryParameter("to"), dayFrom, dayTo);
}

/**
 * Handler for GET /v1/objects/:object-id/kpi
 */
int H_KpiStatus(Context *context)
{
   int httpCode;
   shared_ptr<Facility> facility = FindFacility(context, OBJECT_ACCESS_READ, &httpCode);
   if (facility == nullptr)
      return httpCode;

   json_t *document = nullptr;
   uint32_t rcc = GetKpiStatusDocument(*facility, &document);
   return KpiResponse(context, rcc, document);
}

/**
 * Handler for GET /v1/objects/:object-id/kpi/records?from=&to=&diagnostics=
 */
int H_KpiDailyRecords(Context *context)
{
   int httpCode;
   shared_ptr<Facility> facility = FindFacility(context, OBJECT_ACCESS_READ, &httpCode);
   if (facility == nullptr)
      return httpCode;

   int32_t dayFrom, dayTo;
   json_t *document = nullptr;
   uint32_t rcc = GetQueryDayRange(context, *facility, &dayFrom, &dayTo);
   if (rcc == RCC_SUCCESS)
      rcc = GetKpiDailyRecordsDocument(*facility, dayFrom, dayTo, context->getQueryParameterAsBoolean("diagnostics"), &document);
   return KpiResponse(context, rcc, document);
}

/**
 * Handler for GET /v1/objects/:object-id/kpi/window?from=&to=&definitionSet=
 */
int H_KpiWindow(Context *context)
{
   int httpCode;
   shared_ptr<Facility> facility = FindFacility(context, OBJECT_ACCESS_READ, &httpCode);
   if (facility == nullptr)
      return httpCode;

   int32_t dayFrom, dayTo;
   json_t *document = nullptr;
   uint32_t rcc = GetQueryDayRange(context, *facility, &dayFrom, &dayTo);
   if (rcc == RCC_SUCCESS)
   {
      const char *set = context->getQueryParameter("definitionSet");
      wchar_t setId[64] = L"";
      if (set != nullptr)
      {
         size_t chars = utf8_to_wchar(set, -1, setId, 63);
         setId[chars] = 0;
      }
      rcc = DeriveKpiWindowDocument(*facility, dayFrom, dayTo, setId, &document);
   }
   return KpiResponse(context, rcc, document);
}

/**
 * Handler for GET /v1/objects/:object-id/kpi/gap-map?from=&to=
 */
int H_KpiGapMap(Context *context)
{
   int httpCode;
   shared_ptr<Facility> facility = FindFacility(context, OBJECT_ACCESS_READ, &httpCode);
   if (facility == nullptr)
      return httpCode;

   int32_t dayFrom, dayTo;
   json_t *document = nullptr;
   uint32_t rcc = GetQueryDayRange(context, *facility, &dayFrom, &dayTo);
   if (rcc == RCC_SUCCESS)
      rcc = GetKpiGapMapDocument(*facility, dayFrom, dayTo, context->getUserId(), &document);
   return KpiResponse(context, rcc, document);
}

/**
 * Send element of KPI configuration document of facility
 */
static int KpiConfigurationElement(Context *context, const char *element)
{
   int httpCode;
   shared_ptr<Facility> facility = FindFacility(context, OBJECT_ACCESS_READ, &httpCode);
   if (facility == nullptr)
      return httpCode;

   json_t *document = nullptr;
   uint32_t rcc = GetKpiConfigurationDocument(*facility, context->getUserId(), &document);
   if (rcc == RCC_SUCCESS)
   {
      json_t *part = json_incref(json_object_get(document, element));
      json_decref(document);
      document = part;
   }
   return KpiResponse(context, rcc, document);
}

/**
 * Handler for GET /v1/objects/:object-id/kpi/metering-profile
 */
int H_KpiMeteringProfile(Context *context)
{
   return KpiConfigurationElement(context, "profile");
}

/**
 * Handler for PUT /v1/objects/:object-id/kpi/metering-profile/:slot
 */
int H_KpiMeteringProfileRecordUpdate(Context *context)
{
   int httpCode;
   shared_ptr<Facility> facility = FindFacility(context, OBJECT_ACCESS_MANAGE_KPI, &httpCode);
   if (facility == nullptr)
      return httpCode;

   json_t *request = context->getRequestDocument();
   if (request == nullptr)
   {
      context->setErrorResponse("Missing or invalid JSON body");
      return 400;
   }

   StringBuffer errorText;
   uint32_t rcc = SetKpiProfileRecordFromJson(*facility, context->getPlaceholderValue(L"slot"), request, context, &errorText);
   if (rcc != RCC_SUCCESS)
      return KpiResponse(context, rcc, nullptr, errorText);

   std::vector<MeteringProfileRecord> profile;
   if (!LoadMeteringProfile(facility->getId(), &profile))
      return KpiResponse(context, RCC_DB_FAILURE, nullptr);
   const MeteringProfileRecord *record = FindMeteringProfileRecord(profile, context->getPlaceholderValue(L"slot"));
   return KpiResponse(context, RCC_SUCCESS, (record != nullptr) ? MeteringProfileRecordToJson(*record) : nullptr);
}

/**
 * Handler for DELETE /v1/objects/:object-id/kpi/metering-profile/:slot
 */
int H_KpiMeteringProfileRecordDelete(Context *context)
{
   int httpCode;
   shared_ptr<Facility> facility = FindFacility(context, OBJECT_ACCESS_MANAGE_KPI, &httpCode);
   if (facility == nullptr)
      return httpCode;

   StringBuffer errorText;
   uint32_t rcc = DeleteMeteringProfileRecord(*facility, context->getPlaceholderValue(L"slot"), context, &errorText);
   if (rcc == RCC_INVALID_ARGUMENT)
   {
      context->setErrorResponse(errorText.cstr());
      return 404;
   }
   return KpiResponse(context, rcc, nullptr, errorText, 204);
}

/**
 * Handler for GET /v1/objects/:object-id/kpi/declarations
 */
int H_KpiDeclarations(Context *context)
{
   return KpiConfigurationElement(context, "declarations");
}

/**
 * Handler for POST /v1/objects/:object-id/kpi/declarations
 */
int H_KpiDeclarationCreate(Context *context)
{
   int httpCode;
   shared_ptr<Facility> facility = FindFacility(context, OBJECT_ACCESS_MANAGE_KPI, &httpCode);
   if (facility == nullptr)
      return httpCode;

   json_t *request = context->getRequestDocument();
   if (request == nullptr)
   {
      context->setErrorResponse("Missing or invalid JSON body");
      return 400;
   }

   StringBuffer errorText;
   uint32_t rcc = SetKpiDeclarationFromJson(*facility, request, context, &errorText);
   return KpiResponse(context, rcc, nullptr, errorText, 204);
}

/**
 * Handler for GET /v1/objects/:object-id/kpi/proxies
 */
int H_KpiProxies(Context *context)
{
   return KpiConfigurationElement(context, "proxies");
}

/**
 * Common part of handlers that create append only records (proxy declarations and sets of model parameters). ID of
 * superseded record is taken from given placeholder (0 if route does not have it).
 */
static int CreateKpiRecord(Context *context, const wchar_t *idPlaceholder, uint32_t (*handler)(const Facility&, uint32_t, json_t*, const GenericClientSession*, uint32_t*, StringBuffer*))
{
   int httpCode;
   shared_ptr<Facility> facility = FindFacility(context, OBJECT_ACCESS_MANAGE_KPI, &httpCode);
   if (facility == nullptr)
      return httpCode;

   json_t *request = context->getRequestDocument();
   if (request == nullptr)
   {
      context->setErrorResponse("Missing or invalid JSON body");
      return 400;
   }

   uint32_t id = 0;
   StringBuffer errorText;
   uint32_t rcc = handler(*facility, context->getPlaceholderValueAsUInt32(idPlaceholder), request, context, &id, &errorText);
   return KpiResponse(context, rcc, (rcc == RCC_SUCCESS) ? json_pack("{s:I}", "id", static_cast<json_int_t>(id)) : nullptr, errorText, 201);
}

/**
 * Handler for POST /v1/objects/:object-id/kpi/proxies
 */
int H_KpiProxyCreate(Context *context)
{
   return CreateKpiRecord(context, L"proxy-id",
      [] (const Facility& facility, uint32_t id, json_t *request, const GenericClientSession *session, uint32_t *newId, StringBuffer *errorText) -> uint32_t
      {
         return AddKpiProxyFromJson(facility, request, session, newId, errorText);
      });
}

/**
 * Handler for POST /v1/objects/:object-id/kpi/proxies/:proxy-id/supersede
 */
int H_KpiProxySupersede(Context *context)
{
   return CreateKpiRecord(context, L"proxy-id", SupersedeKpiProxyFromJson);
}

/**
 * Handler for POST /v1/objects/:object-id/kpi/proxies/:proxy-id/end
 */
int H_KpiProxyEnd(Context *context)
{
   return CreateKpiRecord(context, L"proxy-id", EndKpiProxyFromJson);
}

/**
 * Handler for GET /v1/objects/:object-id/kpi/model-parameter-sets
 */
int H_KpiModelParameterSets(Context *context)
{
   return KpiConfigurationElement(context, "modelParameterSets");
}

/**
 * Handler for POST /v1/objects/:object-id/kpi/model-parameter-sets
 */
int H_KpiModelParameterSetCreate(Context *context)
{
   return CreateKpiRecord(context, L"set-id",
      [] (const Facility& facility, uint32_t id, json_t *request, const GenericClientSession *session, uint32_t *newId, StringBuffer *errorText) -> uint32_t
      {
         return AddKpiModelParameterSetFromJson(facility, request, session, newId, errorText);
      });
}

/**
 * Handler for POST /v1/objects/:object-id/kpi/model-parameter-sets/:set-id/supersede
 */
int H_KpiModelParameterSetSupersede(Context *context)
{
   return CreateKpiRecord(context, L"set-id", SupersedeKpiModelParameterSetFromJson);
}

/**
 * Handler for POST /v1/objects/:object-id/kpi/compute and /v1/objects/:object-id/kpi/recompute
 */
static int ComputeKpiDays(Context *context, bool recompute)
{
   int httpCode;
   shared_ptr<Facility> facility = FindFacility(context, OBJECT_ACCESS_MANAGE_KPI, &httpCode);
   if (facility == nullptr)
      return httpCode;

   json_t *request = context->getRequestDocument();
   if (request == nullptr)
   {
      context->setErrorResponse("Missing or invalid JSON body");
      return 400;
   }

   int32_t dayFrom, dayTo;
   json_t *document = nullptr;
   StringBuffer errorText;
   uint32_t rcc = GetKpiComputationRangeFromJson(*facility, request, &dayFrom, &dayTo, &errorText);
   if (rcc == RCC_SUCCESS)
   {
      rcc = recompute ?
         StartKpiRecomputation(facility, dayFrom, dayTo, json_object_get_string(request, "reason", L""), context, &document, &errorText) :
         StartKpiComputation(facility, dayFrom, dayTo, context, &document, &errorText);
   }
   int successCode = (json_integer_value(json_object_get(document, "taskId")) != 0) ? 202 : 200;
   return KpiResponse(context, rcc, document, errorText, successCode);
}

/**
 * Handler for POST /v1/objects/:object-id/kpi/compute
 */
int H_KpiCompute(Context *context)
{
   return ComputeKpiDays(context, false);
}

/**
 * Handler for POST /v1/objects/:object-id/kpi/recompute
 */
int H_KpiRecompute(Context *context)
{
   return ComputeKpiDays(context, true);
}

/**
 * Handler for POST /v1/objects/:object-id/kpi/resync
 */
int H_KpiResync(Context *context)
{
   int httpCode;
   shared_ptr<Facility> facility = FindFacility(context, OBJECT_ACCESS_MANAGE_KPI, &httpCode);
   if (facility == nullptr)
      return httpCode;
   return KpiResponse(context, ResyncKpiDcis(*facility), nullptr, StringBuffer(L"KPI engine does not process the facility"), 204);
}

/**
 * Handler for GET /v1/objects/:object-id/kpi/ledger?yearFrom=&yearTo=
 */
int H_KpiLedger(Context *context)
{
   int httpCode;
   shared_ptr<Facility> facility = FindFacility(context, OBJECT_ACCESS_READ, &httpCode);
   if (facility == nullptr)
      return httpCode;

   json_t *document = nullptr;
   uint32_t rcc = GetKpiLedgerDocument(*facility, context->getQueryParameterAsInt32("yearFrom", 0), context->getQueryParameterAsInt32("yearTo", 0), &document);
   if (rcc == RCC_SUCCESS)
   {
      json_t *entries = json_incref(json_object_get(document, "entries"));
      json_decref(document);
      document = entries;
   }
   return KpiResponse(context, rcc, document);
}

/**
 * Common part of ledger entry change handlers
 */
static int ModifyKpiLedger(Context *context, bool supersede)
{
   int httpCode;
   shared_ptr<Facility> facility = FindFacility(context, OBJECT_ACCESS_MANAGE_KPI, &httpCode);
   if (facility == nullptr)
      return httpCode;

   json_t *request = context->getRequestDocument();
   if (request == nullptr)
   {
      context->setErrorResponse("Missing or invalid JSON body");
      return 400;
   }

   uint32_t id = 0;
   StringBuffer errorText;
   uint32_t rcc = supersede ?
      SupersedeKpiLedgerEntryFromJson(*facility, context->getPlaceholderValueAsUInt32(L"entry-id"), request, context, &id, &errorText) :
      AddKpiLedgerEntryFromJson(*facility, request, context, &id, &errorText);
   return KpiResponse(context, rcc, (rcc == RCC_SUCCESS) ? json_pack("{s:I}", "id", static_cast<json_int_t>(id)) : nullptr, errorText, 201);
}

/**
 * Handler for POST /v1/objects/:object-id/kpi/ledger
 */
int H_KpiLedgerEntryCreate(Context *context)
{
   return ModifyKpiLedger(context, false);
}

/**
 * Handler for POST /v1/objects/:object-id/kpi/ledger/:entry-id/supersede
 */
int H_KpiLedgerEntrySupersede(Context *context)
{
   return ModifyKpiLedger(context, true);
}

/**
 * Handler for GET /v1/objects/:object-id/kpi/ledger/qualification?year=&definitionSet=
 */
int H_KpiLedgerQualification(Context *context)
{
   int httpCode;
   shared_ptr<Facility> facility = FindFacility(context, OBJECT_ACCESS_READ, &httpCode);
   if (facility == nullptr)
      return httpCode;

   const char *set = context->getQueryParameter("definitionSet");
   wchar_t setId[64] = L"";
   if (set != nullptr)
   {
      size_t chars = utf8_to_wchar(set, -1, setId, 63);
      setId[chars] = 0;
   }
   json_t *document = nullptr;
   uint32_t rcc = QualifyKpiLedger(*facility, context->getQueryParameterAsInt32("year", 0), setId, &document);
   return KpiResponse(context, rcc, document);
}

/**
 * Handler for GET /v1/objects/:object-id/kpi/snapshots
 */
int H_KpiSnapshots(Context *context)
{
   int httpCode;
   shared_ptr<Facility> facility = FindFacility(context, OBJECT_ACCESS_READ, &httpCode);
   if (facility == nullptr)
      return httpCode;

   json_t *document = nullptr;
   uint32_t rcc = GetKpiSnapshotsDocument(*facility, &document);
   return KpiResponse(context, rcc, document);
}

/**
 * Handler for GET /v1/objects/:object-id/kpi/snapshots/:snapshot-id - snapshot content exactly as frozen
 */
int H_KpiSnapshotContent(Context *context)
{
   int httpCode;
   shared_ptr<Facility> facility = FindFacility(context, OBJECT_ACCESS_READ, &httpCode);
   if (facility == nullptr)
      return httpCode;

   json_t *header;
   char *content = nullptr;
   uint32_t rcc = GetKpiSnapshot(*facility, context->getPlaceholderValueAsUInt32(L"snapshot-id"), &header, &content);
   if (rcc != RCC_SUCCESS)
   {
      context->setErrorResponse("Facility has no snapshot with given ID");
      return 404;
   }
   json_decref(header);
   context->setResponseData(content, strlen(content), "application/json");
   MemFree(content);
   return 200;
}

/**
 * Handler for POST /v1/objects/:object-id/kpi/snapshots
 */
int H_KpiSnapshotFreeze(Context *context)
{
   int httpCode;
   shared_ptr<Facility> facility = FindFacility(context, OBJECT_ACCESS_MANAGE_KPI, &httpCode);
   if (facility == nullptr)
      return httpCode;

   json_t *request = context->getRequestDocument();
   if (request == nullptr)
   {
      context->setErrorResponse("Missing or invalid JSON body");
      return 400;
   }

   uint32_t id = 0;
   StringBuffer errorText;
   uint32_t rcc = FreezeKpiSnapshot(*facility, json_object_get_int32(request, "year", 0), json_object_get_string(request, "reason", L""), context, &id, &errorText);
   return KpiResponse(context, rcc, (rcc == RCC_SUCCESS) ? json_pack("{s:I}", "id", static_cast<json_int_t>(id)) : nullptr, errorText, 201);
}
