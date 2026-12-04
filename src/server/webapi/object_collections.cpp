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
** File: object_collections.cpp
**
** Handlers for item-level CRUD on object property collections:
** custom-attributes and responsible-users. Unlike the merge-patch property
** groups (object_properties.cpp), each collection element is addressed by its
** own URL and manipulated independently.
**
**/

#include "object_helpers.h"
#include <nms_users.h>
#include <asset_management.h>

/**
 * Maximum length of a custom attribute name (matches attr_name varchar(127)).
 */
#define MAX_CUSTOM_ATTRIBUTE_NAME_LEN  127

/**
 * Validate custom attribute name taken from URL placeholder. On failure writes
 * an error response to the context and returns false. Allowed: spaces, unicode,
 * dots, dashes, colons. Rejected: empty, longer than 127 chars, containing '/'
 * or any control character (< 0x20), or starting with '$' (reserved for
 * server-side attributes, same as in the NXCP path).
 */
static bool ValidateCustomAttributeName(const wchar_t *name, Context *context)
{
   if ((name == nullptr) || (name[0] == 0))
   {
      context->setErrorResponse("Custom attribute name cannot be empty");
      return false;
   }
   if (name[0] == L'$')
   {
      context->setErrorResponse("Custom attribute names starting with '$' are reserved");
      return false;
   }
   if (wcslen(name) > MAX_CUSTOM_ATTRIBUTE_NAME_LEN)
   {
      context->setErrorResponse("Custom attribute name is too long");
      return false;
   }
   for(const wchar_t *p = name; *p != 0; p++)
   {
      if ((*p == L'/') || (*p < 0x20))
      {
         context->setErrorResponse("Custom attribute name contains invalid characters");
         return false;
      }
   }
   return true;
}

/**
 * Callback for serializing object's custom attributes into a JSON array
 * [ { name, value, flags, sourceObject } ], matching NetObj::toJson. Server-side
 * attributes (names starting with '$') are not exposed.
 */
static EnumerationCallbackResult CustomAttributeToArray(const wchar_t *name, const CustomAttribute *attr, json_t *array)
{
   if (name[0] != L'$')
      json_array_append_new(array, attr->toJson(name));
   return _CONTINUE;
}

/**
 * Handler for GET /v1/objects/:object-id/custom-attributes
 * Returns the object's custom attributes as an array of { name, value, flags, sourceObject },
 * matching the representation embedded in the full object document.
 */
int H_ObjectCustomAttributes(Context *context)
{
   int httpCode = 0;
   shared_ptr<NetObj> object = LoadObjectForModify(context, OBJECT_ACCESS_READ, &httpCode);
   if (object == nullptr)
      return httpCode;

   json_t *output = json_array();
   object->forEachCustomAttribute(CustomAttributeToArray, output);
   context->setResponseData(output);
   json_decref(output);
   return 200;
}

/**
 * Handler for PUT /v1/objects/:object-id/custom-attributes/:name
 * Upserts a single custom attribute. Body: { "value": "...", "inheritable": bool }.
 */
int H_ObjectCustomAttributeUpdate(Context *context)
{
   int httpCode = 0;
   shared_ptr<NetObj> object = LoadObjectForModify(context, OBJECT_ACCESS_MODIFY, &httpCode);
   if (object == nullptr)
      return httpCode;

   const wchar_t *name = context->getPlaceholderValue(L"name");
   if (!ValidateCustomAttributeName(name, context))
      return 400;

   json_t *request = context->getRequestDocument();
   if ((request == nullptr) || !json_is_object(request))
   {
      context->setErrorResponse("Request body must be a JSON object");
      return 400;
   }

   json_t *jsonValue = json_object_get(request, "value");
   bool structured = (jsonValue != nullptr) && (json_is_object(jsonValue) || json_is_array(jsonValue));
   if ((jsonValue != nullptr) && !structured && !json_is_string(jsonValue) && !json_is_null(jsonValue))
   {
      context->setErrorResponse("Custom attribute value must be a string, object, or array");
      return 400;
   }
   json_t *jsonInheritable = json_object_get(request, "inheritable");
   if ((jsonInheritable != nullptr) && !json_is_boolean(jsonInheritable))
   {
      context->setErrorResponse("Field \"inheritable\" must be a boolean");
      return 400;
   }

   bool inheritable = json_object_get_boolean(request, "inheritable", false);

   SharedString oldValue = object->getCustomAttribute(name);
   if (structured)
      object->setCustomAttribute(name, jsonValue, inheritable ? StateChange::SET : StateChange::CLEAR);
   else
      object->setCustomAttribute(name, json_object_get_string(request, "value", L""), inheritable ? StateChange::SET : StateChange::CLEAR);
   SharedString newValue = object->getCustomAttribute(name);

   context->writeAuditLogWithValues(AUDIT_OBJECTS, true, object->getId(), oldValue.cstr(), newValue.cstr(), 'T',
      L"Custom attribute \"%s\" of object %s [%u] changed", name, object->getName(), object->getId());

   json_t *output = json_object();
   json_object_set_new(output, "name", json_string_w(name));
   json_object_set_new(output, "value", structured ? json_incref(jsonValue) : json_string_t(newValue));
   json_object_set_new(output, "inheritable", json_boolean(inheritable));
   context->setResponseData(output);
   json_decref(output);
   return 200;
}

