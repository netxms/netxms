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
** File: topology.cpp
**
**/

#include "object_helpers.h"
#include <netxms_maps.h>
#include <nms_topo.h>

/**
 * Serialize NetworkMapObjectList to JSON. Only objects the caller has READ access to are included;
 * links referencing a filtered-out object are dropped so that no metadata of inaccessible objects leaks.
 */
static json_t *TopologyToJson(const NetworkMapObjectList& topology, uint32_t userId)
{
   json_t *output = json_object();

   // Objects - include summary for each referenced object the caller is allowed to read
   json_t *objects = json_array();
   IntegerArray<uint32_t> accessibleObjects;
   const IntegerArray<uint32_t>& objectList = topology.getObjects();
   for (int i = 0; i < objectList.size(); i++)
   {
      shared_ptr<NetObj> object = FindObjectById(objectList.get(i));
      if ((object != nullptr) && object->checkAccessRights(userId, OBJECT_ACCESS_READ))
      {
         accessibleObjects.add(object->getId());
         json_array_append_new(objects, CreateObjectSummary(*object));
      }
   }
   json_object_set_new(output, "objects", objects);

   // Links - skip any link that references an object the caller cannot read
   json_t *links = json_array();
   const ObjectArray<ObjLink>& linkList = topology.getLinks();
   for (int i = 0; i < linkList.size(); i++)
   {
      ObjLink *l = linkList.get(i);
      if (!accessibleObjects.contains(l->object1) || !accessibleObjects.contains(l->object2))
         continue;
      json_t *link = json_object();
      json_object_set_new(link, "object1", json_integer(l->object1));
      json_object_set_new(link, "object2", json_integer(l->object2));
      json_object_set_new(link, "interface1", json_integer(l->iface1));
      json_object_set_new(link, "interface2", json_integer(l->iface2));
      json_object_set_new(link, "type", json_integer(l->type));
      json_object_set_new(link, "name", json_string_t(l->name));
      json_object_set_new(link, "port1", json_string_t(l->port1));
      json_object_set_new(link, "port2", json_string_t(l->port2));
      json_object_set_new(link, "flags", json_integer(l->flags));
      json_array_append_new(links, link);
   }
   json_object_set_new(output, "links", links);

   return output;
}

/**
 * Handler for GET /v1/objects/:object-id/topology/l2
 */
int H_TopologyL2(Context *context)
{
   uint32_t objectId = context->getPlaceholderValueAsUInt32(_T("object-id"));
   if (objectId == 0)
      return 400;

   shared_ptr<NetObj> object = FindObjectById(objectId);
   if (object == nullptr)
      return 404;

   if (!object->checkAccessRights(context->getUserId(), OBJECT_ACCESS_READ))
      return 403;

   if (object->getObjectClass() != OBJECT_NODE)
   {
      context->setErrorResponse("Object is not a node");
      return 400;
   }

   int radius = context->getQueryParameterAsInt32("radius", 0);
   bool useL1Topology = context->getQueryParameterAsBoolean("useL1Topology", false);

   uint32_t rcc;
   shared_ptr<NetworkMapObjectList> topology = static_cast<Node&>(*object).getAndUpdateL2Topology(&rcc, radius, useL1Topology);
   if (topology == nullptr)
   {
      context->setErrorResponse("Unable to build L2 topology");
      return 500;
   }

   json_t *output = TopologyToJson(*topology, context->getUserId());
   context->setResponseData(output);
   json_decref(output);
   return 200;
}

/**
 * Handler for GET /v1/objects/:object-id/topology/ip
 */
int H_TopologyIP(Context *context)
{
   uint32_t objectId = context->getPlaceholderValueAsUInt32(_T("object-id"));
   if (objectId == 0)
      return 400;

   shared_ptr<NetObj> object = FindObjectById(objectId);
   if (object == nullptr)
      return 404;

   if (!object->checkAccessRights(context->getUserId(), OBJECT_ACCESS_READ))
      return 403;

   if (object->getObjectClass() != OBJECT_NODE)
   {
      context->setErrorResponse("Object is not a node");
      return 400;
   }

   int radius = context->getQueryParameterAsInt32("radius", 0);

   unique_ptr<NetworkMapObjectList> topology = BuildIPTopology(static_pointer_cast<Node>(object), nullptr, radius, true);
   json_t *output = TopologyToJson(*topology, context->getUserId());
   context->setResponseData(output);
   json_decref(output);
   return 200;
}

