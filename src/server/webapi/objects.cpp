/*
** NetXMS - Network Management System
** Copyright (C) 2023-2026 Raden Solutions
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
** File: objects.cpp
**
**/

#include "webapi.h"
#include <nxcore_schedule.h>
#include <unordered_set>

/**
 * Create object summary JSON document
 */
json_t *CreateObjectSummary(const NetObj& object)
{
   json_t *jsonObject = json_object();
   json_object_set_new(jsonObject, "id", json_integer(object.getId()));
   json_object_set_new(jsonObject, "guid", object.getGuid().toJson());
   json_object_set_new(jsonObject, "class", json_string(object.getObjectClassNameA()));
   json_object_set_new(jsonObject, "name", json_string_t(object.getName()));
   json_object_set_new(jsonObject, "alias", json_string_t(object.getAlias()));
   json_object_set_new(jsonObject, "category", json_integer(object.getCategoryId()));
   json_object_set_new(jsonObject, "timestamp", json_time_string(object.getTimeStamp()));
   json_object_set_new(jsonObject, "status", json_integer(object.getStatus()));
   InetAddress a = object.getPrimaryIpAddress();
   json_object_set_new(jsonObject, "ipAddress", a.isValid() ? a.toJson() : json_null());
   json_object_set_new(jsonObject, "isInMaintenanceMode", json_boolean(object.isInMaintenanceMode()));
   json_object_set_new(jsonObject, "isMaintenanceApplicable", json_boolean(object.isMaintenanceApplicable()));
   json_object_set_new(jsonObject, "isMaintenanceScheduled", json_boolean(object.isMaintenanceScheduled()));
   json_object_set_new(jsonObject, "isDecommissioned",
      json_boolean((object.getObjectClass() == OBJECT_NODE) && static_cast<const Node&>(object).isDecommissioned()));
   return jsonObject;
}

/**
 * Object access rights as reported in JSON documents
 */
static struct
{
   uint64_t bit;
   const char *name;
} s_accessRights[] =
{
   { OBJECT_ACCESS_READ, "read" },
   { OBJECT_ACCESS_MODIFY, "modify" },
   { OBJECT_ACCESS_CREATE, "createChildObjects" },
   { OBJECT_ACCESS_DELETE, "delete" },
   { OBJECT_ACCESS_READ_ALARMS, "viewAlarms" },
   { OBJECT_ACCESS_ACL, "accessControl" },
   { OBJECT_ACCESS_UPDATE_ALARMS, "updateAlarms" },
   { OBJECT_ACCESS_SEND_EVENTS, "sendEvents" },
   { OBJECT_ACCESS_CONTROL, "control" },
   { OBJECT_ACCESS_TERM_ALARMS, "terminateAlarms" },
   { OBJECT_ACCESS_PUSH_DATA, "pushData" },
   { OBJECT_ACCESS_CREATE_ISSUE, "createHelpdeskTicket" },
   { OBJECT_ACCESS_DOWNLOAD, "downloadFiles" },
   { OBJECT_ACCESS_UPLOAD, "uploadFiles" },
   { OBJECT_ACCESS_MANAGE_FILES, "manageFiles" },
   { OBJECT_ACCESS_MAINTENANCE, "controlMaintenanceMode" },
   { OBJECT_ACCESS_READ_AGENT, "readAgentData" },
   { OBJECT_ACCESS_READ_SNMP, "readSnmpData" },
   { OBJECT_ACCESS_SCREENSHOT, "takeScreenshot" },
   { OBJECT_ACCESS_WRITE_MJOURNAL, "editMaintenanceJournal" },
   { OBJECT_ACCESS_CONFIGURE_AGENT, "configureAgent" },
   { OBJECT_ACCESS_EDIT_COMMENTS, "editComments" },
   { OBJECT_ACCESS_EDIT_RESP_USERS, "manageResponsibleUsers" },
   { OBJECT_ACCESS_DELEGATED_READ, "delegatedRead" },
   { OBJECT_ACCESS_MANAGE_POLICIES, "managePolicies" },
   { OBJECT_ACCESS_MANAGE_INCIDENTS, "manageIncidents" },
   { OBJECT_ACCESS_READ_CREDENTIALS, "readCredentials" },
   { OBJECT_ACCESS_QUERY_WEBSVC, "queryWebService" },
   { OBJECT_ACCESS_UPLOAD_DEVICE_CONFIG, "uploadDeviceConfig" },
   { OBJECT_ACCESS_READ_DEVICE_CONFIG, "readDeviceConfig" },
   { OBJECT_ACCESS_READ_DC_CONFIG, "readDataCollectionConfig" },
   { OBJECT_ACCESS_EXECUTE_SCRIPT, "executeScript" },
   { 0, nullptr }
};

/**
 * Add already evaluated effective access rights to object's JSON document.
 * Each right is reported as separate boolean attribute.
 */
void AddEffectiveRights(json_t *json, uint64_t rights)
{
   json_t *effectiveRights = json_object();
   for(int i = 0; s_accessRights[i].name != nullptr; i++)
      json_object_set_new(effectiveRights, s_accessRights[i].name, json_boolean((rights & s_accessRights[i].bit) != 0));
   json_object_set_new(json, "effectiveRights", effectiveRights);
}

/**
 * Add effective access rights of given user on given object to object's JSON document.
 * Each right is reported as separate boolean attribute.
 */
void AddEffectiveRights(json_t *json, const NetObj& object, uint32_t userId)
{
   AddEffectiveRights(json, object.getUserRights(userId));
}

/**
 * Create object summary JSON document for user with read access to the object. Adds effective
 * access rights of that user and ID of linked asset, which is not part of the summary given
 * to users without read access (partial objects, source objects of alarms).
 */
json_t *CreateObjectSummary(const NetObj& object, uint32_t userId)
{
   json_t *jsonObject = CreateObjectSummary(object);
   json_object_set_new(jsonObject, "assetId", json_integer(object.getAssetId()));
   AddEffectiveRights(jsonObject, object, userId);
   return jsonObject;
}

/**
 * Handler for /v1/objects/search
 */
int H_ObjectSearch(Context *context)
{
   json_t *request = context->getRequestDocument();
   if (request == nullptr)
   {
      nxlog_debug_tag(DEBUG_TAG_WEBAPI, 6, _T("H_ObjectSearch: empty request"));
      return 400;
   }

   uint32_t parentId = json_object_get_uint32(request, "parent");
   int32_t zoneUIN = json_object_get_int32(request, "zoneUIN");

   wchar_t name[256];
   utf8_to_wchar(json_object_get_string_utf8(request, "name", ""), -1, name, 256);

   InetAddress ipAddressFilter;
   const char *ipAddressText = json_object_get_string_utf8(request, "ipAddress", nullptr);
   if (ipAddressText != nullptr)
   {
      ipAddressFilter = InetAddress::parse(ipAddressText);
      if (!ipAddressFilter.isValid())
      {
         context->setErrorResponse("Invalid IP address");
         return 400;
      }
   }

   std::unordered_set<int> classFilter;
   json_t *classes = json_object_get(request, "class");
   if (json_is_array(classes))
   {
      size_t i;
      json_t *c;
      json_array_foreach(classes, i, c)
      {
         int n = NetObj::getObjectClassByNameA(json_string_value(c));
         if (n == OBJECT_GENERIC)
         {
            context->setErrorResponse("Invalid object class");
            return 400;
         }
         classFilter.insert(n);
      }
   }

   if ((parentId == 0) && (zoneUIN == 0) && (name[0] == 0) && classFilter.empty() && !ipAddressFilter.isValid())
   {
      context->setErrorResponse("At least one search criteria should be set");
      return 400;
   }

   unique_ptr<SharedObjectArray<NetObj>> objects = g_idxObjectById.getObjects(
      [context, parentId, zoneUIN, name, &classFilter, ipAddressFilter] (NetObj *object) -> bool
      {
         if (object->isUnpublished() || object->isDeleted() || !object->checkAccessRights(context->getUserId(), OBJECT_ACCESS_READ))
            return false;
         if ((zoneUIN != 0) && (object->getZoneUIN() != zoneUIN))
            return false;
         if (!classFilter.empty() && (classFilter.count(object->getObjectClass()) == 0))
            return false;
         if ((name[0] != 0) && (_tcsistr(object->getName(), name) == nullptr) && (_tcsistr(object->getAlias(), name) == nullptr))
            return false;
         if (ipAddressFilter.isValid() && !object->getPrimaryIpAddress().equals(ipAddressFilter))
            return false;
         return (parentId != 0) ? object->isParent(parentId) : true;
      });

   json_t *output = json_array();
   for(int i = 0; i < objects->size(); i++)
   {
      json_array_append_new(output, CreateObjectSummary(*objects->get(i), context->getUserId()));
   }

   context->setResponseData(output);
   json_decref(output);
   return 200;
}

