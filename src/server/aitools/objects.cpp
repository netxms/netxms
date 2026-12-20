/*
** NetXMS - Network Management System
** Copyright (C) 2003-2026 Raden Solutions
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

#include "aitools.h"
#include <nxcore_timeline.h>
#include <unordered_set>

/**
 * Convert interface admin state to text
 */
static const char *InterfaceAdminStateToText(uint16_t state)
{
   switch(state)
   {
      case IF_ADMIN_STATE_UP:
         return "UP";
      case IF_ADMIN_STATE_DOWN:
         return "DOWN";
      case IF_ADMIN_STATE_TESTING:
         return "TESTING";
      default:
         return "UNKNOWN";
   }
}

/**
 * Convert interface operational state to text
 */
static const char *InterfaceOperStateToText(uint16_t state)
{
   switch(state)
   {
      case IF_OPER_STATE_UP:
         return "UP";
      case IF_OPER_STATE_DOWN:
         return "DOWN";
      case IF_OPER_STATE_TESTING:
         return "TESTING";
      case IF_OPER_STATE_DORMANT:
         return "DORMANT";
      case IF_OPER_STATE_NOT_PRESENT:
         return "NOT_PRESENT";
      default:
         return "UNKNOWN";
   }
}

/**
 * Get object details
 */
AIToolResult F_GetObject(json_t *arguments, uint32_t userId)
{
   shared_ptr<NetObj> object = FindObjectByNameOrId(arguments, "object");
   if (object == nullptr)
      return AIToolResult::error("Object not found");
   if (!object->checkAccessRights(userId, OBJECT_ACCESS_READ))
      return AIToolResult::error("Access denied");

   return JsonToString(object->toJson(OBJECT_JSON_SERVER_SIDE_ATTRIBUTES | OBJECT_JSON_RUNTIME_DATA));
}

/**
 * Create object summary JSON document
 */
