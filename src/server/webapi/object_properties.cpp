/*
** NetXMS - Network Management System
** Copyright (C) 2026 Raden Solutions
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
** File: object_properties.cpp
**
** Handlers for PATCH /v1/objects/:object-id (common NetObj scalars) and
** related per-property-group sub-resources. JSON merge-patch semantics
** (RFC 7396) are applied by delegating to NetObj::modifyFromJSON.
**
**/

#include "object_helpers.h"

/**
 * Handler for PATCH /v1/objects/:object-id - common NetObj scalars.
 * Accepts a JSON merge-patch body. Returns the full updated object on success.
 * Requires modify access, except that a caller holding OBJECT_ACCESS_EDIT_COMMENTS
 * may patch object comments (mirrors NXCP command CMD_UPDATE_OBJECT_COMMENTS).
 */
int H_ObjectPropertiesUpdate(Context *context)
{
   int httpCode = 0;
   shared_ptr<NetObj> object = LoadObjectForModify(context, OBJECT_ACCESS_MODIFY, OBJECT_ACCESS_EDIT_COMMENTS, &httpCode);
   if (object == nullptr)
      return httpCode;

   if (!object->checkAccessRights(context->getUserId(), OBJECT_ACCESS_MODIFY))
   {
      // Caller was admitted by OBJECT_ACCESS_EDIT_COMMENTS - only comments can be changed
      json_t *request = context->getRequestDocument();
      if ((request == nullptr) || !json_is_object(request))
      {
         context->setErrorResponse("Request body must be a JSON object");
         return 400;
      }

      const char *key;
      json_t *value;
      json_object_foreach(request, key, value)
      {
         if (strcmp(key, "comments"))
         {
            context->writeAuditLog(AUDIT_OBJECTS, false, object->getId(),
               L"Access denied on modification of object %s [%u]", object->getName(), object->getId());
            context->setErrorResponse("Only object comments can be modified with granted access rights");
            return 403;
         }
      }
   }

   return ApplyJsonPatch(context, object.get(), nullptr, L"Modified properties of object %s [%u]");
}

/**
 * Handler for POST /v1/objects/:object-id/change-zone - move node or cluster to another zone.
 * Returns the updated object on success.
 */
int H_ObjectChangeZone(Context *context)
{
   int httpCode = 0;
   shared_ptr<NetObj> object = LoadObjectForModify(context, OBJECT_ACCESS_MODIFY, &httpCode);
   if (object == nullptr)
      return httpCode;

   json_t *request = context->getRequestDocument();
   json_t *zoneValue = json_is_object(request) ? json_object_get(request, "zoneUIN") : nullptr;
   if (!json_is_integer(zoneValue))
   {
      context->setErrorResponse("Request body must contain integer property zoneUIN");
      return 400;
   }

   int32_t oldZoneUIN = object->getZoneUIN();
   int32_t zoneUIN = static_cast<int32_t>(json_integer_value(zoneValue));
   uint32_t rcc = ChangeObjectZone(object, zoneUIN);
   switch(rcc)
   {
      case RCC_SUCCESS:
         break;
      case RCC_INCOMPATIBLE_OPERATION:
         context->setErrorResponse("Zone can only be changed for nodes and clusters");
         return 400;
      case RCC_INVALID_ZONE_ID:
         context->setErrorResponse("Zone with given UIN does not exist");
         return 400;
      case RCC_ZONE_CHANGE_FORBIDDEN:
         context->setErrorResponse("Zone of a cluster member can only be changed together with its cluster");
         return 409;
      case RCC_ADDRESS_IN_USE:
         context->setErrorResponse("IP address is already in use in the target zone");
         return 409;
      default:
         context->setErrorResponse("Zone change failed");
         return 500;
   }

   if (oldZoneUIN != zoneUIN)
      context->writeAuditLog(AUDIT_OBJECTS, true, object->getId(), L"Object %s moved from zone %d to zone %d", object->getName(), oldZoneUIN, zoneUIN);

   json_t *output = object->toJson();
   AddEffectiveRights(output, *object, context->getUserId());
   context->setResponseData(output);
   json_decref(output);
   return 200;
}