/**
 * Handler for /v1/objects/query
 */
int H_ObjectQuery(Context *context)
{
   json_t *request = context->getRequestDocument();
   if (request == nullptr)
   {
      nxlog_debug_tag(DEBUG_TAG_WEBAPI, 6, _T("H_ObjectQuery: empty request"));
      return 400;
   }

   wchar_t *query = json_object_get_string_w(request, "query", nullptr);
   if (query == nullptr)
   {
      context->setErrorResponse("Query not provided");
      return 400;
   }

   StringList fields(json_object_get(request, "fields"));
   StringList orderBy(json_object_get(request, "orderBy"));
   StringMap inputFields(json_object_get(request, "inputFields"));

   wchar_t errorMessage[1024];
   unique_ptr<ObjectArray<ObjectQueryResult>> objects = QueryObjects(query, json_object_get_uint32(request, "rootObjectId", 0),
      context->getUserId(), errorMessage, 1024, nullptr, json_object_get_boolean(request, "readAllFields"), &fields, &orderBy, &inputFields, 0, json_object_get_int32(request, "limit"));
   MemFree(query);

   if (objects == nullptr)
   {
      nxlog_debug_tag(DEBUG_TAG_WEBAPI, 6, _T("H_ObjectQuery: query failed (%s)"), errorMessage);
      context->setErrorResponse(errorMessage);
      return 400;
   }

   json_t *output = json_array();
   for(int i = 0; i < objects->size(); i++)
   {
      ObjectQueryResult *r = objects->get(i);
      json_t *e = json_object();
      json_object_set_new(e, "object", CreateObjectSummary(*r->object, context->getUserId()));
      json_object_set_new(e, "fields", r->values->toJson());
      json_array_append_new(output, e);
   }

   context->setResponseData(output);
   json_decref(output);
   return 200;
}

/**
 * Handler for /v1/objects
 */
int H_Objects(Context *context)
{
   uint32_t parentId = context->getQueryParameterAsUInt32("parent");

   TCHAR filter[256];
   utf8_to_tchar(CHECK_NULL_EX_A(context->getQueryParameter("filter")), -1, filter, 256);

   unique_ptr<SharedObjectArray<NetObj>> objects = g_idxObjectById.getObjects(
      [context, parentId, filter] (NetObj *object) -> bool
      {
         if (object->isUnpublished() || object->isDeleted() || !object->checkAccessRights(context->getUserId(), OBJECT_ACCESS_READ))
            return false;
         if ((filter[0] != 0) && (_tcsistr(object->getName(), filter) == nullptr) && (_tcsistr(object->getAlias(), filter) == nullptr))
            return false;
         return (parentId != 0) ? object->isDirectParent(parentId) : !object->hasAccessibleParents(context->getUserId());
      });

   json_t *output = json_array();
   for(int i = 0; i < objects->size(); i++)
   {
      json_array_append_new(output, CreateObjectSummary(*objects->get(i), context->getUserId()));
   }

   context->setResponseData(output);
   json_decref(output);
   return 200;
}

/**
 * Handler for POST /v1/objects
 */
int H_ObjectCreate(Context *context)
{
   json_t *request = context->getRequestDocument();
   if ((request == nullptr) || !json_is_object(request))
   {
      context->setErrorResponse("Request body must be a JSON object");
      return 400;
   }

   shared_ptr<NetObj> object;
   json_t *conflictList = nullptr;
   uint32_t rcc = CreateObjectFromJSON(request, context, &object, &conflictList);
   if (rcc != RCC_SUCCESS)
   {
      int httpCode;
      switch(rcc)
      {
         case RCC_ACCESS_DENIED:
         case RCC_LICENSE_VIOLATION:
            httpCode = 403;
            break;
         case RCC_INVALID_OBJECT_ID:
            httpCode = 404;
            break;
         case RCC_SUBNET_OVERLAP:
         case RCC_IP_ADDRESS_CONFLICT:
         case RCC_ZONE_ID_ALREADY_IN_USE:
            httpCode = 409;
            break;
         case RCC_OBJECT_CREATION_FAILED:
            httpCode = 500;
            break;
         default:
            httpCode = 400;
            break;
      }
      nxlog_debug_tag(DEBUG_TAG_WEBAPI, 6, L"H_ObjectCreate: object creation failed with RCC %u", rcc);
      if (conflictList != nullptr)
      {
         json_t *response = json_object();
         json_object_set_new(response, "error", json_string("Object creation failed due to conflict"));
         json_object_set_new(response, "conflictingObjects", conflictList);  // ownership transferred
         context->setResponseData(response);
         json_decref(response);
      }
      else
      {
         context->setErrorResponse("Object creation failed");
      }
      return httpCode;
   }

   wchar_t location[256];
   nx_swprintf(location, 256, L"/v1/objects/%u", object->getId());
   context->setResponseHeader(L"Location", location);

   json_t *output = object->toJson(OBJECT_JSON_SENSITIVE_DATA | OBJECT_JSON_RUNTIME_DATA);
   AddEffectiveRights(output, *object, context->getUserId());
   context->setResponseData(output);
   json_decref(output);
   return 201;
}

/**
 * Worker for asynchronous object deletion
 */
static void DeleteObjectWorker(const shared_ptr<NetObj>& object)
{
   object->deleteObject();
}

/**
 * Handler for DELETE /v1/objects/:object-id
 *
 * Object and its children are deleted on a worker thread, so 204 means that deletion request
 * is accepted. Requests are serialized to prevent interleaved deletion of related objects.
 */