/**
 * Handler for DELETE /v1/objects/:object-id/custom-attributes/:name
 * Removes a single custom attribute. Idempotent (no error if attribute absent).
 */
int H_ObjectCustomAttributeDelete(Context *context)
{
   int httpCode = 0;
   shared_ptr<NetObj> object = LoadObjectForModify(context, OBJECT_ACCESS_MODIFY, &httpCode);
   if (object == nullptr)
      return httpCode;

   const wchar_t *name = context->getPlaceholderValue(L"name");
   if (!ValidateCustomAttributeName(name, context))
      return 400;

   object->deleteCustomAttribute(name);
   context->writeAuditLog(AUDIT_OBJECTS, true, object->getId(),
      L"Custom attribute \"%s\" of object %s [%u] deleted", name, object->getName(), object->getId());
   return 204;
}

/**
 * Load asset object by URL placeholder "object-id" and check the given access
 * rights. Returns the asset on success. On failure returns nullptr and writes the
 * corresponding HTTP status code to *httpCode (400 if the object is not an asset).
 */
static shared_ptr<Asset> LoadAssetForModify(Context *context, uint64_t requiredRights, int *httpCode)
{
   shared_ptr<NetObj> object = LoadObjectForModify(context, requiredRights, httpCode);
   if (object == nullptr)
      return shared_ptr<Asset>();
   if (object->getObjectClass() != OBJECT_ASSET)
   {
      context->setErrorResponse("Object is not an asset");
      *httpCode = 400;
      return shared_ptr<Asset>();
   }
   return static_pointer_cast<Asset>(object);
}

/**
 * Handler for GET /v1/objects/:object-id/asset-properties
 * Returns the asset's properties as a JSON object { name: value }, matching the
 * "properties" element of the full asset document.
 */
int H_ObjectAssetProperties(Context *context)
{
   int httpCode = 0;
   shared_ptr<Asset> asset = LoadAssetForModify(context, OBJECT_ACCESS_READ, &httpCode);
   if (asset == nullptr)
      return httpCode;

   json_t *output = asset->getPropertiesAsJson();
   context->setResponseData(output);
   json_decref(output);
   return 200;
}

/**
 * Handler for PUT /v1/objects/:object-id/asset-properties/:name
 * Upserts a single asset property. Body: { "value": "..." }. The attribute name
 * and value are validated against the asset management schema.
 */
int H_ObjectAssetPropertyUpdate(Context *context)
{
   int httpCode = 0;
   shared_ptr<Asset> asset = LoadAssetForModify(context, OBJECT_ACCESS_MODIFY, &httpCode);
   if (asset == nullptr)
      return httpCode;

   const wchar_t *name = context->getPlaceholderValue(L"name");
   if ((name == nullptr) || (name[0] == 0))
   {
      context->setErrorResponse("Asset property name cannot be empty");
      return 400;
   }

   json_t *request = context->getRequestDocument();
   if ((request == nullptr) || !json_is_object(request))
   {
      context->setErrorResponse("Request body must be a JSON object");
      return 400;
   }

   json_t *jsonValue = json_object_get(request, "value");
   if ((jsonValue == nullptr) || !json_is_string(jsonValue))
   {
      context->setErrorResponse("Asset property value must be a string");
      return 400;
   }

   String value = json_object_get_string(request, "value", L"");

   json_t *oldSnapshot = asset->toJson(OBJECT_JSON_SERVER_SIDE_ATTRIBUTES);
   std::pair<uint32_t, String> result = asset->setProperty(name, value, context->getUserId());
   if (result.first != RCC_SUCCESS)
   {
      json_decref(oldSnapshot);
      context->setErrorResponse(result.second.cstr());
      return (result.first == RCC_UNKNOWN_ATTRIBUTE) ? 404 : 400;
   }

   json_t *newSnapshot = asset->toJson(OBJECT_JSON_SERVER_SIDE_ATTRIBUTES);
   context->writeAuditLogWithValues(AUDIT_OBJECTS, true, asset->getId(), oldSnapshot, newSnapshot,
      L"Asset property \"%s\" of object %s [%u] changed", name, asset->getName(), asset->getId());
   json_decref(oldSnapshot);
   json_decref(newSnapshot);

   json_t *output = json_object();
   json_object_set_new(output, "name", json_string_w(name));
   json_object_set_new(output, "value", json_string_t(value));
   context->setResponseData(output);
   json_decref(output);
   return 200;
}

/**
 * Handler for DELETE /v1/objects/:object-id/asset-properties/:name
 * Removes a single asset property. Returns 404 if the property is not set and
 * 400 if it is mandatory (and therefore cannot be removed).
 */