/**
 * Handler for GET /v1/objects/:object-id/topology/ospf
 */
int H_TopologyOSPF(Context *context)
{
   uint32_t objectId = context->getPlaceholderValueAsUInt32(_T("object-id"));
   if (objectId == 0)
      return 400;

   shared_ptr<NetObj> object = FindObjectById(objectId);
   if (object == nullptr)
      return 404;

   if (!object->checkAccessRights(context->getUserId(), OBJECT_ACCESS_READ))
      return 403;

   if (object->getObjectClass() != OBJECT_NODE)
   {
      context->setErrorResponse("Object is not a node");
      return 400;
   }

   unique_ptr<NetworkMapObjectList> topology = BuildOSPFTopology(static_pointer_cast<Node>(object), nullptr, -1);
   if (topology == nullptr)
   {
      context->setErrorResponse("Unable to build OSPF topology");
      return 500;
   }

   json_t *output = TopologyToJson(*topology, context->getUserId());
   context->setResponseData(output);
   json_decref(output);
   return 200;
}

/**
 * Handler for GET /v1/objects/:object-id/topology/internal
 */
int H_TopologyInternal(Context *context)
{
   uint32_t objectId = context->getPlaceholderValueAsUInt32(_T("object-id"));
   if (objectId == 0)
      return 400;

   shared_ptr<NetObj> object = FindObjectById(objectId);
   if (object == nullptr)
      return 404;

   if (!object->checkAccessRights(context->getUserId(), OBJECT_ACCESS_READ))
      return 403;

   if (!object->isDataCollectionTarget())
   {
      context->setErrorResponse("Object is not a data collection target");
      return 400;
   }

   shared_ptr<NetworkMapObjectList> topology = static_cast<DataCollectionTarget&>(*object).buildInternalCommunicationTopology();
   if (topology == nullptr)
   {
      context->setErrorResponse("Unable to build internal communication topology");
      return 500;
   }

   json_t *output = TopologyToJson(*topology, context->getUserId());
   context->setResponseData(output);
   json_decref(output);
   return 200;
}

/**
 * Find node for network path request and check user's access to it
 */
static shared_ptr<Node> LoadNetworkPathEndpoint(Context *context, uint32_t nodeId, int *httpCode)
{
   shared_ptr<NetObj> object = FindObjectById(nodeId);
   if (object == nullptr)
   {
      *httpCode = 404;
      return shared_ptr<Node>();
   }

   if (!object->checkAccessRights(context->getUserId(), OBJECT_ACCESS_READ))
   {
      *httpCode = 403;
      return shared_ptr<Node>();
   }

   if (object->getObjectClass() != OBJECT_NODE)
   {
      context->setErrorResponse("Object is not a node");
      *httpCode = 400;
      return shared_ptr<Node>();
   }

   return static_pointer_cast<Node>(object);
}

/**
 * Common implementation for network path requests. Destination node is given in the path,
 * source node in query parameter "source" (management server node if omitted).
 */