int H_ObjectDelete(Context *context)
{
   uint32_t objectId = context->getPlaceholderValueAsUInt32(L"object-id");
   if (objectId == 0)
      return 400;

   shared_ptr<NetObj> object = FindObjectById(objectId);
   if ((object == nullptr) || object->isDeleted())
      return 404;

   if (!object->checkAccessRights(context->getUserId(), OBJECT_ACCESS_DELETE))
   {
      context->writeAuditLog(AUDIT_OBJECTS, false, objectId, L"Access denied on delete object %s", object->getName());
      return 403;
   }

   switch(ValidateObjectDeletion(*object))
   {
      case RCC_SUCCESS:
         break;
      case RCC_ACCESS_DENIED:
         context->writeAuditLog(AUDIT_OBJECTS, false, objectId, L"Access denied on delete object %s", object->getName());
         context->setErrorResponse("Built-in objects cannot be deleted");
         return 403;
      case RCC_ZONE_NOT_EMPTY:
         context->setErrorResponse("Zone is not empty");
         return 409;
      case RCC_ZONE_IN_USE:
         context->setErrorResponse("Zone is referenced by wireless domain, traffic observer, or observation point");
         return 409;
      case RCC_ASSET_IS_LINKED:
         context->setErrorResponse("Asset is linked to an object");
         return 409;
      default:
         return 409;
   }

   // For templates and clusters, set the DCI removal option before deletion
   bool removeDCI = context->getQueryParameterAsBoolean("removeDCI", true);
   if (object->getObjectClass() == OBJECT_TEMPLATE)
      static_cast<Template&>(*object).setRemoveDCIOnDelete(removeDCI);
   else if (object->getObjectClass() == OBJECT_CLUSTER)
      static_cast<Cluster&>(*object).setRemoveDCIOnDelete(removeDCI);

   context->writeAuditLog(AUDIT_OBJECTS, true, objectId, L"Object %s deleted", object->getName());
   ThreadPoolExecuteSerialized(g_clientThreadPool, L"DeleteObject", DeleteObjectWorker, object);
   return 204;
}

/**
 * Handler for /v1/objects/:object-id
 */
int H_ObjectDetails(Context *context)
{
   uint32_t objectId = context->getPlaceholderValueAsUInt32(_T("object-id"));
   if (objectId == 0)
      return 400;

   shared_ptr<NetObj> object = FindObjectById(objectId);
   if ((object == nullptr) || object->isUnpublished() || object->isDeleted())
      return 404;

   if (!object->checkAccessRights(context->getUserId(), OBJECT_ACCESS_READ))
      return 403;

   uint32_t userId = context->getUserId();
   bool includeSensitiveData = object->checkAccessRights(userId, OBJECT_ACCESS_MODIFY) || object->checkAccessRights(userId, OBJECT_ACCESS_READ_CREDENTIALS);
   json_t *output = object->toJson(OBJECT_JSON_RUNTIME_DATA | (includeSensitiveData ? OBJECT_JSON_SENSITIVE_DATA : 0));
   AddEffectiveRights(output, *object, userId);
   context->setResponseData(output);
   json_decref(output);
   return 200;
}

/**
 * Maximum number of object IDs accepted by POST /v1/objects/details
 */
#define MAX_BULK_OBJECT_IDS   500

/**
 * Create reduced object document for an object the user can see only through delegated
 * read (via a network map or dashboard). Serves the same purpose as the partial object
 * sent by NetObj::fillMessage(..., false) on NXCP.
 */
static json_t *CreatePartialObjectDocument(const NetObj& object, uint64_t rights)
{
   json_t *json = CreateObjectSummary(object);
   AddEffectiveRights(json, rights);

   // On NXCP only nodes report primary IP address in a partial object (Node::fillMessageLockedEssential).
   // For access points, interfaces and subnets the address is part of the full object only.
   if (object.getObjectClass() != OBJECT_NODE)
      json_object_set_new(json, "ipAddress", json_null());

   json_object_set_new(json, "nameOnMap", json_string_t(object.getNameOnMap().cstr()));
   json_object_set_new(json, "comments", json_string_t(object.getComments().cstr()));
   json_object_set_new(json, "mapImage", object.getMapImage().toJson());
   json_object_set_new(json, "drilldownObjectId", json_integer(object.getDrillDownObjectId()));
   json_object_set_new(json, "partial", json_true());
   return json;
}

/**
 * Handler for POST /v1/objects/details - get multiple objects in one request
 */
int H_ObjectDetailsBulk(Context *context)
{
   json_t *request = context->getRequestDocument();
   if (request == nullptr)
   {
      nxlog_debug_tag(DEBUG_TAG_WEBAPI, 6, L"H_ObjectDetailsBulk: empty request");
      return 400;
   }

   json_t *idList = json_object_get(request, "ids");
   if (!json_is_array(idList))
   {
      context->setErrorResponse("Missing or invalid \"ids\" array");
      return 400;
   }
   if (json_array_size(idList) > MAX_BULK_OBJECT_IDS)
   {
      char errorMessage[64];
      snprintf(errorMessage, sizeof(errorMessage), "Too many object IDs (maximum is %d)", MAX_BULK_OBJECT_IDS);
      context->setErrorResponse(errorMessage);
      return 400;
   }

   IntegerArray<uint32_t> ids(static_cast<int>(json_array_size(idList)));
   std::unordered_set<uint32_t> seen;
   size_t index;
   json_t *element;
   json_array_foreach(idList, index, element)
   {
      json_int_t value = json_is_integer(element) ? json_integer_value(element) : 0;
      if ((value <= 0) || (value > static_cast<json_int_t>(UINT32_MAX)))
      {
         context->setErrorResponse("Object IDs must be positive integers");
         return 400;
      }
      if (seen.insert(static_cast<uint32_t>(value)).second)
         ids.add(static_cast<uint32_t>(value));
   }

   time_t since = 0;
   json_t *sinceValue = json_object_get(request, "since");
   if ((sinceValue != nullptr) && !json_is_null(sinceValue))
   {
      json_int_t t;
      if (json_is_integer(sinceValue))
         t = json_integer_value(sinceValue);
      else if (json_is_string(sinceValue))
         t = ParseTimestamp(json_string_value(sinceValue), -1);
      else
         t = -1;

      // Timestamps are stored in database as 32 bit values
      if ((t < 0) || (t > 0x7FFFFFFF))
      {
         context->setErrorResponse("Invalid \"since\" timestamp");
         return 400;
      }
      since = static_cast<time_t>(t);
   }

   uint32_t userId = context->getUserId();

   shared_ptr<NetObj> delegate;
   uint32_t delegateId = 0;
   json_t *delegateValue = json_object_get(request, "delegate");
   if ((delegateValue != nullptr) && !json_is_null(delegateValue))
   {
      json_int_t id = json_is_integer(delegateValue) ? json_integer_value(delegateValue) : -1;
      if ((id < 0) || (id > static_cast<json_int_t>(UINT32_MAX)))
      {
         context->setErrorResponse("Delegate object ID must be a positive integer");
         return 400;
      }
      delegateId = static_cast<uint32_t>(id);
   }
   if (delegateId != 0)
   {
      delegate = FindObjectById(delegateId);
      if (delegate == nullptr)
      {
         context->setErrorResponse("Delegate object not found");
         return 404;
      }
      if (!delegate->isDelegate())
      {
         context->setErrorResponse("Delegate object must be a network map or dashboard");
         return 400;
      }
      if (!delegate->checkAccessRights(userId, OBJECT_ACCESS_READ))
      {
         context->writeAuditLog(AUDIT_OBJECTS, false, delegateId, L"Access denied on reading map related objects");
         return 403;
      }
   }

   time_t now = time(nullptr);
   json_t *objects = json_array();
   json_t *notFound = json_array();
   json_t *denied = json_array();
   for(int i = 0; i < ids.size(); i++)
   {
      uint32_t id = ids.get(i);
      shared_ptr<NetObj> object = FindObjectById(id);
      if ((object == nullptr) || object->isUnpublished() || object->isDeleted())
      {
         json_array_append_new(notFound, json_integer(id));
         continue;
      }

      uint64_t rights = object->getUserRights(userId);
      if ((rights & OBJECT_ACCESS_READ) != 0)
      {
         if (object->getTimeStamp() < since)
            continue;
         bool includeSensitiveData = (rights & (OBJECT_ACCESS_MODIFY | OBJECT_ACCESS_READ_CREDENTIALS)) != 0;
         json_t *json = object->toJson(OBJECT_JSON_RUNTIME_DATA | (includeSensitiveData ? OBJECT_JSON_SENSITIVE_DATA : 0));
         AddEffectiveRights(json, rights);
         json_array_append_new(objects, json);
      }
      else if ((delegate != nullptr) && ((rights & OBJECT_ACCESS_DELEGATED_READ) != 0) && delegate->getAsDelegate()->containsObject(object))
      {
         if (object->getTimeStamp() < since)
            continue;
         json_array_append_new(objects, CreatePartialObjectDocument(*object, rights));
      }
      else
      {
         json_array_append_new(denied, json_integer(id));
      }
   }

   json_t *output = json_object();
   json_object_set_new(output, "objects", objects);
   json_object_set_new(output, "notFound", notFound);
   json_object_set_new(output, "denied", denied);
   json_object_set_new(output, "timestamp", json_time_string(now));
   context->setResponseData(output);
   json_decref(output);
   return 200;
}