int H_ObjectAssetPropertyDelete(Context *context)
{
   int httpCode = 0;
   shared_ptr<Asset> asset = LoadAssetForModify(context, OBJECT_ACCESS_MODIFY, &httpCode);
   if (asset == nullptr)
      return httpCode;

   const wchar_t *name = context->getPlaceholderValue(L"name");
   if ((name == nullptr) || (name[0] == 0))
   {
      context->setErrorResponse("Asset property name cannot be empty");
      return 400;
   }

   json_t *oldSnapshot = asset->toJson(OBJECT_JSON_SERVER_SIDE_ATTRIBUTES);
   uint32_t rcc = asset->deleteProperty(name, context->getUserId());
   if (rcc != RCC_SUCCESS)
   {
      json_decref(oldSnapshot);
      if (rcc == RCC_UNKNOWN_ATTRIBUTE)
         return 404;
      context->setErrorResponse("Mandatory asset property cannot be deleted");
      return 400;
   }

   json_t *newSnapshot = asset->toJson(OBJECT_JSON_SERVER_SIDE_ATTRIBUTES);
   context->writeAuditLogWithValues(AUDIT_OBJECTS, true, asset->getId(), oldSnapshot, newSnapshot,
      L"Asset property \"%s\" of object %s [%u] deleted", name, asset->getName(), asset->getId());
   json_decref(oldSnapshot);
   json_decref(newSnapshot);
   return 204;
}

/**
 * Handler for PUT /v1/objects/:object-id/asset-link
 * Links the asset to another object. Body: { "objectId": N, "componentSerial": "...", "updateIdentification": bool }.
 * With componentSerial the asset is linked to that hardware component of the node (the node's own asset link is not
 * affected); otherwise the asset becomes the object's asset, replacing the asset previously linked to it. Requires
 * modify access to the asset, the object, the asset's current link target and the asset currently linked to the object.
 */
int H_ObjectAssetLink(Context *context)
{
   int httpCode = 0;
   shared_ptr<Asset> asset = LoadAssetForModify(context, OBJECT_ACCESS_READ, &httpCode);
   if (asset == nullptr)
      return httpCode;

   json_t *request = context->getRequestDocument();
   if ((request == nullptr) || !json_is_object(request))
   {
      context->setErrorResponse("Request body must be a JSON object");
      return 400;
   }

   uint32_t targetId = json_object_get_uint32(request, "objectId");
   shared_ptr<NetObj> target = (targetId != 0) ? FindObjectById(targetId) : shared_ptr<NetObj>();
   if ((target == nullptr) || target->isUnpublished() || target->isDeleted() || !target->checkAccessRights(context->getUserId(), OBJECT_ACCESS_READ))
   {
      context->setErrorResponse("Invalid object ID");
      return 400;
   }

   json_t *componentSerialJson = json_object_get(request, "componentSerial");
   if ((componentSerialJson != nullptr) && !json_is_string(componentSerialJson) && !json_is_null(componentSerialJson))
   {
      context->setErrorResponse("Component serial number must be a string");
      return 400;
   }
   String componentSerial = json_object_get_string(request, "componentSerial", L"");
   if (componentSerial.length() > 63)
   {
      context->setErrorResponse("Component serial number is too long");
      return 400;
   }

   std::pair<uint32_t, String> result = LinkAssetFromClient(asset.get(), target.get(), componentSerial,
      json_object_get_boolean(request, "updateIdentification", false), context);
   switch(result.first)
   {
      case RCC_SUCCESS:
         break;
      case RCC_ACCESS_DENIED:
         return 403;
      case RCC_INCOMPATIBLE_OPERATION:
         context->setErrorResponse(componentSerial.isEmpty() ? "Asset cannot be linked to object of this class" : "Asset can be linked only to component of a node");
         return 400;
      case RCC_INTERNAL_ERROR:
      case RCC_DB_FAILURE:
         return 500;
      default:
         if (result.second.isEmpty())
            context->setErrorResponse("Asset identification update failed");
         else
            context->setErrorResponse(result.second);
         return 400;
   }

   json_t *output = json_object();
   json_object_set_new(output, "assetId", json_integer(asset->getId()));
   json_object_set_new(output, "linkedObjectId", json_integer(asset->getLinkedObjectId()));
   json_object_set_new(output, "componentSerial", json_string_t(asset->getComponentSerial()));
   context->setResponseData(output);
   json_decref(output);
   return 200;
}

/**
 * Handler for DELETE /v1/objects/:object-id/asset-link
 * Removes the asset's link with the object (or node component) it is linked to. Requires modify access to the asset
 * and to the linked object. Succeeds when the asset is not linked.
 */
int H_ObjectAssetUnlink(Context *context)
{
   int httpCode = 0;
   shared_ptr<Asset> asset = LoadAssetForModify(context, OBJECT_ACCESS_READ, &httpCode);
   if (asset == nullptr)
      return httpCode;

   uint32_t rcc = UnlinkAssetFromClient(asset.get(), context);
   if (rcc == RCC_ACCESS_DENIED)
      return 403;
   if (rcc != RCC_SUCCESS)
      return 500;
   return 204;
}