static int NetworkPathRequest(Context *context, shared_ptr<NetworkPath> (*traceFunction)(const shared_ptr<Node>&, const shared_ptr<Node>&))
{
   uint32_t destinationId = context->getPlaceholderValueAsUInt32(_T("object-id"));
   if (destinationId == 0)
      return 400;

   uint32_t sourceId;
   if (context->getQueryParameter("source") != nullptr)
   {
      sourceId = context->getQueryParameterAsUInt32("source", 0);
      if (sourceId == 0)
      {
         context->setErrorResponse("Invalid source object ID");
         return 400;
      }
   }
   else
   {
      sourceId = g_dwMgmtNode;
      if (sourceId == 0)
      {
         context->setErrorResponse("Management server node is not available");
         return 404;
      }
   }

   int httpCode;
   shared_ptr<Node> destination = LoadNetworkPathEndpoint(context, destinationId, &httpCode);
   if (destination == nullptr)
      return httpCode;

   shared_ptr<Node> source = LoadNetworkPathEndpoint(context, sourceId, &httpCode);
   if (source == nullptr)
      return httpCode;

   shared_ptr<NetworkPath> path = traceFunction(source, destination);
   if (path == nullptr)
   {
      context->setErrorResponse("Unable to trace network path");
      return 500;
   }

   json_t *output = path->toJson(context->getUserId());
   json_t *sourceRef = json_object();
   json_object_set_new(sourceRef, "id", json_integer(source->getId()));
   json_object_set_new(sourceRef, "name", json_string_t(source->getName()));
   json_object_set_new(output, "source", sourceRef);
   json_t *destinationRef = json_object();
   json_object_set_new(destinationRef, "id", json_integer(destination->getId()));
   json_object_set_new(destinationRef, "name", json_string_t(destination->getName()));
   json_object_set_new(output, "destination", destinationRef);
   context->setResponseData(output);
   json_decref(output);
   return 200;
}

/**
 * Handler for GET /v1/objects/:object-id/network-path/ip
 */
int H_NetworkPathIP(Context *context)
{
   return NetworkPathRequest(context, TraceRoute);
}

/**
 * Handler for GET /v1/objects/:object-id/network-path/l2
 */
int H_NetworkPathL2(Context *context)
{
   return NetworkPathRequest(context, TraceL2Path);
}

/**
 * Resolve NIC vendor from OUI database. Returns JSON null if unknown.
 */
static json_t *VendorToJson(const MacAddress& macAddr)
{
   const wchar_t *vendor = FindVendorByMac(macAddr);
   return (vendor != nullptr) ? json_string_t(vendor) : json_null();
}

/**
 * Add "nodeId" and "nodeName" fields for a referenced node, honouring the caller's access rights.
 * Unknown or inaccessible nodes are reported as id 0 with a null name.
 */
static void SetNodeReference(json_t *entry, const shared_ptr<Node>& node, uint32_t userId)
{
   if ((node != nullptr) && node->checkAccessRights(userId, OBJECT_ACCESS_READ))
   {
      json_object_set_new(entry, "nodeId", json_integer(node->getId()));
      json_object_set_new(entry, "nodeName", json_string_t(node->getName()));
   }
   else
   {
      json_object_set_new(entry, "nodeId", json_integer(0));
      json_object_set_new(entry, "nodeName", json_null());
   }
}

/**
 * Textual representation of IP routing protocol (RFC1213 ipRouteProto)
 */
static const char *RoutingProtocolToText(RoutingProtocol protocol)
{
   switch(protocol)
   {
      case ROUTING_PROTOCOL_OTHER:
         return "Other";
      case ROUTING_PROTOCOL_LOCAL:
         return "Local";
      case ROUTING_PROTOCOL_NETMGMT:
         return "Network Management";
      case ROUTING_PROTOCOL_ICMP:
         return "ICMP";
      case ROUTING_PROTOCOL_EGP:
         return "EGP";
      case ROUTING_PROTOCOL_GGP:
         return "GGP";
      case ROUTING_PROTOCOL_HELLO:
         return "HELLO";
      case ROUTING_PROTOCOL_RIP:
         return "RIP";
      case ROUTING_PROTOCOL_IS_IS:
         return "IS-IS";
      case ROUTING_PROTOCOL_ES_IS:
         return "ES-IS";
      case ROUTING_PROTOCOL_IGRP:
         return "IGRP";
      case ROUTING_PROTOCOL_BBN_SPF_IGP:
         return "BBN SPF IGP";
      case ROUTING_PROTOCOL_OSPF:
         return "OSPF";
      case ROUTING_PROTOCOL_BGP:
         return "BGP";
      case ROUTING_PROTOCOL_IDPR:
         return "IDPR";
      case ROUTING_PROTOCOL_EIGRP:
         return "EIGRP";
      case ROUTING_PROTOCOL_DVMRP:
         return "DVMRP";
      case ROUTING_PROTOCOL_RPL:
         return "RPL";
      case ROUTING_PROTOCOL_DHCP:
         return "DHCP";
      default:
         return "Unknown";
   }
}