static inline json_t *CreateObjectSummary(const NetObj& object)
{
   json_t *jsonObject = json_object();
   json_object_set_new(jsonObject, "id", json_integer(object.getId()));
   json_object_set_new(jsonObject, "guid", object.getGuid().toJson());
   json_object_set_new(jsonObject, "class", json_string(object.getObjectClassNameA()));
   json_object_set_new(jsonObject, "name", json_string_t(object.getName()));
   json_object_set_new(jsonObject, "alias", json_string_t(object.getAlias()));
   json_object_set_new(jsonObject, "category", json_integer(object.getCategoryId()));
   json_object_set_new(jsonObject, "timestamp", json_time_string(object.getTimeStamp()));
   json_object_set_new(jsonObject, "status", json_string_t(GetStatusAsText(object.getStatus(), false)));
   json_object_set_new(jsonObject, "customAttributes", object.getCustomAttributesAsJson());
   json_object_set_new(jsonObject, "comments", json_string_t(object.getComments()));
   json_object_set_new(jsonObject, "aiHint", json_string_t(object.getAIHint()));

   const GeoLocation& geoLocation = object.getGeoLocation();
   if (geoLocation.getType() != GL_UNSET)
   {
      json_object_set_new(jsonObject, "geoLocation", geoLocation.toJson());
   }

   if (object.getObjectClass() == OBJECT_NODE)
   {
      const Node& node = static_cast<const Node&>(object);
      InetAddress ipAddr = node.getPrimaryIpAddress();
      if (ipAddr.isValid())
      {
         char addrBuffer[64];
         json_object_set_new(jsonObject, "primaryIpAddress", json_string(ipAddr.toStringA(addrBuffer)));
      }

      json_t *state = json_object();
      uint32_t stateFlags = node.getState();
      json_object_set_new(state, "agentUnreachable", json_boolean(stateFlags & NSF_AGENT_UNREACHABLE));
      json_object_set_new(state, "snmpUnreachable", json_boolean(stateFlags & NSF_SNMP_UNREACHABLE));
      json_object_set_new(state, "ethernetIpUnreachable", json_boolean(stateFlags & NSF_ETHERNET_IP_UNREACHABLE));
      json_object_set_new(state, "cacheModeNotSupported", json_boolean(stateFlags & NSF_CACHE_MODE_NOT_SUPPORTED));
      json_object_set_new(state, "snmpTrapFlood", json_boolean(stateFlags & NSF_SNMP_TRAP_FLOOD));
      json_object_set_new(state, "icmpUnreachable", json_boolean(stateFlags & NSF_ICMP_UNREACHABLE));
      json_object_set_new(state, "sshUnreachable", json_boolean(stateFlags & NSF_SSH_UNREACHABLE));
      json_object_set_new(state, "modbusUnreachable", json_boolean(stateFlags & NSF_MODBUS_UNREACHABLE));
      json_object_set_new(state, "bacnetUnreachable", json_boolean(stateFlags & NSF_BACNET_UNREACHABLE));
      json_object_set_new(state, "unreachable", json_boolean(stateFlags & DCSF_UNREACHABLE));
      json_object_set_new(state, "networkPathProblem", json_boolean(stateFlags & DCSF_NETWORK_PATH_PROBLEM));
      json_object_set_new(jsonObject, "state", state);
   }
   else if (object.getObjectClass() == OBJECT_INTERFACE)
   {
      const Interface& iface = static_cast<const Interface&>(object);
      json_object_set_new(jsonObject, "ianaIfType", json_integer(iface.getIfType()));
      json_object_set_new(jsonObject, "macAddress", iface.getMacAddress().toJson());
      json_object_set_new(jsonObject, "mtu", json_integer(iface.getMTU()));
      json_object_set_new(jsonObject, "speed", json_integer(iface.getSpeed()));
      json_object_set_new(jsonObject, "adminState", json_string(InterfaceAdminStateToText(iface.getAdminState())));
      json_object_set_new(jsonObject, "operState", json_string(InterfaceOperStateToText(iface.getOperState())));
   }

   return jsonObject;
}

/**
 * Find objects using various criteria
 */
AIToolResult F_FindObjects(json_t *arguments, uint32_t userId)
{
   uint32_t parentId = json_object_get_uint32(arguments, "parentId");
   int32_t zoneUIN = json_object_get_int32(arguments, "zoneUIN");

   wchar_t name[256];
   utf8_to_wchar(json_object_get_string_utf8(arguments, "name", ""), -1, name, 256);

   InetAddress ipAddressFilter;
   const char *ipAddressText = json_object_get_string_utf8(arguments, "ipAddress", nullptr);
   if (ipAddressText != nullptr)
   {
      ipAddressFilter = InetAddress::parse(ipAddressText);
      if (!ipAddressFilter.isValid())
      {
         return AIToolResult::error("Invalid IP address");
      }
   }

   std::unordered_set<int> classFilter;
   json_t *classes = json_object_get(arguments, "classes");
   if (json_is_array(classes))
   {
      size_t i;
      json_t *c;
      json_array_foreach(classes, i, c)
      {
         int n = NetObj::getObjectClassByNameA(json_string_value(c));
         if (n == OBJECT_GENERIC)
         {
            return AIToolResult::error(std::string("Invalid object class ") + json_string_value(c));
         }
         classFilter.insert(n);
      }
   }
   else if (json_is_string(classes))
   {
      int n = NetObj::getObjectClassByNameA(json_string_value(classes));
      if (n == OBJECT_GENERIC)
      {
         return AIToolResult::error(std::string("Invalid object class ") + json_string_value(classes));
      }
      classFilter.insert(n);
   }

   if ((parentId == 0) && (zoneUIN == 0) && (name[0] == 0) && classFilter.empty() && !ipAddressFilter.isValid())
      return AIToolResult::error("At least one search criteria should be set");

   unique_ptr<SharedObjectArray<NetObj>> objects = g_idxObjectById.getObjects(
      [userId, parentId, zoneUIN, name, &classFilter, ipAddressFilter] (NetObj *object) -> bool
      {
         if (object->isUnpublished() || object->isDeleted() || !object->checkAccessRights(userId, OBJECT_ACCESS_READ))
            return false;
         if ((zoneUIN != 0) && (object->getZoneUIN() != zoneUIN))
            return false;
         if (!classFilter.empty() && (classFilter.count(object->getObjectClass()) == 0))
            return false;
         if ((name[0] != 0) &&
             (wcsistr(object->getName(), name) == nullptr) && (wcsistr(object->getAlias(), name) == nullptr) &&
             !FuzzyMatchStringsIgnoreCase(name, object->getName()) && !FuzzyMatchStringsIgnoreCase(name, object->getAlias()))
            return false;
         if (ipAddressFilter.isValid() && !object->getPrimaryIpAddress().equals(ipAddressFilter))
            return false;
         return (parentId != 0) ? object->isParent(parentId) : true;
      });

   json_t *output = json_array();
   for(int i = 0; i < objects->size(); i++)
   {
      json_array_append_new(output, CreateObjectSummary(*objects->get(i)));
   }
   return JsonToString(output);
}