/**
 * Handler for GET /v1/objects/:object-id/responsible-users
 * Returns array of the object's own responsible users: [ { userId, tag } ].
 * With query parameter effective=true returns the effective list (own entries
 * followed by entries inherited from ancestors), each extended with sourceObjectId.
 */
int H_ObjectResponsibleUsers(Context *context)
{
   int httpCode = 0;
   shared_ptr<NetObj> object = LoadObjectForModify(context, OBJECT_ACCESS_READ, &httpCode);
   if (object == nullptr)
      return httpCode;

   bool effective = context->getQueryParameterAsBoolean("effective", false);
   unique_ptr<StructArray<ResponsibleUser>> users = effective ? object->getAllResponsibleUsers() : object->getResponsibleUsers();
   json_t *output = json_array();
   for(int i = 0; i < users->size(); i++)
   {
      const ResponsibleUser *r = users->get(i);
      json_t *entry = json_object();
      json_object_set_new(entry, "userId", json_integer(r->userId));
      json_object_set_new(entry, "tag", json_string_t(r->tag));
      if (effective)
         json_object_set_new(entry, "sourceObjectId", json_integer(r->sourceObjectId));
      json_array_append_new(output, entry);
   }
   context->setResponseData(output);
   json_decref(output);
   return 200;
}

/**
 * Handler for PUT /v1/objects/:object-id/responsible-users/:user-id
 * Upserts the tag for a single responsible user. Body: { "tag": "..." }.
 * Requires modify access or OBJECT_ACCESS_EDIT_RESP_USERS.
 */
int H_ObjectResponsibleUserUpdate(Context *context)
{
   int httpCode = 0;
   shared_ptr<NetObj> object = LoadObjectForModify(context, OBJECT_ACCESS_MODIFY, OBJECT_ACCESS_EDIT_RESP_USERS, &httpCode);
   if (object == nullptr)
      return httpCode;

   uint32_t userId = context->getPlaceholderValueAsUInt32(L"user-id");
   wchar_t userName[MAX_USER_NAME];
   if ((userId == 0) || (ResolveUserId(userId, userName, false) == nullptr))
   {
      wchar_t message[64];
      _sntprintf(message, 64, L"User or group %u not found", userId);
      context->setErrorResponse(message);
      return 400;
   }

   json_t *request = context->getRequestDocument();
   if ((request != nullptr) && !json_is_object(request))
   {
      context->setErrorResponse("Request body must be a JSON object");
      return 400;
   }

   json_t *jsonTag = (request != nullptr) ? json_object_get(request, "tag") : nullptr;
   if ((jsonTag != nullptr) && !json_is_string(jsonTag) && !json_is_null(jsonTag))
   {
      context->setErrorResponse("Field \"tag\" must be a string");
      return 400;
   }

   String tag = (request != nullptr) ? json_object_get_string(request, "tag", L"") : String(L"");
   if (tag.length() >= MAX_RESPONSIBLE_USER_TAG_LEN)
   {
      context->setErrorResponse("Responsible user tag is too long");
      return 400;
   }

   object->updateResponsibleUser(userId, tag, context);
   context->writeAuditLog(AUDIT_OBJECTS, true, object->getId(),
      L"Responsible user %s [%u] tag set to \"%s\" on object %s [%u]", userName, userId, tag.cstr(), object->getName(), object->getId());

   json_t *output = json_object();
   json_object_set_new(output, "userId", json_integer(userId));
   json_object_set_new(output, "tag", json_string_t(tag));
   context->setResponseData(output);
   json_decref(output);
   return 200;
}

/**
 * Handler for DELETE /v1/objects/:object-id/responsible-users/:user-id
 * Removes a single responsible user. Idempotent (no error if user not responsible).
 * Requires modify access or OBJECT_ACCESS_EDIT_RESP_USERS.
 */
int H_ObjectResponsibleUserDelete(Context *context)
{
   int httpCode = 0;
   shared_ptr<NetObj> object = LoadObjectForModify(context, OBJECT_ACCESS_MODIFY, OBJECT_ACCESS_EDIT_RESP_USERS, &httpCode);
   if (object == nullptr)
      return httpCode;

   uint32_t userId = context->getPlaceholderValueAsUInt32(L"user-id");
   if (userId == 0)
      return 400;

   if (object->deleteResponsibleUser(userId, context))
   {
      context->writeAuditLog(AUDIT_OBJECTS, true, object->getId(),
         L"Responsible user [%u] removed from object %s [%u]", userId, object->getName(), object->getId());
   }
   return 204;
}

/**
 * Parse the request body as a JSON array of object identifiers into the given
 * IntegerArray. On failure writes a 400 error response and returns false.
 */