/**
 * Textual representation of IP route type (RFC1213 ipRouteType)
 */
static const char *RouteTypeToText(uint32_t type)
{
   switch(type)
   {
      case 1:
         return "Other";
      case 2:
         return "Invalid";
      case 3:
         return "Direct";
      case 4:
         return "Indirect";
      default:
         return "Unknown";
   }
}

/**
 * Textual representation of switch forwarding database entry type (dot1dTpFdbStatus)
 */
static const char *FdbEntryTypeToText(uint16_t type)
{
   switch(type)
   {
      case 1:
         return "Other";
      case 3:
         return "Dynamic";
      case 5:
         return "Static";
      case 6:
         return "Secure";
      default:
         return "Unknown";
   }
}

/**
 * Handler for GET /v1/objects/:object-id/arp-cache
 */
int H_ArpCache(Context *context)
{
   int httpCode;
   shared_ptr<Node> node = LoadNodeForTableRequest(context, &httpCode);
   if (node == nullptr)
      return httpCode;

   json_t *entries = json_array();
   shared_ptr<ArpCache> arpCache = node->getArpCache(context->getQueryParameterAsBoolean("forceRead", false));
   for(int i = 0; (arpCache != nullptr) && (i < arpCache->size()); i++)
   {
      const ArpEntry *e = arpCache->get(i);

      json_t *entry = json_object();
      json_object_set_new(entry, "ipAddress", e->ipAddr.toJson());
      json_object_set_new(entry, "macAddress", json_string_t(e->macAddr.toString()));
      json_object_set_new(entry, "vendor", VendorToJson(e->macAddr));
      json_object_set_new(entry, "interfaceIndex", json_integer(e->ifIndex));
      json_object_set_new(entry, "interfaceName", InterfaceNameToJson(*node, e->ifIndex, false));
      SetNodeReference(entry, FindNodeByIP(node->getZoneUIN(), e->ipAddr), context->getUserId());
      json_array_append_new(entries, entry);
   }

   json_t *output = json_object();
   json_object_set_new(output, "timestamp", (arpCache != nullptr) ? json_time_string(arpCache->timestamp()) : json_null());
   json_object_set_new(output, "entries", entries);
   context->setResponseData(output);
   json_decref(output);
   return 200;
}

/**
 * Handler for GET /v1/objects/:object-id/routing-table
 */
int H_RoutingTable(Context *context)
{
   int httpCode;
   shared_ptr<Node> node = LoadNodeForTableRequest(context, &httpCode);
   if (node == nullptr)
      return httpCode;

   json_t *entries = json_array();
   shared_ptr<RoutingTable> routingTable = node->getRoutingTable();
   for(int i = 0; (routingTable != nullptr) && (i < routingTable->size()); i++)
   {
      const ROUTE *route = routingTable->get(i);

      json_t *entry = json_object();
      json_object_set_new(entry, "destination", route->destination.toJson());
      json_object_set_new(entry, "nextHop", route->nextHop.toJson());
      json_object_set_new(entry, "interfaceIndex", json_integer(route->ifIndex));
      json_object_set_new(entry, "interfaceName", InterfaceNameToJson(*node, route->ifIndex, false));
      json_object_set_new(entry, "type", json_integer(route->routeType));
      json_object_set_new(entry, "typeText", json_string(RouteTypeToText(route->routeType)));
      json_object_set_new(entry, "metric", json_integer(route->metric));
      json_object_set_new(entry, "protocol", json_integer(route->protocol));
      json_object_set_new(entry, "protocolText", json_string(RoutingProtocolToText(route->protocol)));
      json_array_append_new(entries, entry);
   }

   json_t *output = json_object();
   json_object_set_new(output, "timestamp", (routingTable != nullptr) ? json_time_string(routingTable->timestamp()) : json_null());
   json_object_set_new(output, "entries", entries);
   context->setResponseData(output);
   json_decref(output);
   return 200;
}

