/*
** NetXMS - Network Management System
** Copyright (C) 2003-2027 Raden Solutions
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
** File: mobile_devices.cpp
**
**/

#include "webapi.h"

/**
 * Set error response for failed agent token management request and return HTTP status code to be sent to the client
 */
static int TokenManagementError(Context *context, uint32_t rcc)
{
   switch(rcc)
   {
      case RCC_INVALID_OBJECT_ID:
         return 404;
      case RCC_ACCESS_DENIED:
         return 403;
      case RCC_INCOMPATIBLE_OPERATION:
         context->setErrorResponse("Object is not a mobile device");
         return 400;
      default:
         return 500;
   }
}

/**
 * Handler for POST /v1/objects/:object-id/mobile-device-token - issue agent token for mobile device.
 * Token issued before becomes invalid. Clear text value of the token is returned here and nowhere else.
 */
int H_MobileDeviceTokenIssue(Context *context)
{
   uint32_t objectId = context->getPlaceholderValueAsUInt32(L"object-id");
   if (objectId == 0)
      return 400;

   UserAuthenticationToken token;
   time_t issueTime;
   uint32_t rcc = IssueMobileDeviceToken(objectId, context, &token, &issueTime);
   if (rcc != RCC_SUCCESS)
      return TokenManagementError(context, rcc);

   char tokenText[64];
   json_t *output = json_object();
   json_object_set_new(output, "token", json_string(token.toStringA(tokenText)));
   json_object_set_new(output, "issueTime", json_time_string(issueTime));
   context->setResponseData(output);
   json_decref(output);
   return 201;
}

/**
 * Handler for DELETE /v1/objects/:object-id/mobile-device-token - revoke agent token of mobile device
 */
int H_MobileDeviceTokenRevoke(Context *context)
{
   uint32_t objectId = context->getPlaceholderValueAsUInt32(L"object-id");
   if (objectId == 0)
      return 400;

   uint32_t rcc = RevokeMobileDeviceToken(objectId, context);
   return (rcc == RCC_SUCCESS) ? 204 : TokenManagementError(context, rcc);
}