/**
 * Handler for /v1/objects/:object-id/status-explanation
 */
int H_ObjectStatusExplanation(Context *context)
{
   uint32_t objectId = context->getPlaceholderValueAsUInt32(_T("object-id"));
   if (objectId == 0)
      return 400;

   shared_ptr<NetObj> object = FindObjectById(objectId);
   if (object == nullptr)
      return 404;

   if (!object->checkAccessRights(context->getUserId(), OBJECT_ACCESS_READ))
      return 403;

   json_t *output = object->buildStatusExplanation();
   context->setResponseData(output);
   json_decref(output);
   return 200;
}

/**
 * Check if an object has any descendants matching the class filter
 */
static bool HasDescendantsMatchingClassFilter(const shared_ptr<NetObj>& object, uint32_t userId, const std::unordered_set<int> &classFilter, std::unordered_set<uint32_t> &visited, int maxDepth, int currentDepth)
{
   uint32_t objectId = object->getId();

   // Prevent infinite recursion and respect maximum depth
   if (visited.count(objectId) > 0 || currentDepth >= maxDepth)
      return false;

   visited.insert(objectId);

   unique_ptr<SharedObjectArray<NetObj>> children = object->getChildren();
   bool hasMatchingDescendants = false;
   for(int i = 0; i < children->size() && !hasMatchingDescendants; i++)
   {
      NetObj *child = children->get(i);

      if (child->isUnpublished() || child->isDeleted() || !child->checkAccessRights(userId, OBJECT_ACCESS_READ))
         continue;

      // Check if this child matches the class filter
      if (classFilter.count(child->getObjectClass()) > 0)
      {
         hasMatchingDescendants = true;
      }
      else
      {
         // Check descendants recursively
         hasMatchingDescendants = HasDescendantsMatchingClassFilter(children->getShared(i), userId, classFilter, visited, maxDepth, currentDepth + 1);
      }
   }

   visited.erase(objectId);
   return hasMatchingDescendants;
}

/**
 * Recursively build nested object tree structure
 */
static json_t *BuildNestedObjectTree(const shared_ptr<NetObj>& object, uint32_t userId, const std::unordered_set<int> &classFilter, std::unordered_set<uint32_t> &visited, int maxDepth, int currentDepth)
{
   uint32_t objectId = object->getId();

   if (visited.count(objectId) > 0 || currentDepth >= maxDepth)
      return json_array();

   visited.insert(objectId);

   unique_ptr<SharedObjectArray<NetObj>> children = object->getChildren();
   json_t *output = json_array();
   for(int i = 0; i < children->size(); i++)
   {
      NetObj *child = children->get(i);

      if (child->isUnpublished() || child->isDeleted() || !child->checkAccessRights(userId, OBJECT_ACCESS_READ))
         continue;

      // Apply class filter if specified
      if (!classFilter.empty())
      {
         if (classFilter.count(child->getObjectClass()) == 0)
         {
            // Check if this child has descendants matching the class filter
            std::unordered_set<uint32_t> tempVisited;
            if (!HasDescendantsMatchingClassFilter(children->getShared(i), userId, classFilter, tempVisited, maxDepth, currentDepth + 1))
               continue;
         }
      }

      json_t *childObject = CreateObjectSummary(*child, userId);

      json_t *nestedChildren = BuildNestedObjectTree(children->getShared(i), userId, classFilter, visited, maxDepth, currentDepth + 1);
      if (json_array_size(nestedChildren) > 0)
      {
         json_object_set_new(childObject, "children", nestedChildren);
      }
      else
      {
         json_decref(nestedChildren);
      }

      json_array_append_new(output, childObject);
   }

   visited.erase(objectId);
   return output;
}

/**
 * Handler for /v1/objects/:object-id/sub-tree
 */
int H_ObjectSubTree(Context *context)
{
   uint32_t objectId = context->getPlaceholderValueAsUInt32(_T("object-id"));
   if (objectId == 0)
      return 400;

   shared_ptr<NetObj> object = FindObjectById(objectId);
   if (object == nullptr)
      return 404;

   if (!object->checkAccessRights(context->getUserId(), OBJECT_ACCESS_READ))
      return 403;

   std::unordered_set<int> classFilter;
   const char *classFilterParam = context->getQueryParameter("class");
   if (classFilterParam != nullptr)
   {
      String(classFilterParam, "UTF8").split(L",", true,
         [&classFilter] (const String& className) ->void
         {
            int n = NetObj::getObjectClassByName(className);
            if (n != OBJECT_GENERIC)
               classFilter.insert(n);
         });
   }

   // Get maximum depth parameter (default 10)
   int maxDepth = context->getQueryParameterAsInt32("maxDepth", 10);
   if (maxDepth > 100)  // Cap at 100 levels to prevent abuse
      maxDepth = 100;

   // Always use recursive implementation
   std::unordered_set<uint32_t> visited;
   json_t *output = BuildNestedObjectTree(object, context->getUserId(), classFilter, visited, maxDepth, 0);

   context->setResponseData(output);
   json_decref(output);
   return 200;
}

/**
 * Handler for /v1/objects/:object-id/children
 */