/**
 * Handler for GET /v1/objects/:object-id/switch-forwarding-database
 */
int H_SwitchForwardingDatabase(Context *context)
{
   int httpCode;
   shared_ptr<Node> node = LoadNodeForTableRequest(context, &httpCode);
   if (node == nullptr)
      return httpCode;

   json_t *entries = json_array();
   shared_ptr<ForwardingDatabase> fdb = node->getSwitchForwardingDatabase();
   for(int i = 0; (fdb != nullptr) && (i < fdb->getSize()); i++)
   {
      const ForwardingDatabaseEntry *e = fdb->getEntry(i);

      json_t *entry = json_object();
      json_object_set_new(entry, "macAddress", json_string_t(e->macAddr.toString()));
      json_object_set_new(entry, "vendor", VendorToJson(e->macAddr));
      json_object_set_new(entry, "bridgePort", json_integer(e->bridgePort));
      json_object_set_new(entry, "interfaceIndex", json_integer(e->ifIndex));
      json_object_set_new(entry, "interfaceName", InterfaceNameToJson(*node, e->ifIndex, true));
      json_object_set_new(entry, "vlanId", json_integer(e->vlanId));
      SetNodeReference(entry, static_pointer_cast<Node>(FindObjectById(e->nodeObject, OBJECT_NODE)), context->getUserId());
      EndpointInfo endpoint = GetEndpointInfo(e->macAddr, context->getUserId());
      json_object_set_new(entry, "ipAddress", endpoint.ipAddress.isValid() ? json_string_t(endpoint.ipAddress.toString()) : json_null());
      json_object_set_new(entry, "hostname", endpoint.hostname.empty() ? json_null() : json_string(endpoint.hostname.c_str()));
      json_object_set_new(entry, "type", json_integer(e->type));
      json_object_set_new(entry, "typeText", json_string(FdbEntryTypeToText(e->type)));
      json_array_append_new(entries, entry);
   }

   json_t *output = json_object();
   json_object_set_new(output, "timestamp", (fdb != nullptr) ? json_time_string(fdb->getTimeStamp()) : json_null());
   json_object_set_new(output, "entries", entries);
   context->setResponseData(output);
   json_decref(output);
   return 200;
}

/**
 * Handler for GET /v1/objects/:object-id/link-layer-neighbors
 */
int H_LinkLayerNeighbors(Context *context)
{
   int httpCode;
   shared_ptr<Node> node = LoadNodeForTableRequest(context, &httpCode);
   if (node == nullptr)
      return httpCode;

   json_t *records = json_array();
   shared_ptr<LinkLayerNeighbors> nbs = node->getLinkLayerNeighbors();
   for(int i = 0; (nbs != nullptr) && (i < nbs->getObservationCount()); i++)
      json_array_append_new(records, nbs->observationToJson(i, *node, context->getUserId()));

   json_t *output = json_object();
   json_object_set_new(output, "available", json_boolean(nbs != nullptr));
   json_object_set_new(output, "records", records);
   context->setResponseData(output);
   json_decref(output);
   return 200;
}

/**
 * Load node, access point, or wireless domain for wireless information request
 */
static shared_ptr<NetObj> LoadWirelessObject(Context *context, int *httpCode)
{
   uint32_t objectId = context->getPlaceholderValueAsUInt32(_T("object-id"));
   if (objectId == 0)
   {
      *httpCode = 400;
      return shared_ptr<NetObj>();
   }

   shared_ptr<NetObj> object = FindObjectById(objectId);
   if (object == nullptr)
   {
      *httpCode = 404;
      return shared_ptr<NetObj>();
   }

   if (!object->checkAccessRights(context->getUserId(), OBJECT_ACCESS_READ))
   {
      *httpCode = 403;
      return shared_ptr<NetObj>();
   }

   int objectClass = object->getObjectClass();
   if ((objectClass != OBJECT_NODE) && (objectClass != OBJECT_ACCESSPOINT) && (objectClass != OBJECT_WIRELESSDOMAIN))
   {
      context->setErrorResponse("Object is not a node, access point, or wireless domain");
      *httpCode = 400;
      return shared_ptr<NetObj>();
   }

   return object;
}