/**
 * Start maintenance period for object
 */
AIToolResult F_StartMaintenance(json_t *arguments, uint32_t userId)
{
   shared_ptr<NetObj> object = FindObjectByNameOrId(arguments, "object");
   if (object == nullptr)
      return AIToolResult::error("Object not found");
   if (!object->checkAccessRights(userId, OBJECT_ACCESS_READ))
      return AIToolResult::error("Access denied");

   if (!object->checkAccessRights(userId, OBJECT_ACCESS_MAINTENANCE))
      return AIToolResult::error("Access denied");

   if (!object->isMaintenanceApplicable())
      return AIToolResult::error("Maintenance mode is not applicable for this object");

   if (object->isInMaintenanceMode())
      return AIToolResult::error("Object is already in maintenance mode");

   String message(json_object_get_string_utf8(arguments, "message", "Maintenance period started via AI assistant"), "utf-8");
   object->enterMaintenanceMode(userId, message);
   return std::string("Maintenance period started for object");
}

/**
 * End maintenance period for object
 */
AIToolResult F_EndMaintenance(json_t *arguments, uint32_t userId)
{
   shared_ptr<NetObj> object = FindObjectByNameOrId(arguments, "object");
   if (object == nullptr)
      return AIToolResult::error("Object not found");
   if (!object->checkAccessRights(userId, OBJECT_ACCESS_READ))
      return AIToolResult::error("Access denied");

   if (!object->checkAccessRights(userId, OBJECT_ACCESS_MAINTENANCE))
      return AIToolResult::error("Access denied");

   if (!object->isMaintenanceApplicable())
      return AIToolResult::error("Maintenance mode is not applicable for this object");

   if (object->isDataCollectionTarget() && !object->isInMaintenanceMode())
      return AIToolResult::error("Object is not in maintenance mode");

   object->leaveMaintenanceMode(userId);
   return std::string("Maintenance period ended for object");
}

/**
 * Resolve interface from "interface" and optional "node" arguments. Interface given by name
 * requires node, because interface names are only unique within a node.
 */