int H_ObjectChildren(Context *context)
{
   uint32_t objectId = context->getPlaceholderValueAsUInt32(_T("object-id"));
   if (objectId == 0)
      return 400;

   shared_ptr<NetObj> object = FindObjectById(objectId);
   if (object == nullptr)
      return 404;

   uint32_t userId = context->getUserId();
   if (!object->checkAccessRights(userId, OBJECT_ACCESS_READ))
      return 403;

   std::unordered_set<int> classFilter;
   const char *classFilterParam = context->getQueryParameter("class");
   if (classFilterParam != nullptr)
   {
      String(classFilterParam, "UTF8").split(L",", true,
         [&classFilter] (const String& className) ->void
         {
            int n = NetObj::getObjectClassByName(className);
            if (n != OBJECT_GENERIC)
               classFilter.insert(n);
         });
   }

   wchar_t nameFilter[256];
   utf8_to_wchar(CHECK_NULL_EX_A(context->getQueryParameter("filter")), -1, nameFilter, 256);

   unique_ptr<SharedObjectArray<NetObj>> children = object->getChildren();
   json_t *output = json_array();
   for(int i = 0; i < children->size(); i++)
   {
      NetObj *child = children->get(i);

      if (child->isUnpublished() || child->isDeleted() || !child->checkAccessRights(userId, OBJECT_ACCESS_READ))
         continue;

      if (!classFilter.empty() && (classFilter.count(child->getObjectClass()) == 0))
         continue;

      if ((nameFilter[0] != 0) && (wcsistr(child->getName(), nameFilter) == nullptr) && (wcsistr(child->getAlias(), nameFilter) == nullptr))
         continue;

      bool includeSensitiveData = child->checkAccessRights(userId, OBJECT_ACCESS_MODIFY) || child->checkAccessRights(userId, OBJECT_ACCESS_READ_CREDENTIALS);
      json_t *childObject = child->toJson(OBJECT_JSON_RUNTIME_DATA | (includeSensitiveData ? OBJECT_JSON_SENSITIVE_DATA : 0));
      AddEffectiveRights(childObject, *child, userId);
      json_array_append_new(output, childObject);
   }

   context->setResponseData(output);
   json_decref(output);
   return 200;
}

/**
 * Handler for /v1/objects/:object-id/execute-agent-command
 */
int H_ObjectExecuteAgentCommand(Context *context)
{
   uint32_t objectId = context->getPlaceholderValueAsUInt32(_T("object-id"));
   if (objectId == 0)
   {
      context->setErrorResponse("Invalid object ID");
      return 400;
   }

   shared_ptr<NetObj> node = FindObjectById(objectId, OBJECT_NODE);
   if (node == nullptr)
      return 404;

   if (!node->checkAccessRights(context->getUserId(), OBJECT_ACCESS_CONTROL))
      return 403;

   json_t *request = context->getRequestDocument();
   if (request == nullptr)
   {
      nxlog_debug_tag(DEBUG_TAG_WEBAPI, 6, _T("H_ObjectExecuteAgentCommand: empty request"));
      return 400;
   }

   String commandLine(json_object_get_string_utf8(request, "command", nullptr), "utf8");
   if (commandLine.isEmpty())
   {
      nxlog_debug_tag(DEBUG_TAG_WEBAPI, 6, _T("H_ObjectExecuteAgentCommand: missing command"));
      context->setErrorResponse("Command is missing");
      return 400;
   }

   uint32_t alarmId = json_object_get_uint32(request, "alarmId", 0);
   Alarm *alarm = (alarmId != 0) ? FindAlarmById(alarmId) : 0;
   if ((alarm != nullptr) && (!node->checkAccessRights(context->getUserId(), OBJECT_ACCESS_READ_ALARMS) || !alarm->checkCategoryAccess(context->getUserId(), context->getSystemAccessRights())))
   {
      nxlog_debug_tag(DEBUG_TAG_WEBAPI, 6, _T("H_ObjectExecuteAgentCommand: alarm ID is provided but user has no access to that alarm"));
      context->setErrorResponse("Alarm ID is provided but user has no access to that alarm");
      delete alarm;
      return 403;
   }

   shared_ptr<AgentConnectionEx> pConn = static_cast<Node&>(*node).createAgentConnection();
   if (pConn == nullptr)
   {
      context->setErrorResponse("Cannot connect to agent");
      delete alarm;
      return 500;
   }

   StringMap inputFields(json_object_get(request, "inputFields"));

   StringList args = SplitCommandLine(node->expandText(commandLine, alarm, nullptr, shared_ptr<DCObjectInfo>(), context->getLoginName(), nullptr, nullptr, &inputFields, nullptr));
   wchar_t actionName[MAX_PARAM_NAME];
   wcslcpy(actionName, args.get(0), MAX_PARAM_NAME);
   args.remove(0);

   uint32_t rcc = pConn->executeCommand(actionName, args);
   nxlog_debug_tag(DEBUG_TAG_WEBAPI, 4, _T("H_ObjectExecuteAgentCommand: execution completed, RCC=%u"), rcc);

   int responseCode;
   if (rcc ==  ERR_SUCCESS)
   {
      responseCode = 201;
      context->writeAuditLog(AUDIT_OBJECTS, true, node->getId(), _T("Executed agent command \"%s\" on object %s [%u]"), actionName, node->getName(), node->getId());
   }
   else
   {
      responseCode = 500;
      context->setAgentErrorResponse(rcc);
   }

   delete alarm;
   return responseCode;
}

/**
 * Handler for /v1/objects/:object-id/execute-dashboard-script
 */
int H_ObjectExecuteDashboardScript(Context *context)
{
   uint32_t dashboardId = context->getPlaceholderValueAsUInt32(_T("object-id"));
   if (dashboardId == 0)
      return 400;

   json_t *request = context->getRequestDocument();
   if (request == nullptr)
   {
      nxlog_debug_tag(DEBUG_TAG_WEBAPI, 6, _T("H_ObjectExecuteDashboardScript: empty request"));
      return 400;
   }

   uint32_t objectId = json_object_get_uint32(request, "objectId", 0);
   if (objectId == 0)
   {
      objectId = dashboardId;
      nxlog_debug_tag(DEBUG_TAG_WEBAPI, 6, _T("H_ObjectExecuteDashboardScript: using dashboard object as context object"));
   }

   int elementIndex = json_object_get_int32(request, "elementIndex", -1);
   if (elementIndex < 0)
   {
      nxlog_debug_tag(DEBUG_TAG_WEBAPI, 6, _T("H_ObjectExecuteDashboardScript: missing or invalid elementIndex"));
      context->setErrorResponse("Missing or invalid elementIndex");
      return 400;
   }

   shared_ptr<NetObj> dashboard = FindObjectById(dashboardId, { OBJECT_DASHBOARD, OBJECT_DASHBOARDTEMPLATE });
   if (dashboard == nullptr)
   {
      context->setErrorResponse("Object not found or is not a dashboard");
      return 404;
   }

   shared_ptr<NetObj> contextObject = FindObjectById(objectId);
   if (contextObject == nullptr)
   {
      context->setErrorResponse("Context object not found");
      return 400;
   }

   if (!((contextObject->checkAccessRights(context->getUserId(), OBJECT_ACCESS_READ) ||
          (contextObject->checkAccessRights(context->getUserId(), OBJECT_ACCESS_DELEGATED_READ) &&
           static_cast<DashboardBase&>(*dashboard).isElementContextObject(elementIndex, contextObject->getId()))) &&
         dashboard->checkAccessRights(context->getUserId(), OBJECT_ACCESS_READ)))
   {
      if (contextObject->checkAccessRights(context->getUserId(), OBJECT_ACCESS_READ))
      {
         context->writeAuditLog(AUDIT_OBJECTS, false, contextObject->getId(), _T("Access denied on dashboard script execution for context object %s [%u]"), contextObject->getName(), contextObject->getId());
         context->setErrorResponse("Access denied on context object");
      }
      else if (dashboard->checkAccessRights(context->getUserId(), OBJECT_ACCESS_READ))
      {
         context->writeAuditLog(AUDIT_OBJECTS, false, dashboard->getId(), _T("Access denied on dashboard script execution for dashboard %s [%u]"), dashboard->getName(), dashboard->getId());
         context->setErrorResponse("Access denied on dashboard");
      }
      return 403;
   }

   String script = static_cast<DashboardBase&>(*dashboard).getElementScript(elementIndex);
   if (script.isEmpty())
   {
      nxlog_debug_tag(DEBUG_TAG_WEBAPI, 6, _T("H_ObjectExecuteDashboardScript: empty script at element index %d"), elementIndex);
      context->setErrorResponse("Script is empty or element is not a scripted element");
      return 400;
   }

   NXSL_CompilationDiagnostic diag;
   NXSL_VM *vm = NXSLCompileAndCreateVM(script, new NXSL_ServerEnv(), &diag);
   if (vm == nullptr)
   {
      nxlog_debug_tag(DEBUG_TAG_WEBAPI, 6, _T("H_ObjectExecuteDashboardScript: script compilation error (%s)"), diag.errorText.cstr());
      json_t *response = json_object();
      json_object_set_new(response, "reason", json_string("Script compilation failed"));
      json_object_set_new(response, "diagnostic", diag.toJson());
      context->setResponseData(response);
      json_decref(response);
      return 400;
   }

   SetupServerScriptVM(vm, contextObject, shared_ptr<DCObjectInfo>());
   vm->setSecurityContext(new NXSL_UserSecurityContext(context));
   context->writeAuditLogWithValues(AUDIT_OBJECTS, true, contextObject->getId(), nullptr, script, 'T',
      _T("Executed %s [%u] dashboard element %d script for object %s [%u]"),
      dashboard->getName(), dashboard->getId(), elementIndex, contextObject->getName(), contextObject->getId());

   int responseCode;
   if (vm->run())
   {
      responseCode = 200;
      json_t *response = json_object();
      NXSL_Value *result = vm->getResult();
      if (result->isHashMap())
      {
         json_object_set_new(response, "result", result->toJson());
      }
      else if (result->isArray())
      {
         json_t *map = json_object();
         NXSL_Array *a = result->getValueAsArray();
         for(int i = 0; i < a->size(); i++)
         {
            NXSL_Value *e = a->getByPosition(i);
            char key[16];
            snprintf(key, 16, "%d", i + 1);
            if (e->isHashMap())
            {
               json_t *json = e->toJson();
               char *jsonText = json_dumps(json, 0);
               json_object_set_new(map, key, json_string(jsonText));
               MemFree(jsonText);
               json_decref(json);
            }
            else
            {
               json_object_set_new(map, key, json_string_t(e->getValueAsCString()));
            }
         }
         json_object_set_new(response, "result", map);
      }
      else
      {
         json_t *map = json_object();
         json_object_set_new(map, "1", json_string_t(result->getValueAsCString()));
         json_object_set_new(response, "result", map);
      }
      context->setResponseData(response);
      json_decref(response);
   }
   else
   {
      responseCode = 500;
      json_t *response = json_object();
      json_object_set_new(response, "reason", json_string("Script execution failed"));
      json_object_set_new(response, "diagnostic", vm->getErrorJson());
      context->setResponseData(response);
      json_decref(response);
   }

   delete vm;
   return responseCode;
}