static bool ParseObjectIdArray(json_t *request, IntegerArray<uint32_t> *out, Context *context)
{
   if (!json_is_array(request))
   {
      context->setErrorResponse("Request body must be a JSON array of object identifiers");
      return false;
   }
   size_t i;
   json_t *element;
   json_array_foreach(request, i, element)
   {
      if (!json_is_integer(element))
      {
         context->setErrorResponse("Object identifier list must contain only integers");
         return false;
      }
      out->add(static_cast<uint32_t>(json_integer_value(element)));
   }
   return true;
}

/**
 * Handler for PUT /v1/objects/:object-id/dashboards
 * Replaces the full list of dashboards/network maps associated with the object.
 * Body is a JSON array of object IDs.
 */
int H_ObjectDashboards(Context *context)
{
   int httpCode = 0;
   shared_ptr<NetObj> object = LoadObjectForModify(context, OBJECT_ACCESS_MODIFY, &httpCode);
   if (object == nullptr)
      return httpCode;

   json_t *request = context->getRequestDocument();
   if (request == nullptr)
   {
      context->setErrorResponse("Request body must be a JSON array");
      return 400;
   }

   IntegerArray<uint32_t> dashboards;
   if (!ParseObjectIdArray(request, &dashboards, context))
      return 400;

   json_t *oldSnapshot = object->toJson(OBJECT_JSON_SERVER_SIDE_ATTRIBUTES);
   object->setDashboards(dashboards);

   json_t *newSnapshot = object->toJson(OBJECT_JSON_SERVER_SIDE_ATTRIBUTES);
   context->writeAuditLogWithValues(AUDIT_OBJECTS, true, object->getId(), oldSnapshot, newSnapshot,
      L"Associated dashboards of object %s [%u] changed", object->getName(), object->getId());
   json_decref(oldSnapshot);
   json_decref(newSnapshot);

   json_t *output = object->toJson();
   AddEffectiveRights(output, *object, context->getUserId());
   context->setResponseData(output);
   json_decref(output);
   return 200;
}

/**
 * Handler for PUT /v1/objects/:object-id/trusted-objects
 * Replaces the full list of trusted object IDs. Body is a JSON array of object
 * IDs. Rejects the object's own ID and references to non-existent objects.
 */
int H_ObjectTrustedObjects(Context *context)
{
   int httpCode = 0;
   shared_ptr<NetObj> object = LoadObjectForModify(context, OBJECT_ACCESS_MODIFY, &httpCode);
   if (object == nullptr)
      return httpCode;

   json_t *request = context->getRequestDocument();
   if (request == nullptr)
   {
      context->setErrorResponse("Request body must be a JSON array");
      return 400;
   }

   IntegerArray<uint32_t> trustedObjects;
   if (!ParseObjectIdArray(request, &trustedObjects, context))
      return 400;

   for(int i = 0; i < trustedObjects.size(); i++)
   {
      uint32_t id = trustedObjects.get(i);
      if (id == object->getId())
      {
         context->setErrorResponse("Cannot trust object itself");
         return 400;
      }
      if (FindObjectById(id) == nullptr)
      {
         wchar_t message[64];
         _sntprintf(message, 64, L"Trusted object %u not found", id);
         context->setErrorResponse(message);
         return 400;
      }
   }

   json_t *oldSnapshot = object->toJson(OBJECT_JSON_SERVER_SIDE_ATTRIBUTES);
   object->setTrustedObjects(trustedObjects);

   json_t *newSnapshot = object->toJson(OBJECT_JSON_SERVER_SIDE_ATTRIBUTES);
   context->writeAuditLogWithValues(AUDIT_OBJECTS, true, object->getId(), oldSnapshot, newSnapshot,
      L"Trusted objects of object %s [%u] changed", object->getName(), object->getId());
   json_decref(oldSnapshot);
   json_decref(newSnapshot);

   json_t *output = object->toJson();
   AddEffectiveRights(output, *object, context->getUserId());
   context->setResponseData(output);
   json_decref(output);
   return 200;
}

/**
 * Maximum length of a URL or its description (matches object_urls varchar(2000)).
 */
#define MAX_OBJECT_URL_LEN  2000

/**
 * Read and validate the { url, description } body for a URL create/update. On
 * failure writes a 400 error response and returns false. "url" is required and
 * non-empty; "description" is optional (absent/null treated as empty string).
 */
static bool ParseUrlBody(Context *context, std::string *url, std::string *description)
{
   json_t *request = context->getRequestDocument();
   if ((request == nullptr) || !json_is_object(request))
   {
      context->setErrorResponse("Request body must be a JSON object");
      return false;
   }

   json_t *jsonUrl = json_object_get(request, "url");
   if (!json_is_string(jsonUrl))
   {
      context->setErrorResponse("Field \"url\" is required and must be a string");
      return false;
   }
   json_t *jsonDescription = json_object_get(request, "description");
   if ((jsonDescription != nullptr) && !json_is_string(jsonDescription) && !json_is_null(jsonDescription))
   {
      context->setErrorResponse("Field \"description\" must be a string");
      return false;
   }

   *url = json_string_value(jsonUrl);
   if (url->empty())
   {
      context->setErrorResponse("Field \"url\" cannot be empty");
      return false;
   }
   if (url->length() > MAX_OBJECT_URL_LEN)
   {
      context->setErrorResponse("Field \"url\" is too long");
      return false;
   }

   *description = json_is_string(jsonDescription) ? std::string(json_string_value(jsonDescription)) : std::string("");
   if (description->length() > MAX_OBJECT_URL_LEN)
   {
      context->setErrorResponse("Field \"description\" is too long");
      return false;
   }
   return true;
}

