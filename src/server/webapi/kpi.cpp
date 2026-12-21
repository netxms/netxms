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
 * Send KPI document or error for given RCC. Takes ownership of the document.
 */
static int KpiResponse(Context *context, uint32_t rcc, json_t *document, int successCode = 200)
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
         context->setErrorResponse("Invalid request parameters");
         httpCode = 400;
         break;
      case RCC_ACCESS_DENIED:
         httpCode = 403;
         break;
      case RCC_INVALID_OBJECT_ID:
         httpCode = 404;
         break;
      case RCC_INCOMPATIBLE_OPERATION:
         context->setErrorResponse("Operation is not possible in current state of the facility");
         httpCode = 409;
         break;
      case RCC_DB_FAILURE:
         context->setErrorResponse("Database failure");
         httpCode = 500;
         break;
      default:
         context->setErrorResponse("Internal error");
         httpCode = 500;
         break;
   }
   json_decref(document);
   return httpCode;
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
   uint32_t rcc = GetKpiDayRange(*facility, context->getQueryParameter("from"), context->getQueryParameter("to"), &dayFrom, &dayTo);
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
   uint32_t rcc = GetKpiDayRange(*facility, context->getQueryParameter("from"), context->getQueryParameter("to"), &dayFrom, &dayTo);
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
   uint32_t rcc = GetKpiDayRange(*facility, context->getQueryParameter("from"), context->getQueryParameter("to"), &dayFrom, &dayTo);
   if (rcc == RCC_SUCCESS)
      rcc = GetKpiGapMapDocument(*facility, dayFrom, dayTo, context->getUserId(), &document);
   return KpiResponse(context, rcc, document);
}