/**
 * Handler for /v1/objects/:object-id/expand-text
 */
int H_ObjectExpandText(Context *context)
{
   uint32_t objectId = context->getPlaceholderValueAsUInt32(_T("object-id"));
   if (objectId == 0)
      return 400;

   shared_ptr<NetObj> object = FindObjectById(objectId);
   if (object == nullptr)
      return 404;

   if (!object->checkAccessRights(context->getUserId(), OBJECT_ACCESS_READ))
      return 403;

   json_t *request = context->getRequestDocument();
   if (request == nullptr)
   {
      nxlog_debug_tag(DEBUG_TAG_WEBAPI, 6, _T("H_ObjectExpandText: empty request"));
      return 400;
   }

   TCHAR *text = json_object_get_string_t(request, "text", nullptr);
   if (text == nullptr)
   {
      nxlog_debug_tag(DEBUG_TAG_WEBAPI, 6, _T("H_ObjectExpandText: missing text parameter"));
      context->setErrorResponse("Text parameter is missing");
      return 400;
   }

   uint32_t alarmId = json_object_get_uint32(request, "alarmId", 0);
   Alarm *alarm = (alarmId != 0) ? FindAlarmById(alarmId) : nullptr;
   if ((alarm != nullptr) && (!object->checkAccessRights(context->getUserId(), OBJECT_ACCESS_READ_ALARMS) || !alarm->checkCategoryAccess(context->getUserId(), context->getSystemAccessRights())))
   {
      nxlog_debug_tag(DEBUG_TAG_WEBAPI, 6, _T("H_ObjectExpandText: alarm ID is provided but user has no access to that alarm"));
      context->setErrorResponse("Alarm ID is provided but user has no access to that alarm");
      delete alarm;
      MemFree(text);
      return 403;
   }

   StringMap inputFields(json_object_get(request, "inputFields"));

   StringBuffer expandedText = object->expandText(text, alarm, nullptr, shared_ptr<DCObjectInfo>(), context->getLoginName(), nullptr, nullptr, &inputFields, nullptr);

   json_t *response = json_object();
   json_object_set_new(response, "expandedText", json_string_t(expandedText));
   context->setResponseData(response);
   json_decref(response);

   delete alarm;
   MemFree(text);
   return 200;
}

/**
 * Handler for /v1/objects/:object-id/set-maintenance
 */