/**
 * Build the JSON representation of a single URL: { id, url, description }.
 */
static json_t *UrlToJson(uint32_t urlId, const std::string& url, const std::string& description)
{
   json_t *entry = json_object();
   json_object_set_new(entry, "id", json_integer(urlId));
   json_object_set_new(entry, "url", json_string(url.c_str()));
   json_object_set_new(entry, "description", json_string(description.c_str()));
   return entry;
}

/**
 * Handler for GET /v1/objects/:object-id/urls
 * Returns the object's associated URLs as an array of { id, url, description }.
 */
int H_ObjectUrls(Context *context)
{
   int httpCode = 0;
   shared_ptr<NetObj> object = LoadObjectForModify(context, OBJECT_ACCESS_READ, &httpCode);
   if (object == nullptr)
      return httpCode;

   json_t *output = object->getURLsAsJson();
   context->setResponseData(output);
   json_decref(output);
   return 200;
}

/**
 * Handler for POST /v1/objects/:object-id/urls
 * Creates a new associated URL. The server assigns the URL ID.
 */
int H_ObjectUrlCreate(Context *context)
{
   int httpCode = 0;
   shared_ptr<NetObj> object = LoadObjectForModify(context, OBJECT_ACCESS_MODIFY, &httpCode);
   if (object == nullptr)
      return httpCode;

   std::string url, description;
   if (!ParseUrlBody(context, &url, &description))
      return 400;

   uint32_t urlId = object->addURL(url.c_str(), description.c_str());
   context->writeAuditLog(AUDIT_OBJECTS, true, object->getId(),
      L"URL [%u] \"%hs\" added to object %s [%u]", urlId, url.c_str(), object->getName(), object->getId());

   wchar_t location[256];
   _sntprintf(location, 256, L"/v1/objects/%u/urls/%u", object->getId(), urlId);
   context->setResponseHeader(L"Location", location);

   json_t *output = UrlToJson(urlId, url, description);
   context->setResponseData(output);
   json_decref(output);
   return 201;
}

/**
 * Handler for PUT /v1/objects/:object-id/urls/:url-id
 * Updates an existing associated URL.
 */
int H_ObjectUrlUpdate(Context *context)
{
   int httpCode = 0;
   shared_ptr<NetObj> object = LoadObjectForModify(context, OBJECT_ACCESS_MODIFY, &httpCode);
   if (object == nullptr)
      return httpCode;

   uint32_t urlId = context->getPlaceholderValueAsUInt32(L"url-id");
   if (urlId == 0)
      return 400;

   std::string url, description;
   if (!ParseUrlBody(context, &url, &description))
      return 400;

   if (!object->updateURL(urlId, url.c_str(), description.c_str()))
      return 404;

   context->writeAuditLog(AUDIT_OBJECTS, true, object->getId(),
      L"URL [%u] of object %s [%u] changed to \"%hs\"", urlId, object->getName(), object->getId(), url.c_str());

   json_t *output = UrlToJson(urlId, url, description);
   context->setResponseData(output);
   json_decref(output);
   return 200;
}

/**
 * Handler for DELETE /v1/objects/:object-id/urls/:url-id
 * Removes an associated URL.
 */
int H_ObjectUrlDelete(Context *context)
{
   int httpCode = 0;
   shared_ptr<NetObj> object = LoadObjectForModify(context, OBJECT_ACCESS_MODIFY, &httpCode);
   if (object == nullptr)
      return httpCode;

   uint32_t urlId = context->getPlaceholderValueAsUInt32(L"url-id");
   if (urlId == 0)
      return 400;

   if (!object->deleteURL(urlId))
      return 404;

   context->writeAuditLog(AUDIT_OBJECTS, true, object->getId(),
      L"URL [%u] removed from object %s [%u]", urlId, object->getName(), object->getId());
   return 204;
}

/**
 * Map a binding result code returned by ChangeObjectBinding() to an HTTP status
 * code and write the matching error response to the context. Must only be called
 * for failure codes (rcc != RCC_SUCCESS).
 */