/**
 * Add radio interfaces of given node or access point to output array, tagging each with owning object
 */
static void AddRadioInterfaces(json_t *entries, const NetObj& owner)
{
   json_t *radios = (owner.getObjectClass() == OBJECT_NODE) ?
            static_cast<const Node&>(owner).getRadioInterfacesAsJson() : static_cast<const AccessPoint&>(owner).getRadioInterfacesAsJson();
   size_t index;
   json_t *radio;
   json_array_foreach(radios, index, radio)
   {
      json_object_set_new(radio, "vendor", VendorToJson(MacAddress::parse(json_object_get_string_utf8(radio, "bssid", ""))));
      json_object_set_new(radio, "ownerId", json_integer(owner.getId()));
      json_object_set_new(radio, "ownerName", json_string_t(owner.getName()));
   }
   json_array_extend(entries, radios);
   json_decref(radios);
}

/**
 * Handler for GET /v1/objects/:object-id/wireless/radios
 */
int H_WirelessRadios(Context *context)
{
   int httpCode;
   shared_ptr<NetObj> object = LoadWirelessObject(context, &httpCode);
   if (object == nullptr)
      return httpCode;

   json_t *entries = json_array();
   if (object->getObjectClass() == OBJECT_WIRELESSDOMAIN)
   {
      uint32_t userId = context->getUserId();
      unique_ptr<SharedObjectArray<Node>> controllers = static_cast<WirelessDomain&>(*object).getControllers();
      for(int i = 0; i < controllers->size(); i++)
      {
         Node *controller = controllers->get(i);
         if (controller->checkAccessRights(userId, OBJECT_ACCESS_READ))
            AddRadioInterfaces(entries, *controller);
      }
      unique_ptr<SharedObjectArray<AccessPoint>> accessPoints = static_cast<WirelessDomain&>(*object).getAccessPoints();
      for(int i = 0; i < accessPoints->size(); i++)
      {
         AccessPoint *ap = accessPoints->get(i);
         if (ap->checkAccessRights(userId, OBJECT_ACCESS_READ))
            AddRadioInterfaces(entries, *ap);
      }
   }
   else
   {
      AddRadioInterfaces(entries, *object);
   }

   json_t *output = json_object();
   json_object_set_new(output, "entries", entries);
   context->setResponseData(output);
   json_decref(output);
   return 200;
}

/**
 * Handler for GET /v1/objects/:object-id/wireless/stations
 */
int H_WirelessStations(Context *context)
{
   int httpCode;
   shared_ptr<NetObj> object = LoadWirelessObject(context, &httpCode);
   if (object == nullptr)
      return httpCode;

   ObjectArray<WirelessStationInfo> *stations;
   switch(object->getObjectClass())
   {
      case OBJECT_NODE:
         stations = static_cast<Node&>(*object).getWirelessStations();
         break;
      case OBJECT_ACCESSPOINT:
         stations = static_cast<AccessPoint&>(*object).getWirelessStations();
         break;
      default:
         stations = static_cast<WirelessDomain&>(*object).getWirelessStations();
         break;
   }

   uint32_t userId = context->getUserId();
   json_t *entries = json_array();
   for(int i = 0; (stations != nullptr) && (i < stations->size()); i++)
   {
      const WirelessStationInfo *ws = stations->get(i);

      // Access point can be either access point object or node acting as standalone access point
      shared_ptr<NetObj> ap = (ws->apObjectId != 0) ? FindObjectById(ws->apObjectId) : shared_ptr<NetObj>();
      bool apAccessible = (ap != nullptr) && ap->checkAccessRights(userId, OBJECT_ACCESS_READ);
      if ((ap != nullptr) && !apAccessible && (object->getObjectClass() == OBJECT_WIRELESSDOMAIN))
         continue;   // Do not expose stations of access points the caller cannot read

      MacAddress macAddr(ws->macAddr, MAC_ADDR_LENGTH);
      json_t *entry = json_object();
      json_object_set_new(entry, "macAddress", json_string_t(macAddr.toString()));
      json_object_set_new(entry, "vendor", VendorToJson(macAddr));
      json_object_set_new(entry, "ipAddress", ws->ipAddr.isValid() ? ws->ipAddr.toJson() : json_null());
      json_object_set_new(entry, "ssid", json_string_t(ws->ssid));
      json_object_set_new(entry, "bssid", json_string_t(MacAddress(ws->bssid, MAC_ADDR_LENGTH).toString()));
      json_object_set_new(entry, "vlan", json_integer(ws->vlan));
      json_object_set_new(entry, "rssi", json_integer(ws->rssi));
      json_object_set_new(entry, "txRate", json_integer(ws->txRate));
      json_object_set_new(entry, "rxRate", json_integer(ws->rxRate));
      json_object_set_new(entry, "radioIndex", json_integer(ws->rfIndex));
      json_object_set_new(entry, "radioName", (ws->rfName[0] != 0) ? json_string_t(ws->rfName) : json_null());
      json_object_set_new(entry, "accessPointId", json_integer(apAccessible ? ap->getId() : 0));
      json_object_set_new(entry, "accessPointName", apAccessible ? json_string_t(ap->getName()) : json_null());
      SetNodeReference(entry, (ws->nodeId != 0) ? static_pointer_cast<Node>(FindObjectById(ws->nodeId, OBJECT_NODE)) : FindNodeByMAC(macAddr), userId);
      json_array_append_new(entries, entry);
   }
   delete stations;

   json_t *output = json_object();
   json_object_set_new(output, "entries", entries);
   context->setResponseData(output);
   json_decref(output);
   return 200;
}