int H_ObjectSetMaintenance(Context *context)
{
   uint32_t objectId = context->getPlaceholderValueAsUInt32(_T("object-id"));
   if (objectId == 0)
      return 400;

   shared_ptr<NetObj> object = FindObjectById(objectId);
   if (object == nullptr)
      return 404;

   if (!object->checkAccessRights(context->getUserId(), OBJECT_ACCESS_MAINTENANCE))
      return 403;

   if (!object->isMaintenanceApplicable())
   {
      context->setErrorResponse("Incompatible operation");
      return 400;
   }

   json_t *request = context->getRequestDocument();
   if (request == nullptr)
   {
      nxlog_debug_tag(DEBUG_TAG_WEBAPI, 6, _T("H_ObjectSetMaintenance: empty request"));
      return 400;
   }

   json_t *scheduleField = json_object_get(request, "schedule");
   if (scheduleField != nullptr)
   {
      if (!json_is_string(scheduleField) || (*json_string_value(scheduleField) == 0))
      {
         context->setErrorResponse("Invalid schedule format");
         return 400;
      }

      int64_t duration = json_object_get_int64(request, "duration", 0);
      if ((duration <= 0) || (duration > 0x7FFFFFFF))
      {
         context->setErrorResponse("Valid maintenance duration in minutes is required for recurring maintenance schedule");
         return 400;
      }

      wchar_t schedule[256];
      size_t chars = utf8_to_wchar(json_string_value(scheduleField), -1, schedule, 255);
      schedule[chars] = 0;

      wchar_t comments[256] = L"";
      json_t *jsonComments = json_object_get(request, "comments");
      if (json_is_string(jsonComments))
      {
         chars = utf8_to_wchar(json_string_value(jsonComments), -1, comments, 255);
         comments[chars] = 0;
      }

      wchar_t durationText[32];
      IntegerToString(static_cast<uint32_t>(duration), durationText);
      uint32_t rcc = AddRecurrentScheduledTask(L"Maintenance.Enter", schedule, durationText, nullptr, context->getUserId(), objectId, context->getSystemAccessRights(), comments);
      if (rcc == RCC_ACCESS_DENIED)
         return 403;
      if (rcc != RCC_SUCCESS)
      {
         context->setErrorResponse("Database failure");
         return 500;
      }

      context->writeAuditLog(AUDIT_SYSCFG, true, objectId, L"Recurring maintenance for object %s scheduled at \"%s\" for %u minutes",
               object->getName(), schedule, static_cast<uint32_t>(duration));
      return 204;
   }

   json_t *startTimeField = json_object_get(request, "startTime");
   json_t *endTimeField = json_object_get(request, "endTime");
   if ((startTimeField != nullptr) || (endTimeField != nullptr))
   {
      time_t startTime = 0;
      if (startTimeField != nullptr)
      {
         if (json_is_integer(startTimeField))
            startTime = static_cast<time_t>(json_integer_value(startTimeField));
         else if (json_is_string(startTimeField))
            startTime = ParseTimestamp(json_string_value(startTimeField));
         if (startTime == 0)
         {
            context->setErrorResponse("Invalid startTime format");
            return 400;
         }
      }

      time_t endTime = 0;
      if (endTimeField != nullptr)
      {
         if (json_is_integer(endTimeField))
            endTime = static_cast<time_t>(json_integer_value(endTimeField));
         else if (json_is_string(endTimeField))
            endTime = ParseTimestamp(json_string_value(endTimeField));
         if (endTime == 0)
         {
            context->setErrorResponse("Invalid endTime format");
            return 400;
         }
      }

      if ((startTime != 0) && (endTime != 0) && (endTime <= startTime))
      {
         context->setErrorResponse("endTime must be after startTime");
         return 400;
      }

      wchar_t comments[256] = L"";
      json_t *jsonComments = json_object_get(request, "comments");
      if (json_is_string(jsonComments))
      {
         size_t chars = utf8_to_wchar(json_string_value(jsonComments), -1, comments, 255);
         comments[chars] = 0;
      }

      uint32_t rcc = RCC_SUCCESS;
      if (startTime != 0)
         rcc = AddOneTimeScheduledTask(L"Maintenance.Enter", startTime, L"", nullptr, context->getUserId(), objectId, context->getSystemAccessRights(), comments);
      if ((rcc == RCC_SUCCESS) && (endTime != 0))
         rcc = AddOneTimeScheduledTask(L"Maintenance.Leave", endTime, L"", nullptr, context->getUserId(), objectId, context->getSystemAccessRights(), comments);

      if (rcc == RCC_ACCESS_DENIED)
         return 403;
      if (rcc != RCC_SUCCESS)
      {
         context->setErrorResponse("Database failure");
         return 500;
      }

      if ((startTime == 0) && json_object_get_boolean(request, "maintenance", false))
      {
         object->enterMaintenanceMode(context->getUserId(), comments);
         context->writeAuditLog(AUDIT_OBJECTS, true, objectId, L"Object %s entered maintenance state", object->getName());
      }

      wchar_t timeText[64];
      if (startTime != 0)
         context->writeAuditLog(AUDIT_SYSCFG, true, objectId, L"Maintenance entry for object %s scheduled at %s", object->getName(), FormatTimestamp(startTime, timeText));
      if (endTime != 0)
         context->writeAuditLog(AUDIT_SYSCFG, true, objectId, L"Maintenance exit for object %s scheduled at %s", object->getName(), FormatTimestamp(endTime, timeText));
      return 204;
   }

   bool maintenance = json_object_get_boolean(request, "maintenance", false);
   if (maintenance)
   {
      TCHAR *comments = json_object_get_string_t(request, "comments", _T(""));
      object->enterMaintenanceMode(context->getUserId(), comments);
      MemFree(comments);
   }
   else
   {
      object->leaveMaintenanceMode(context->getUserId());
   }
   context->writeAuditLog(AUDIT_OBJECTS, true, object->getId(), _T("Object %s %s to maintenance state"), object->getName(), maintenance ? _T("entered") : _T("left"));
   return 204;
}

/**
 * Handler for /v1/objects/:object-id/set-managed
 */
int H_ObjectSetManaged(Context *context)
{
   uint32_t objectId = context->getPlaceholderValueAsUInt32(_T("object-id"));
   if (objectId == 0)
      return 400;

   shared_ptr<NetObj> object = FindObjectById(objectId);
   if (object == nullptr)
      return 404;

   if (!object->checkAccessRights(context->getUserId(), OBJECT_ACCESS_MODIFY))
      return 403;

   if ((object->getObjectClass() == OBJECT_TEMPLATE) ||
       (object->getObjectClass() == OBJECT_TEMPLATEGROUP) ||
       (object->getObjectClass() == OBJECT_TEMPLATEROOT))
   {
      context->setErrorResponse("Incompatible operation");
      return 400;
   }

   json_t *request = context->getRequestDocument();
   if (request == nullptr)
   {
      nxlog_debug_tag(DEBUG_TAG_WEBAPI, 6, _T("H_ObjectSetManaged: empty request"));
      return 400;
   }

   bool managed = json_object_get_boolean(request, "managed", false);
   if (!object->isManagementStatusChangeAllowed(managed))
   {
      context->setErrorResponse("Management status change is not allowed for this object");
      return 400;
   }
   object->setMgmtStatus(managed);
   context->writeAuditLog(AUDIT_OBJECTS, true, object->getId(), _T("Object %s set to %s state"), object->getName(), managed ? _T("managed") : _T("unmanaged"));
   return 204;
}

/**
 * Handler for /v1/objects/:object-id/decommission
 */
int H_ObjectDecommission(Context *context)
{
   uint32_t objectId = context->getPlaceholderValueAsUInt32(L"object-id");
   if (objectId == 0)
      return 400;

   shared_ptr<NetObj> object = FindObjectById(objectId);
   if (object == nullptr)
      return 404;

   // Decommissioned node is deleted by housekeeper, so same access rights as for delete are required
   if (!object->checkAccessRights(context->getUserId(), OBJECT_ACCESS_DELETE))
   {
      context->writeAuditLog(AUDIT_OBJECTS, false, objectId, L"Access denied on decommission node %s", object->getName());
      return 403;
   }

   if (object->getObjectClass() != OBJECT_NODE)
   {
      context->setErrorResponse("Only nodes can be decommissioned");
      return 400;
   }

   json_t *request = context->getRequestDocument();
   if (request == nullptr)
   {
      nxlog_debug_tag(DEBUG_TAG_WEBAPI, 6, L"H_ObjectDecommission: empty request");
      return 400;
   }

   time_t now = time(nullptr);
   time_t expirationTime;
   json_t *expirationTimeField = json_object_get(request, "expirationTime");
   if (expirationTimeField == nullptr)
   {
      expirationTime = now + static_cast<time_t>(ConfigReadInt(L"Objects.Nodes.DefaultDecommissionExpirationTime", 30)) * 86400;
   }
   else if (json_is_integer(expirationTimeField))
   {
      expirationTime = static_cast<time_t>(json_integer_value(expirationTimeField));
   }
   else if (json_is_string(expirationTimeField))
   {
      expirationTime = ParseTimestamp(json_string_value(expirationTimeField), -1);
      if (expirationTime == -1)
      {
         context->setErrorResponse("Invalid expirationTime format");
         return 400;
      }
   }
   else
   {
      context->setErrorResponse("Invalid expirationTime format");
      return 400;
   }

   if (expirationTime <= now)
   {
      context->setErrorResponse("Expiration time must be in the future");
      return 400;
   }
   // Decommission time is stored in database as 32 bit integer
   if (expirationTime > 0x7FFFFFFF)
   {
      context->setErrorResponse("Expiration time is out of range");
      return 400;
   }

   json_t *clearIpAddressesField = json_object_get(request, "clearIpAddresses");
   if ((clearIpAddressesField != nullptr) && !json_is_boolean(clearIpAddressesField))
   {
      context->setErrorResponse("Invalid clearIpAddresses value");
      return 400;
   }
   bool clearIpAddresses = json_is_true(clearIpAddressesField);

   static_cast<Node&>(*object).decommission(expirationTime, clearIpAddresses);
   context->writeAuditLog(AUDIT_OBJECTS, true, objectId, L"Node %s decommissioned, expiration time %u, clear IP addresses: %s",
      object->getName(), static_cast<uint32_t>(expirationTime), clearIpAddresses ? L"yes" : L"no");

   json_t *response = json_object();
   json_object_set_new(response, "expirationTime", json_time_string(expirationTime));
   json_object_set_new(response, "clearIpAddresses", json_boolean(clearIpAddresses));
   context->setResponseData(response);
   json_decref(response);
   return 200;
}