static shared_ptr<Interface> ResolveInterface(json_t *arguments, std::string *error)
{
   json_t *value = json_object_get(arguments, "interface");
   uint32_t id = 0;
   const char *name = nullptr;
   if (json_is_integer(value))
   {
      id = static_cast<uint32_t>(json_integer_value(value));
   }
   else if (json_is_string(value) && (*json_string_value(value) != 0))
   {
      name = json_string_value(value);
      char *eptr;
      uint32_t n = strtoul(name, &eptr, 0);
      if (*eptr == 0)
         id = n;
   }
   else
   {
      *error = "Interface name or ID must be provided";
      return shared_ptr<Interface>();
   }

   if (json_object_get(arguments, "node") == nullptr)
   {
      if (id == 0)
      {
         *error = "Interface names are not unique across nodes - provide node or use interface object ID";
         return shared_ptr<Interface>();
      }
      shared_ptr<Interface> iface = static_pointer_cast<Interface>(FindObjectById(id, OBJECT_INTERFACE));
      if (iface == nullptr)
         *error = "Interface not found";
      return iface;
   }

   shared_ptr<NetObj> node = FindObjectByNameOrId(arguments, "node", OBJECT_NODE);
   if ((node == nullptr) || (node->getObjectClass() != OBJECT_NODE))
   {
      *error = "Node not found";
      return shared_ptr<Interface>();
   }

   if (id != 0)
   {
      shared_ptr<NetObj> object = FindObjectById(id, OBJECT_INTERFACE);
      if ((object != nullptr) && object->isParent(node->getId()))
         return static_pointer_cast<Interface>(object);
   }

   shared_ptr<Interface> iface;
   if (name != nullptr)
   {
      wchar_t nameW[MAX_OBJECT_NAME];
      utf8_to_wchar(name, -1, nameW, MAX_OBJECT_NAME);
      nameW[MAX_OBJECT_NAME - 1] = 0;
      iface = static_cast<Node&>(*node).findInterfaceByName(nameW);
      if (iface == nullptr)
         iface = static_cast<Node&>(*node).findInterfaceByAlias(nameW);
   }
   if (iface == nullptr)
      *error = "Interface not found on given node";
   return iface;
}

/**
 * Set expected state for interface
 */
AIToolResult F_SetInterfaceExpectedState(json_t *arguments, uint32_t userId)
{
   static const char *stateNames[] = { "up", "down", "ignore", "auto" };
   static const wchar_t *stateNamesW[] = { L"UP", L"DOWN", L"IGNORE", L"AUTO" };

   std::string error;
   shared_ptr<Interface> iface = ResolveInterface(arguments, &error);
   if (iface == nullptr)
      return AIToolResult::error(error);
   if (!iface->checkAccessRights(userId, OBJECT_ACCESS_READ))
      return AIToolResult::error("Interface not found");
   if (!iface->checkAccessRights(userId, OBJECT_ACCESS_MODIFY))
      return AIToolResult::error("Access denied");

   const char *stateName = json_object_get_string_utf8(arguments, "state", "");
   int state;
   for(state = 0; state < 4; state++)
      if (!stricmp(stateName, stateNames[state]))
         break;
   if (state == 4)
      return AIToolResult::error("Invalid state - expected one of: up, down, ignore, auto");

   int oldState = iface->getExpectedState();
   if (oldState == state)
      return AIToolResult::error(std::string("Expected state of interface is already ") + stateNames[state]);

   iface->setExpectedState(state);
   WriteAuditLogWithValues(AUDIT_OBJECTS, true, userId, nullptr, 0, iface->getId(),
      ((oldState >= 0) && (oldState <= 3)) ? stateNamesW[oldState] : L"UNKNOWN", stateNamesW[state], 'T',
      L"AI assistant changed expected state of interface %s [%u] on node %s", iface->getName(), iface->getId(), iface->getParentNodeName().cstr());

   char buffer[256];
   snprintf(buffer, sizeof(buffer), "Expected state of interface [%u] changed from %s to %s; interface status will be recalculated on next status poll",
      iface->getId(), ((oldState >= 0) && (oldState <= 3)) ? stateNames[oldState] : "unknown", stateNames[state]);
   return std::string(buffer);
}

/**
 * Change management status of an object
 */
