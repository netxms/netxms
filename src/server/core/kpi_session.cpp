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
 * Process KPI request from client. Every KPI document is sent as JSON in field VID_JSON_DOCUMENT.
 */
void ClientSession::processKpiRequest(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   json_t *document = nullptr;
   uint32_t rcc;
   switch(request.getCode())
   {
      case CMD_GET_KPI_CATALOG:
         document = GetKpiCatalog();
         rcc = RCC_SUCCESS;
         break;
      default:
         rcc = RCC_NOT_IMPLEMENTED;
         break;
   }

   response.setField(VID_RCC, rcc);
   if (document != nullptr)
   {
      response.setField(VID_JSON_DOCUMENT, document);
      json_decref(document);
   }
   sendMessage(response);
}