static int BindingErrorResponse(Context *context, uint32_t rcc, const NetObj& parent, const NetObj& child, const SharedString& conflictingTemplateName)
{
   wchar_t message[512];
   switch(rcc)
   {
      case RCC_ACCESS_DENIED:
         context->setErrorResponse("Access denied");
         return 403;
      case RCC_INCOMPATIBLE_OPERATION:
         _sntprintf(message, 512, L"Object of class %s cannot be bound as a child of object of class %s",
            child.getObjectClassName(), parent.getObjectClassName());
         context->setErrorResponse(message);
         return 400;
      case RCC_OBJECT_LOOP:
         context->setErrorResponse("Binding would create a loop in the object hierarchy");
         return 409;
      case RCC_OBJECT_HIERARCHY_VIOLATION:
         _sntprintf(message, 512, L"Binding object %s [%u] to %s [%u] violates object hierarchy rules",
            child.getName(), child.getId(), parent.getName(), parent.getId());
         context->setErrorResponse(message);
         return 409;
      case RCC_TEMPLATE_EXCLUSION_CONFLICT:
         _sntprintf(message, 512, L"Template conflicts with already applied template \"%s\" from the same exclusion group",
            conflictingTemplateName.cstr());
         context->setErrorResponse(message);
         return 409;
      case RCC_DCI_COPY_ERRORS:
         context->setErrorResponse("Errors occurred while copying data collection configuration from template");
         return 500;
      case RCC_INVALID_ARGUMENT:
         _sntprintf(message, 512, L"Object %s [%u] is not a direct child of object %s [%u]",
            child.getName(), child.getId(), parent.getName(), parent.getId());
         context->setErrorResponse(message);
         return 400;
      default:
         context->setErrorResponse("Internal error");
         return 500;
   }
}

/**
 * Load the child object addressed by URL placeholder "child-id" and check that
 * the caller has modify access on it. On failure returns nullptr and writes the
 * matching HTTP status code (400 / 403 / 404) to *httpCode.
 */
static shared_ptr<NetObj> LoadChildForBinding(Context *context, int *httpCode)
{
   uint32_t childId = context->getPlaceholderValueAsUInt32(L"child-id");
   if (childId == 0)
   {
      *httpCode = 400;
      return shared_ptr<NetObj>();
   }

   shared_ptr<NetObj> child = FindObjectById(childId);
   if ((child == nullptr) || child->isUnpublished() || child->isDeleted())
   {
      *httpCode = 404;
      return shared_ptr<NetObj>();
   }

   if (!child->checkAccessRights(context->getUserId(), OBJECT_ACCESS_MODIFY))
   {
      context->writeAuditLog(AUDIT_OBJECTS, false, child->getId(),
         L"Access denied on modification of object %s [%u]", child->getName(), child->getId());
      *httpCode = 403;
      return shared_ptr<NetObj>();
   }

   return child;
}

/**
 * Load the parent object addressed by URL placeholder "object-id" and check that
 * the caller has modify access on it. Read access is sufficient for a template,
 * so that an operator allowed to use a shared template but not to edit it can
 * still apply it. On failure returns nullptr and writes the matching HTTP status
 * code (400 / 403 / 404) to *httpCode.
 */
static shared_ptr<NetObj> LoadParentForBinding(Context *context, int *httpCode)
{
   shared_ptr<NetObj> parent = LoadObjectForModify(context, OBJECT_ACCESS_MODIFY, OBJECT_ACCESS_READ, httpCode);
   if (parent == nullptr)
      return parent;

   if (!parent->checkAccessRights(context->getUserId(), OBJECT_ACCESS_MODIFY) && (parent->getObjectClass() != OBJECT_TEMPLATE))
   {
      context->writeAuditLog(AUDIT_OBJECTS, false, parent->getId(),
         L"Access denied on modification of object %s [%u]", parent->getName(), parent->getId());
      *httpCode = 403;
      return shared_ptr<NetObj>();
   }

   return parent;
}

/**
 * Handler for PUT /v1/objects/:object-id/children/:child-id
 * Binds the child object to the object addressed by the URL as its parent. Query
 * parameter "force=true" overrides a template exclusion group conflict. Requires
 * modify access on the child object, and modify access on the parent object
 * (read access is sufficient if the parent is a template).
 */
int H_ObjectBindChild(Context *context)
{
   int httpCode = 0;
   shared_ptr<NetObj> parent = LoadParentForBinding(context, &httpCode);
   if (parent == nullptr)
      return httpCode;

   shared_ptr<NetObj> child = LoadChildForBinding(context, &httpCode);
   if (child == nullptr)
      return httpCode;

   SharedString conflictingTemplateName;
   uint32_t rcc = ChangeObjectBinding(parent, child, true, context->getQueryParameterAsBoolean("force", false), false, context, &conflictingTemplateName);
   if (rcc != RCC_SUCCESS)
      return BindingErrorResponse(context, rcc, *parent, *child, conflictingTemplateName);

   json_t *output = child->toJson(OBJECT_JSON_SENSITIVE_DATA | OBJECT_JSON_RUNTIME_DATA);
   AddEffectiveRights(output, *child, context->getUserId());
   context->setResponseData(output);
   json_decref(output);
   return 200;
}

