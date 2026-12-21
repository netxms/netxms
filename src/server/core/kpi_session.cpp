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
** File: kpi_session.cpp
**
**/

#include "nxcore.h"

#define DEBUG_TAG L"kpi.session"

/**
 * Process KPI request for given facility. Request parameters are taken from JSON document (may be null).
 */
static uint32_t ProcessFacilityKpiRequest(uint16_t code, const Facility& facility, json_t *parameters, uint32_t userId, json_t **document)
{
   int32_t dayFrom, dayTo;
   uint32_t rcc;
   switch(code)
   {
      case CMD_GET_KPI_STATUS:
         return GetKpiStatusDocument(facility, document);
      case CMD_GET_KPI_DAILY_RECORDS:
         rcc = GetKpiDayRange(facility, json_object_get_string_utf8(parameters, "from", nullptr), json_object_get_string_utf8(parameters, "to", nullptr), &dayFrom, &dayTo);
         if (rcc != RCC_SUCCESS)
            return rcc;
         return GetKpiDailyRecordsDocument(facility, dayFrom, dayTo, json_object_get_boolean(parameters, "diagnostics", false), document);
      case CMD_DERIVE_KPI_WINDOW:
         rcc = GetKpiDayRange(facility, json_object_get_string_utf8(parameters, "from", nullptr), json_object_get_string_utf8(parameters, "to", nullptr), &dayFrom, &dayTo);
         if (rcc != RCC_SUCCESS)
            return rcc;
         return DeriveKpiWindowDocument(facility, dayFrom, dayTo, json_object_get_string(parameters, "definitionSet", L""), document);
      case CMD_GET_KPI_GAP_MAP:
         rcc = GetKpiDayRange(facility, json_object_get_string_utf8(parameters, "from", nullptr), json_object_get_string_utf8(parameters, "to", nullptr), &dayFrom, &dayTo);
         if (rcc != RCC_SUCCESS)
            return rcc;
         return GetKpiGapMapDocument(facility, dayFrom, dayTo, userId, document);
      default:
         return RCC_NOT_IMPLEMENTED;
   }
}

/**
 * Process KPI request from client. Request parameters are sent as JSON document in field VID_JSON_DOCUMENT, with the
 * same names as query parameters of WebAPI; facility is given in VID_OBJECT_ID. Every KPI document is sent back as
 * JSON in field VID_JSON_DOCUMENT. Reads need read access to the facility.
 */
void ClientSession::processKpiRequest(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   json_t *document = nullptr;
   uint32_t rcc;
   if (request.getCode() == CMD_GET_KPI_CATALOG)
   {
      document = GetKpiCatalog();
      rcc = RCC_SUCCESS;
   }
   else
   {
      shared_ptr<NetObj> facility = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID), OBJECT_FACILITY);
      if (facility == nullptr)
      {
         rcc = RCC_INVALID_OBJECT_ID;
      }
      else if (!facility->checkAccessRights(m_userId, OBJECT_ACCESS_READ))
      {
         rcc = RCC_ACCESS_DENIED;
      }
      else
      {
         json_t *parameters = request.getFieldAsJson(VID_JSON_DOCUMENT);
         rcc = ProcessFacilityKpiRequest(request.getCode(), static_cast<Facility&>(*facility), parameters, m_userId, &document);
         json_decref(parameters);
         wchar_t codeName[64];
         nxlog_debug_tag(DEBUG_TAG, 6, L"KPI request %s for facility %s [%u] from user %s: RCC %u", NXCPMessageCodeName(request.getCode(), codeName),
            facility->getName(), facility->getId(), m_loginName, rcc);
      }
   }

   response.setField(VID_RCC, rcc);
   if (document != nullptr)
   {
      response.setField(VID_JSON_DOCUMENT, document);
      json_decref(document);
   }
   sendMessage(response);
}