/**
 * Load DHCP server node for DHCP information request
 */
static shared_ptr<Node> LoadDhcpServerNode(Context *context, int *httpCode)
{
   shared_ptr<Node> node = LoadNodeForTableRequest(context, httpCode);
   if ((node != nullptr) && !node->isDHCPServer())
   {
      context->setErrorResponse("Node is not a DHCP server");
      *httpCode = 400;
      return shared_ptr<Node>();
   }
   return node;
}

/**
 * Set error response for failed DHCP information read and return HTTP code
 */
static int DhcpReadErrorResponse(Context *context, DataCollectionError rc)
{
   switch(rc)
   {
      case DCE_COMM_ERROR:
         context->setErrorResponse("Cannot communicate with agent");
         return 503;
      case DCE_NOT_SUPPORTED:
         context->setErrorResponse("Requested information is not supported by DHCP server");
         return 501;
      case DCE_NO_SUCH_INSTANCE:
         context->setErrorResponse("No such scope");
         return 404;
      default:
         context->setErrorResponse("Cannot read DHCP information from agent");
         return 502;
   }
}

/**
 * Get symbolic name of DHCP lease type
 */
static const char *DhcpLeaseTypeName(int16_t type)
{
   switch(type)
   {
      case DHCP_LEASE_TYPE_DYNAMIC:
         return "DYNAMIC";
      case DHCP_LEASE_TYPE_RESERVATION:
         return "RESERVATION";
      default:
         return "UNKNOWN";
   }
}

/**
 * Get symbolic name of DHCP lease state
 */
static const char *DhcpLeaseStateName(int16_t state)
{
   switch(state)
   {
      case DHCP_LEASE_STATE_ACTIVE:
         return "ACTIVE";
      case DHCP_LEASE_STATE_EXPIRED:
         return "EXPIRED";
      case DHCP_LEASE_STATE_DECLINED:
         return "DECLINED";
      case DHCP_LEASE_STATE_RELEASED:
         return "RELEASED";
      case DHCP_LEASE_STATE_OFFERED:
         return "OFFERED";
      case DHCP_LEASE_STATE_INACTIVE:
         return "INACTIVE";
      default:
         return "UNKNOWN";
   }
}

/**
 * Handler for GET /v1/objects/:object-id/dhcp/scopes
 */