/**
 * Handler for /v1/objects/:object-id/recommission
 */
int H_ObjectRecommission(Context *context)
{
   uint32_t objectId = context->getPlaceholderValueAsUInt32(L"object-id");
   if (objectId == 0)
      return 400;

   shared_ptr<NetObj> object = FindObjectById(objectId);
   if (object == nullptr)
      return 404;

   // Recommission cancels pending deletion, so same access rights as for decommission are required
   if (!object->checkAccessRights(context->getUserId(), OBJECT_ACCESS_DELETE))
   {
      context->writeAuditLog(AUDIT_OBJECTS, false, objectId, L"Access denied on recommission node %s", object->getName());
      return 403;
   }

   if (object->getObjectClass() != OBJECT_NODE)
   {
      context->setErrorResponse("Only nodes can be recommissioned");
      return 400;
   }

   if (!static_cast<Node&>(*object).isDecommissioned())
   {
      context->setErrorResponse("Node is not decommissioned");
      return 409;
   }

   static_cast<Node&>(*object).recommission();
   context->writeAuditLog(AUDIT_OBJECTS, true, objectId, L"Node %s recommissioned", object->getName());
   return 204;
}

/**
 * Handler for /v1/objects/:object-id/wake-up
 */
int H_ObjectWakeUp(Context *context)
{
   uint32_t objectId = context->getPlaceholderValueAsUInt32(L"object-id");
   if (objectId == 0)
      return 400;

   shared_ptr<NetObj> object = FindObjectById(objectId);
   if (object == nullptr)
      return 404;

   if ((object->getObjectClass() != OBJECT_NODE) && (object->getObjectClass() != OBJECT_INTERFACE))
   {
      context->setErrorResponse("Wake-on-LAN is supported only for nodes and interfaces");
      return 400;
   }

   if (!object->checkAccessRights(context->getUserId(), OBJECT_ACCESS_CONTROL))
   {
      context->writeAuditLog(AUDIT_OBJECTS, false, objectId, L"Access denied on sending Wake-on-LAN packet to object %s", object->getName());
      return 403;
   }

   uint32_t rcc = (object->getObjectClass() == OBJECT_NODE) ? static_cast<Node&>(*object).wakeUp() : static_cast<Interface&>(*object).wakeUp();
   if (rcc == RCC_SUCCESS)
   {
      context->writeAuditLog(AUDIT_OBJECTS, true, objectId, L"Wake-on-LAN packet sent to object %s", object->getName());
      return 204;
   }

   context->writeAuditLog(AUDIT_OBJECTS, false, objectId, L"Cannot send Wake-on-LAN packet to object %s", object->getName());
   switch(rcc)
   {
      case RCC_NO_WOL_INTERFACES:
         context->setErrorResponse("Node has no interface suitable for Wake-on-LAN");
         return 400;
      case RCC_NO_MAC_ADDRESS:
         context->setErrorResponse("Interface has no MAC address or IPv4 address needed for Wake-on-LAN");
         return 400;
      default:
         context->setErrorResponse("Cannot send Wake-on-LAN packet");
         return 500;
   }
}

/**
 * Handler for /v1/objects/:object-id/take-screenshot
 */
int H_TakeScreenshot(Context *context)
{
   uint32_t objectId = context->getPlaceholderValueAsUInt32(_T("object-id"));
   if (objectId == 0)
      return 400;

   shared_ptr<NetObj> object = FindObjectById(objectId);
   if (object == nullptr)
      return 404;

   if (object->getObjectClass() != OBJECT_NODE)
      return 400;

   if (!object->checkAccessRights(context->getUserId(), OBJECT_ACCESS_SCREENSHOT))
      return 403;

   shared_ptr<AgentConnectionEx> conn = static_cast<Node&>(*object).createAgentConnection();
   if (conn == nullptr)
   {
      context->setErrorResponse("No connection to agent");
      return 500;
   }

   TCHAR sessionName[256] = _T("");
   const char *s = context->getQueryParameter("sessionName");
   if ((s != nullptr) && (*s != 0))
   {
      utf8_to_tchar(s, -1, sessionName, 256);
   }
   else
   {
      _tcscpy(sessionName, _T("Console"));
   }

   // Screenshot transfer can take significant amount of time on slow links
   conn->setCommandTimeout(60000);

   BYTE *data = nullptr;
   size_t size;
   uint32_t rcc = conn->takeScreenshot(sessionName, &data, &size);
   if (rcc != ERR_SUCCESS)
   {
      context->setAgentErrorResponse(rcc);
      return 500;
   }

   context->setResponseData(data, size, "image/png");
   MemFree(data);

   context->writeAuditLog(AUDIT_OBJECTS, true, objectId, _T("Screenshot taken for session \"%s\""), sessionName);
   return 200;
}

/**
 * Handler for /v1/objects/:object-id/agent-log
 */
int H_ObjectAgentLog(Context *context)
{
   uint32_t objectId = context->getPlaceholderValueAsUInt32(L"object-id");
   if (objectId == 0)
      return 400;

   shared_ptr<NetObj> object = FindObjectById(objectId);
   if (object == nullptr)
      return 404;

   if (object->getObjectClass() != OBJECT_NODE)
      return 400;

   if (!object->checkAccessRights(context->getUserId(), OBJECT_ACCESS_DOWNLOAD))
   {
      context->writeAuditLog(AUDIT_OBJECTS, false, objectId, L"Access denied on download of agent log file from node %s", object->getName());
      return 403;
   }

   shared_ptr<AgentConnectionEx> conn = static_cast<Node&>(*object).createAgentConnection();
   if (conn == nullptr)
   {
      context->setErrorResponse("No connection to agent");
      return 500;
   }

   wchar_t guid[64], localFile[MAX_PATH];
   nx_swprintf(localFile, MAX_PATH, L"%s" FS_PATH_SEPARATOR L"agent-log-%s.tmp", g_netxmsdDataDir, uuid::generate().toString(guid));
   uint32_t rcc = conn->getAgentLogFile(localFile, context->getQueryParameterAsUInt32("sizeLimit"));
   if (rcc != ERR_SUCCESS)
   {
      _wremove(localFile);
      context->setAgentErrorResponse(rcc);
      return 500;
   }

   size_t size;
   BYTE *data = LoadFile(localFile, &size);
   _wremove(localFile);
   if (data == nullptr)
   {
      context->setErrorResponse("Cannot read received agent log file");
      return 500;
   }

   context->setResponseData(data, size, "text/plain; charset=utf-8");
   MemFree(data);

   context->writeAuditLog(AUDIT_OBJECTS, true, objectId, L"Downloaded agent log file from node %s", object->getName());
   return 200;
}
