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
#include <sstream>

#define DEBUG_TAG L"kpi.session"

/**
 * Check if KPI command changes data (and so needs OBJECT_ACCESS_MANAGE_KPI)
 */
static bool IsKpiMutation(uint16_t code)
{
   switch(code)
   {
      case CMD_SET_KPI_PROFILE_RECORD:
      case CMD_DELETE_KPI_PROFILE_RECORD:
      case CMD_SET_KPI_DECLARATION:
      case CMD_MODIFY_KPI_PROXY:
      case CMD_MODIFY_KPI_MODEL_PARAMETERS:
      case CMD_COMPUTE_KPI_DAYS:
      case CMD_RECOMPUTE_KPI_DAYS:
      case CMD_RESYNC_KPI_DCIS:
      case CMD_ADD_KPI_LEDGER_ENTRY:
      case CMD_SUPERSEDE_KPI_LEDGER_ENTRY:
      case CMD_FREEZE_KPI_SNAPSHOT:
         return true;
      default:
         return false;
   }
}

/**
 * Process KPI request for given facility. Request parameters are taken from JSON document (may be null).
 */
static uint32_t ProcessFacilityKpiRequest(uint16_t code, const shared_ptr<Facility>& facility, json_t *parameters, const GenericClientSession *session,
      json_t **document, char **fileContent, StringBuffer *errorText)
{
   int32_t dayFrom, dayTo;
   uint32_t rcc, id;
   switch(code)
   {
      case CMD_GET_KPI_STATUS:
         return GetKpiStatusDocument(*facility, document);
      case CMD_GET_KPI_DAILY_RECORDS:
         rcc = GetKpiDayRangeFromJson(*facility, parameters, &dayFrom, &dayTo, errorText);
         if (rcc != RCC_SUCCESS)
            return rcc;
         return GetKpiDailyRecordsDocument(*facility, dayFrom, dayTo, json_object_get_boolean(parameters, "diagnostics", false), document);
      case CMD_DERIVE_KPI_WINDOW:
         rcc = GetKpiDayRangeFromJson(*facility, parameters, &dayFrom, &dayTo, errorText);
         if (rcc != RCC_SUCCESS)
            return rcc;
         return DeriveKpiWindowDocument(*facility, dayFrom, dayTo, json_object_get_string(parameters, "definitionSet", L""), document);
      case CMD_GET_KPI_GAP_MAP:
         rcc = GetKpiDayRangeFromJson(*facility, parameters, &dayFrom, &dayTo, errorText);
         if (rcc != RCC_SUCCESS)
            return rcc;
         return GetKpiGapMapDocument(*facility, dayFrom, dayTo, session->getUserId(), document);
      case CMD_GET_KPI_CONFIGURATION:
         return GetKpiConfigurationDocument(*facility, session->getUserId(), document);
      case CMD_SET_KPI_PROFILE_RECORD:
         return SetKpiProfileRecordFromJson(*facility, json_object_get_string(parameters, "slot", L""), parameters, session, errorText);
      case CMD_DELETE_KPI_PROFILE_RECORD:
         return DeleteMeteringProfileRecord(*facility, json_object_get_string(parameters, "slot", L""), session, errorText);
      case CMD_SET_KPI_DECLARATION:
         return SetKpiDeclarationFromJson(*facility, parameters, session, errorText);
      case CMD_MODIFY_KPI_PROXY:
      {
         const char *action = json_object_get_string_utf8(parameters, "action", "");
         uint32_t proxyId = json_object_get_uint32(parameters, "id", 0);
         if (!strcmp(action, "add"))
            rcc = AddKpiProxyFromJson(*facility, parameters, session, &id, errorText);
         else if (!strcmp(action, "supersede"))
            rcc = SupersedeKpiProxyFromJson(*facility, proxyId, parameters, session, &id, errorText);
         else if (!strcmp(action, "end"))
            rcc = EndKpiProxyFromJson(*facility, proxyId, parameters, session, &id, errorText);
         else
         {
            SetKpiErrorText(errorText, L"Invalid action (expected add, supersede, or end)");
            rcc = RCC_INVALID_ARGUMENT;
         }
         if (rcc == RCC_SUCCESS)
            *document = json_pack("{s:I}", "id", static_cast<json_int_t>(id));
         return rcc;
      }
      case CMD_MODIFY_KPI_MODEL_PARAMETERS:
      {
         const char *action = json_object_get_string_utf8(parameters, "action", "");
         if (!strcmp(action, "add"))
            rcc = AddKpiModelParameterSetFromJson(*facility, parameters, session, &id, errorText);
         else if (!strcmp(action, "supersede"))
            rcc = SupersedeKpiModelParameterSetFromJson(*facility, json_object_get_uint32(parameters, "id", 0), parameters, session, &id, errorText);
         else
         {
            SetKpiErrorText(errorText, L"Invalid action (expected add or supersede)");
            rcc = RCC_INVALID_ARGUMENT;
         }
         if (rcc == RCC_SUCCESS)
            *document = json_pack("{s:I}", "id", static_cast<json_int_t>(id));
         return rcc;
      }
      case CMD_COMPUTE_KPI_DAYS:
         rcc = GetKpiComputationRangeFromJson(*facility, parameters, &dayFrom, &dayTo, errorText);
         if (rcc != RCC_SUCCESS)
            return rcc;
         return StartKpiComputation(facility, dayFrom, dayTo, session, document, errorText);
      case CMD_RECOMPUTE_KPI_DAYS:
         rcc = GetKpiComputationRangeFromJson(*facility, parameters, &dayFrom, &dayTo, errorText);
         if (rcc != RCC_SUCCESS)
            return rcc;
         return StartKpiRecomputation(facility, dayFrom, dayTo, json_object_get_string(parameters, "reason", L""), session, document, errorText);
      case CMD_RESYNC_KPI_DCIS:
         return ResyncKpiDcis(*facility);
      case CMD_GET_KPI_LEDGER:
         return GetKpiLedgerDocument(*facility, json_object_get_int32(parameters, "yearFrom", 0), json_object_get_int32(parameters, "yearTo", 0), document);
      case CMD_ADD_KPI_LEDGER_ENTRY:
         rcc = AddKpiLedgerEntryFromJson(*facility, parameters, session, &id, errorText);
         if (rcc == RCC_SUCCESS)
            *document = json_pack("{s:I}", "id", static_cast<json_int_t>(id));
         return rcc;
      case CMD_SUPERSEDE_KPI_LEDGER_ENTRY:
         rcc = SupersedeKpiLedgerEntryFromJson(*facility, json_object_get_uint32(parameters, "id", 0), parameters, session, &id, errorText);
         if (rcc == RCC_SUCCESS)
            *document = json_pack("{s:I}", "id", static_cast<json_int_t>(id));
         return rcc;
      case CMD_GET_KPI_LEDGER_QUALIFICATION:
         return QualifyKpiLedger(*facility, json_object_get_int32(parameters, "year", 0), json_object_get_string(parameters, "definitionSet", L""), document);
      case CMD_GET_KPI_SNAPSHOTS:
         return GetKpiSnapshotsDocument(*facility, document);
      case CMD_GET_KPI_SNAPSHOT:
         return GetKpiSnapshot(*facility, json_object_get_uint32(parameters, "id", 0), document, fileContent);
      case CMD_FREEZE_KPI_SNAPSHOT:
         rcc = FreezeKpiSnapshot(*facility, json_object_get_int32(parameters, "year", 0), json_object_get_string(parameters, "reason", L""), session, &id, errorText);
         if (rcc == RCC_SUCCESS)
            *document = json_pack("{s:I}", "id", static_cast<json_int_t>(id));
         return rcc;
      default:
         return RCC_NOT_IMPLEMENTED;
   }
}