int H_DhcpScopes(Context *context)
{
   int httpCode;
   shared_ptr<Node> node = LoadDhcpServerNode(context, &httpCode);
   if (node == nullptr)
      return httpCode;

   ObjectArray<DhcpScopeInfo> scopes(0, 32, Ownership::True);
   DataCollectionError rc = node->getDhcpScopes(&scopes);
   if (rc != DCE_SUCCESS)
      return DhcpReadErrorResponse(context, rc);

   json_t *entries = json_array();
   for(int i = 0; i < scopes.size(); i++)
   {
      const DhcpScopeInfo *scope = scopes.get(i);
      json_t *entry = json_object();
      json_object_set_new(entry, "id", json_string_t(scope->id));
      json_object_set_new(entry, "network", scope->network.isValid() ? scope->network.toJson() : json_null());
      json_object_set_new(entry, "name", json_string_t(scope->name));
      json_object_set_new(entry, "ranges", json_string_t(scope->ranges));
      json_object_set_new(entry, "enabled", json_boolean(scope->enabled));
      json_object_set_new(entry, "totalAddresses", json_integer(scope->totalAddresses));
      json_object_set_new(entry, "usedAddresses", json_integer(scope->usedAddresses));
      json_object_set_new(entry, "declinedAddresses", scope->declinedAddressesKnown ? json_integer(scope->declinedAddresses) : json_null());
      json_object_set_new(entry, "freeAddresses", json_integer(scope->freeAddresses));
      json_object_set_new(entry, "utilization", (scope->totalAddresses > 0) ?
               json_real(static_cast<double>(scope->usedAddresses) * 100.0 / static_cast<double>(scope->totalAddresses)) : json_null());
      json_array_append_new(entries, entry);
   }

   json_t *output = json_object();
   json_object_set_new(output, "entries", entries);
   context->setResponseData(output);
   json_decref(output);
   return 200;
}

/**
 * Handler for GET /v1/objects/:object-id/dhcp/leases
 * Optional query parameter "scope" limits result to leases from given scope.
 */
int H_DhcpLeases(Context *context)
{
   int httpCode;
   shared_ptr<Node> node = LoadDhcpServerNode(context, &httpCode);
   if (node == nullptr)
      return httpCode;

   String scopeId(context->getQueryParameter("scope"), "utf8");
   ObjectArray<DhcpLeaseInfo> leases(0, 256, Ownership::True);
   DataCollectionError rc = node->getDhcpLeases(scopeId.isEmpty() ? nullptr : scopeId.cstr(), &leases);
   if (rc != DCE_SUCCESS)
      return DhcpReadErrorResponse(context, rc);

   uint32_t userId = context->getUserId();
   json_t *entries = json_array();
   for(int i = 0; i < leases.size(); i++)
   {
      const DhcpLeaseInfo *lease = leases.get(i);
      bool hasMac = lease->macAddress.isValid();
      json_t *entry = json_object();
      json_object_set_new(entry, "ipAddress", json_string_t(lease->ipAddress.toString()));
      json_object_set_new(entry, "prefixLength", json_integer(lease->ipAddress.getMaskBits()));
      json_object_set_new(entry, "scopeId", json_string_t(lease->scopeId));
      json_object_set_new(entry, "macAddress", hasMac ? json_string_t(lease->macAddress.toString()) : json_null());
      json_object_set_new(entry, "vendor", hasMac ? VendorToJson(lease->macAddress) : json_null());
      json_object_set_new(entry, "clientId", json_string_t(lease->clientId));
      json_object_set_new(entry, "hostname", json_string_t(lease->hostname));
      json_object_set_new(entry, "type", json_string(DhcpLeaseTypeName(lease->type)));
      json_object_set_new(entry, "state", json_string(DhcpLeaseStateName(lease->state)));
      json_object_set_new(entry, "lastTransaction", json_time_string(lease->lastTransaction));
      json_object_set_new(entry, "expiration", json_time_string(lease->expiration));
      SetNodeReference(entry, hasMac ? FindNodeByMAC(lease->macAddress) : FindNodeByIP(node->getZoneUIN(), lease->ipAddress), userId);
      json_array_append_new(entries, entry);
   }

   json_t *output = json_object();
   json_object_set_new(output, "entries", entries);
   context->setResponseData(output);
   json_decref(output);
   return 200;
}