static AIToolResult SetManagementStatus(json_t *arguments, uint32_t userId, bool managed)
{
   shared_ptr<NetObj> object = FindObjectByNameOrId(arguments, "object");
   if ((object == nullptr) || !object->checkAccessRights(userId, OBJECT_ACCESS_READ))
      return AIToolResult::error("Object not found");
   if (!object->checkAccessRights(userId, OBJECT_ACCESS_MODIFY))
      return AIToolResult::error("Access denied");

   int objectClass = object->getObjectClass();
   if ((objectClass == OBJECT_TEMPLATE) || (objectClass == OBJECT_TEMPLATEGROUP) || (objectClass == OBJECT_TEMPLATEROOT))
      return AIToolResult::error("Management status is not applicable to templates");

   if (managed == (object->getStatus() != STATUS_UNMANAGED))
      return AIToolResult::error(managed ? "Object is already managed" : "Object is already unmanaged");

   if (!object->isManagementStatusChangeAllowed(managed))
      return AIToolResult::error("Management status change is not allowed for this object (decommissioned nodes cannot be set to managed)");

   object->setMgmtStatus(managed);
   WriteAuditLog(AUDIT_OBJECTS, true, userId, nullptr, 0, object->getId(),
      L"AI assistant set object %s [%u] to %s state", object->getName(), object->getId(), managed ? L"managed" : L"unmanaged");
   return std::string(managed ? "Object and its child objects set to managed state" : "Object and its child objects set to unmanaged state");
}

/**
 * Set object to managed state
 */
AIToolResult F_ManageObject(json_t *arguments, uint32_t userId)
{
   return SetManagementStatus(arguments, userId, true);
}

/**
 * Set object to unmanaged state
 */
AIToolResult F_UnmanageObject(json_t *arguments, uint32_t userId)
{
   return SetManagementStatus(arguments, userId, false);
}

/**
 * Get list of hardware components for given node
 */
AIToolResult F_GetNodeHardwareComponents(json_t *arguments, uint32_t userId)
{
   shared_ptr<NetObj> object = FindObjectByNameOrId(arguments, "object", OBJECT_NODE);
   if (object == nullptr)
      return AIToolResult::error("Node not found");
   if (!object->checkAccessRights(userId, OBJECT_ACCESS_READ))
      return AIToolResult::error("Access denied");

   Node *node = static_cast<Node*>(object.get());
   json_t *components = node->getHardwareComponentsAsJSON();
   if (components == nullptr)
   {
      return std::string("No hardware component information available for this node");
   }

   return JsonToString(components);
}

/**
 * Get list of interfaces for given node
 */
AIToolResult F_GetNodeInterfaces(json_t *arguments, uint32_t userId)
{
   shared_ptr<NetObj> object = FindObjectByNameOrId(arguments, "object", OBJECT_NODE);
   if (object == nullptr)
      return AIToolResult::error("Node not found");
   if (!object->checkAccessRights(userId, OBJECT_ACCESS_READ))
      return AIToolResult::error("Access denied");

   Node *node = static_cast<Node*>(object.get());
   unique_ptr<SharedObjectArray<NetObj>> interfaces = node->getChildren(OBJECT_INTERFACE);

   json_t *output = json_array();
   for(int i = 0; i < interfaces->size(); i++)
   {
      json_array_append_new(output, interfaces->get(i)->toJson(OBJECT_JSON_SERVER_SIDE_ATTRIBUTES | OBJECT_JSON_RUNTIME_DATA));
   }
   return JsonToString(output);
}

/**
 * Get list of software packaged for given node
 */
AIToolResult F_GetNodeSoftwarePackages(json_t *arguments, uint32_t userId)
{
   shared_ptr<NetObj> object = FindObjectByNameOrId(arguments, "object", OBJECT_NODE);
   if (object == nullptr)
      return AIToolResult::error("Node not found");
   if (!object->checkAccessRights(userId, OBJECT_ACCESS_READ))
      return AIToolResult::error("Access denied");

   String filter(json_object_get_string_utf8(arguments, "filter", ""), "utf-8");

   Node *node = static_cast<Node*>(object.get());
   json_t *components = node->getSoftwarePackagesAsJSON(!filter.isEmpty() ? filter.cstr() : nullptr);
   if (components == nullptr)
   {
      return std::string("No software package information available for this node");
   }

   return JsonToString(components);
}