/**
 * Process KPI request from client. Request parameters are sent as JSON document in field VID_JSON_DOCUMENT, with the
 * same names as query parameters and request bodies of WebAPI; facility is given in VID_OBJECT_ID. Every KPI document
 * is sent back as JSON in field VID_JSON_DOCUMENT, reason of rejected request in VID_ERROR_TEXT (content of annual snapshot follows the response as file transfer). Reads need read
 * access to the facility, changes need OBJECT_ACCESS_MANAGE_KPI.
 */
void ClientSession::processKpiRequest(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   json_t *document = nullptr;
   char *fileContent = nullptr;
   StringBuffer errorText;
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
      else if (!facility->checkAccessRights(m_userId, IsKpiMutation(request.getCode()) ? OBJECT_ACCESS_MANAGE_KPI : OBJECT_ACCESS_READ))
      {
         rcc = RCC_ACCESS_DENIED;
      }
      else
      {
         json_t *parameters = request.getFieldAsJson(VID_JSON_DOCUMENT);
         rcc = ProcessFacilityKpiRequest(request.getCode(), static_pointer_cast<Facility>(facility), parameters, this, &document, &fileContent, &errorText);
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
   if (!errorText.isEmpty())
      response.setField(VID_ERROR_TEXT, errorText);
   sendMessage(response);

   // Annual snapshot content is sent as file, exactly as stored
   if (fileContent != nullptr)
   {
      std::istringstream stream{std::string(fileContent)};
      sendFile(stream, request.getId());
      MemFree(fileContent);
   }
}