/**
 * Handler for DELETE /v1/objects/:object-id/children/:child-id
 * Unbinds the child object from the object addressed by the URL. Query parameter
 * "remove-dci=true" removes data collection items created from a template when a
 * template is unbound from a data collection target. Requires modify access on
 * the child object, and modify access on the parent object (read access is
 * sufficient if the parent is a template).
 */
int H_ObjectUnbindChild(Context *context)
{
   int httpCode = 0;
   shared_ptr<NetObj> parent = LoadParentForBinding(context, &httpCode);
   if (parent == nullptr)
      return httpCode;

   shared_ptr<NetObj> child = LoadChildForBinding(context, &httpCode);
   if (child == nullptr)
      return httpCode;

   SharedString conflictingTemplateName;
   uint32_t rcc = ChangeObjectBinding(parent, child, false, false, context->getQueryParameterAsBoolean("remove-dci", false), context, &conflictingTemplateName);
   if (rcc != RCC_SUCCESS)
      return BindingErrorResponse(context, rcc, *parent, *child, conflictingTemplateName);

   return 204;
}

/**
 * Load parent object referenced by given property of request document for object move and check that
 * the caller has modify access on it. On failure returns nullptr and writes the matching HTTP status
 * code (400 / 403) to *httpCode.
 */
static shared_ptr<NetObj> LoadParentForMove(Context *context, json_t *request, const char *property, int *httpCode)
{
   uint32_t id = json_object_get_uint32(request, property);
   shared_ptr<NetObj> parent = (id != 0) ? FindObjectById(id) : shared_ptr<NetObj>();
   if ((parent == nullptr) || parent->isUnpublished() || parent->isDeleted())
   {
      wchar_t message[256];
      nx_swprintf(message, 256, L"Property %hs must contain ID of existing object", property);
      context->setErrorResponse(message);
      *httpCode = 400;
      return shared_ptr<NetObj>();
   }

   if (!parent->checkAccessRights(context->getUserId(), OBJECT_ACCESS_MODIFY))
   {
      context->writeAuditLog(AUDIT_OBJECTS, false, parent->getId(),
         L"Access denied on modification of object %s [%u]", parent->getName(), parent->getId());
      *httpCode = 403;
      return shared_ptr<NetObj>();
   }

   return parent;
}

/**
 * Handler for POST /v1/objects/:object-id/move
 * Moves the object from one parent (property "oldParentId" of request document) to another
 * (property "newParentId") in a single operation. Binding to the new parent is validated as if the
 * old parent was already removed, so the object can be moved where hierarchy rules allow only one
 * parent of a given class (for example a rack between rooms). Requires modify access on the object
 * and on both parents.
 */
int H_ObjectMove(Context *context)
{
   int httpCode = 0;
   shared_ptr<NetObj> object = LoadObjectForModify(context, OBJECT_ACCESS_MODIFY, &httpCode);
   if (object == nullptr)
      return httpCode;

   json_t *request = context->getRequestDocument();
   if (!json_is_object(request))
   {
      context->setErrorResponse("Request body must be a JSON object with properties oldParentId and newParentId");
      return 400;
   }

   shared_ptr<NetObj> oldParent = LoadParentForMove(context, request, "oldParentId", &httpCode);
   if (oldParent == nullptr)
      return httpCode;

   shared_ptr<NetObj> newParent = LoadParentForMove(context, request, "newParentId", &httpCode);
   if (newParent == nullptr)
      return httpCode;

   wchar_t message[512];
   uint32_t rcc = MoveObject(object, oldParent, newParent, context);
   switch(rcc)
   {
      case RCC_SUCCESS:
         break;
      case RCC_INCOMPATIBLE_OPERATION:
         nx_swprintf(message, 512, L"Object of class %s cannot be moved from object of class %s to object of class %s",
            object->getObjectClassName(), oldParent->getObjectClassName(), newParent->getObjectClassName());
         context->setErrorResponse(message);
         return 400;
      case RCC_INVALID_ARGUMENT:
         nx_swprintf(message, 512, L"Object %s [%u] is not a direct child of object %s [%u]",
            object->getName(), object->getId(), oldParent->getName(), oldParent->getId());
         context->setErrorResponse(message);
         return 400;
      case RCC_OBJECT_LOOP:
         context->setErrorResponse("Move would create a loop in the object hierarchy");
         return 409;
      case RCC_OBJECT_HIERARCHY_VIOLATION:
         nx_swprintf(message, 512, L"Moving object %s [%u] to %s [%u] violates object hierarchy rules",
            object->getName(), object->getId(), newParent->getName(), newParent->getId());
         context->setErrorResponse(message);
         return 409;
      case RCC_INVALID_OBJECT_ID:
         context->setErrorResponse("Object or new parent is being deleted");
         return 409;
      default:
         context->setErrorResponse("Internal error");
         return 500;
   }

   json_t *output = object->toJson(OBJECT_JSON_SENSITIVE_DATA | OBJECT_JSON_RUNTIME_DATA);
   AddEffectiveRights(output, *object, context->getUserId());
   context->setResponseData(output);
   json_decref(output);
   return 200;
}