/**
 * Explain object status
 */
AIToolResult F_ExplainObjectStatus(json_t *arguments, uint32_t userId)
{
   shared_ptr<NetObj> object = FindObjectByNameOrId(arguments, "object");
   if (object == nullptr)
      return AIToolResult::error("Object not found");
   if (!object->checkAccessRights(userId, OBJECT_ACCESS_READ))
      return AIToolResult::error("Access denied");

   return JsonToString(object->buildStatusExplanation());
}

/**
 * Get chronological timeline of everything that happened to an object
 */
AIToolResult F_GetObjectTimeline(json_t *arguments, uint32_t userId)
{
   shared_ptr<NetObj> object = FindObjectByNameOrId(arguments, "object");
   if (object == nullptr)
      return AIToolResult::error("Object not found");
   if (!object->checkAccessRights(userId, OBJECT_ACCESS_READ))
      return AIToolResult::error("Access denied");

   time_t timeTo = time(nullptr);
   const char *s = json_object_get_string_utf8(arguments, "time_to", nullptr);
   if ((s != nullptr) && (*s != 0))
   {
      timeTo = ParseTimestamp(s);
      if (timeTo == 0)
         return AIToolResult::error("Invalid time_to value");
   }

   time_t timeFrom = timeTo - 86400;
   s = json_object_get_string_utf8(arguments, "time_from", nullptr);
   if ((s != nullptr) && (*s != 0))
   {
      timeFrom = ParseTimestamp(s);
      if (timeFrom == 0)
         return AIToolResult::error("Invalid time_from value");
   }
   if (timeFrom > timeTo)
      return AIToolResult::error("time_from must not be later than time_to");

   std::vector<const char*> knownCategories = GetObjectTimelineCategories();
   StringSet categories;
   json_t *categoryList = json_object_get_array_ex(arguments, "categories");
   if (categoryList != nullptr)
   {
      size_t index;
      json_t *value;
      json_array_foreach(categoryList, index, value)
      {
         const char *name = json_string_value(value);
         if (name == nullptr)
            continue;
         const char *category = nullptr;
         for(const char *c : knownCategories)
         {
            if (!stricmp(c, name))
            {
               category = c;
               break;
            }
         }
         if (category == nullptr)
         {
            json_decref(categoryList);
            std::string error("Unknown category \"");
            error.append(name);
            error.append("\"; valid categories are:");
            for(const char *c : knownCategories)
            {
               error.append(" ");
               error.append(c);
            }
            return AIToolResult::error(error);
         }
         categories.add(String(category, "utf-8"));
      }
      json_decref(categoryList);
   }

   int minSeverity = SEVERITY_NORMAL;
   const char *severity = json_object_get_string_utf8(arguments, "min_severity", nullptr);
   if ((severity != nullptr) && (*severity != 0))
   {
      if (!stricmp(severity, "warning"))
         minSeverity = SEVERITY_WARNING;
      else if (!stricmp(severity, "minor"))
         minSeverity = SEVERITY_MINOR;
      else if (!stricmp(severity, "major"))
         minSeverity = SEVERITY_MAJOR;
      else if (!stricmp(severity, "critical"))
         minSeverity = SEVERITY_CRITICAL;
      else if (stricmp(severity, "normal"))
         return AIToolResult::error("Invalid min_severity value (expected normal, warning, minor, major, or critical)");
   }

   int limit = json_object_get_int32(arguments, "limit_per_category", 50);
   if (limit < 1)
      limit = 1;
   else if (limit > 200)
      limit = 200;

   return JsonToString(BuildObjectTimeline(object, timeFrom, timeTo, userId, categories.isEmpty() ? nullptr : &categories, limit, minSeverity));
}