/**
 * Handler for PATCH /v1/objects/:object-id/location - geo location + postal address.
 */
int H_ObjectLocationUpdate(Context *context)
{
   int httpCode = 0;
   shared_ptr<NetObj> object = LoadObjectForModify(context, OBJECT_ACCESS_MODIFY, &httpCode);
   if (object == nullptr)
      return httpCode;
   return ApplyJsonPatch(context, object.get(), "location", L"Modified location of object %s [%u]");
}

/**
 * Handler for PATCH /v1/objects/:object-id/physical-placement - rack or chassis placement.
 * Requires modify access on the placed object only, matching the NXCP path (placing a device
 * into a rack does not require modify access on the rack).
 */
int H_ObjectPhysicalPlacementUpdate(Context *context)
{
   int httpCode = 0;
   shared_ptr<NetObj> object = LoadObjectForModify(context, OBJECT_ACCESS_MODIFY, &httpCode);
   if (object == nullptr)
      return httpCode;

   if ((object->getObjectClass() != OBJECT_NODE) && (object->getObjectClass() != OBJECT_CHASSIS))
   {
      wchar_t message[256];
      nx_swprintf(message, 256, L"Property group physicalPlacement does not apply to object class %s", object->getObjectClassName());
      context->setErrorResponse(message);
      return 400;
   }

   return ApplyJsonPatch(context, object.get(), "physicalPlacement", L"Modified physical placement of object %s [%u]");
}

/**
 * Handler for PATCH /v1/objects/:object-id/status-calculation -
 * status calculation/propagation algorithms and thresholds.
 */
int H_ObjectStatusCalculationUpdate(Context *context)
{
   int httpCode = 0;
   shared_ptr<NetObj> object = LoadObjectForModify(context, OBJECT_ACCESS_MODIFY, &httpCode);
   if (object == nullptr)
      return httpCode;
   return ApplyJsonPatch(context, object.get(), "statusCalculation", L"Modified status calculation of object %s [%u]");
}

/**
 * Handler for GET /v1/objects/:object-id/access-rights - object's access control
 * list and inherited-rights flag. Requires read access on the object (the same
 * ACL is already exposed by the full object representation).
 */
int H_ObjectAccessRights(Context *context)
{
   int httpCode = 0;
   shared_ptr<NetObj> object = LoadObjectForModify(context, OBJECT_ACCESS_READ, &httpCode);
   if (object == nullptr)
      return httpCode;

   json_t *output = object->accessListToJson();
   context->setResponseData(output);
   json_decref(output);
   return 200;
}

/**
 * Handler for PUT /v1/objects/:object-id/access-rights - full replacement of the
 * object's access control list plus the inherited-rights flag. Requires both
 * modify and access-control rights (mirrors the NXCP object-modification path).
 */
int H_ObjectAccessRightsUpdate(Context *context)
{
   int httpCode = 0;
   shared_ptr<NetObj> object = LoadObjectForModify(context, OBJECT_ACCESS_MODIFY | OBJECT_ACCESS_ACL, &httpCode);
   if (object == nullptr)
      return httpCode;

   json_t *request = context->getRequestDocument();
   if ((request == nullptr) || !json_is_object(request))
   {
      context->setErrorResponse("Request body must be a JSON object");
      return 400;
   }

   json_t *oldSnapshot = object->accessListToJson();
   uint32_t rcc = object->updateAccessListFromJson(request);
   if (rcc != RCC_SUCCESS)
   {
      json_decref(oldSnapshot);
      context->setErrorResponse("Invalid access list in request");
      return 400;
   }

   json_t *newSnapshot = object->accessListToJson();
   context->writeAuditLogWithValues(AUDIT_OBJECTS, true, object->getId(), oldSnapshot, newSnapshot,
      L"Modified access rights of object %s [%u]", object->getName(), object->getId());
   json_decref(oldSnapshot);

   context->setResponseData(newSnapshot);
   json_decref(newSnapshot);
   return 200;
}
