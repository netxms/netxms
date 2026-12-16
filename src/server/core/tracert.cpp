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
** File: tracert.cpp
**/

#include "nxcore.h"

/**
 * Network path constructor
 */
NetworkPath::NetworkPath(const InetAddress& srcAddr) : m_path(32, 32, Ownership::True)
{
   m_sourceAddress = srcAddr;
	m_complete = false;
}

/**
 * Network path destructor
 */
NetworkPath::~NetworkPath()
{
}

/**
 * Add routing hop to path
 */
void NetworkPath::addHop(const shared_ptr<NetObj>& currentObject, const InetAddress& nextHop, const InetAddress& route, uint32_t ifIndex, const TCHAR *name)
{
   auto element = new NetworkPathElement();
   element->type = NetworkPathElementType::ROUTE;
   element->nextHop = nextHop;
   element->route = route;
   element->object = currentObject;
   element->ifIndex = ifIndex;
   _tcslcpy(element->name, name, MAX_OBJECT_NAME);
   m_path.add(element);
}

/**
 * Add VPM/proxy hop to path
 */
void NetworkPath::addHop(const shared_ptr<NetObj>& currentObject, NetworkPathElementType type, uint32_t nextHopId, const TCHAR *name)
{
   auto element = new NetworkPathElement();
   element->type = type;
   element->object = currentObject;
   element->ifIndex = nextHopId;
   _tcslcpy(element->name, name, MAX_OBJECT_NAME);
   m_path.add(element);
}

/**
 * Fill NXCP message with trace data
 */
void NetworkPath::fillMessage(NXCPMessage *msg) const
{
	msg->setField(VID_HOP_COUNT, static_cast<uint16_t>(m_path.size()));
	msg->setField(VID_IS_COMPLETE, m_complete);
	uint32_t fieldId = VID_NETWORK_PATH_BASE;
	for(int i = 0; i < m_path.size(); i++, fieldId += 5)
	{
	   const NetworkPathElement *e = m_path.get(i);
		msg->setField(fieldId++, e->object->getId());
		msg->setField(fieldId++, e->nextHop);
		msg->setField(fieldId++, e->ifIndex);
		msg->setField(fieldId++, static_cast<uint16_t>(e->type));
		msg->setField(fieldId++, e->name);
	}
}

/**
 * Add ID and name of object referenced by network path hop. Objects not accessible by given user are reported as ID 0 with null name.
 */
static void SetHopObjectReference(json_t *hop, const char *idField, const char *nameField, const shared_ptr<NetObj>& object, uint32_t userId)
{
   if ((object != nullptr) && object->checkAccessRights(userId, OBJECT_ACCESS_READ))
   {
      json_object_set_new(hop, idField, json_integer(object->getId()));
      json_object_set_new(hop, nameField, json_string_t(object->getName()));
   }
   else
   {
      json_object_set_new(hop, idField, json_integer(0));
      json_object_set_new(hop, nameField, json_null());
   }
}

/**
 * Convert network path to JSON object. Names of objects not accessible by given user are not included.
 */
json_t *NetworkPath::toJson(uint32_t userId) const
{
   json_t *path = json_object();
   json_t *hops = json_array();
   for(int i = 0; i < m_path.size(); i++)
   {
      const NetworkPathElement *e = m_path.get(i);
      json_t *jsonHop = json_object();
      SetHopObjectReference(jsonHop, "objectId", "objectName", e->object, userId);
      bool accessible = e->object->checkAccessRights(userId, OBJECT_ACCESS_READ);
      switch(e->type)
      {
         case NetworkPathElementType::PROXY:
            json_object_set_new(jsonHop, "type", json_string("PROXY"));
            SetHopObjectReference(jsonHop, "proxyNodeId", "proxyNodeName", FindObjectById(e->ifIndex), userId);
            break;
         case NetworkPathElementType::VPN:
            json_object_set_new(jsonHop, "type", json_string("VPN"));
            SetHopObjectReference(jsonHop, "vpnConnectorId", "vpnConnectorName", FindObjectById(e->ifIndex), userId);
            break;
         case NetworkPathElementType::ROUTE:
            json_object_set_new(jsonHop, "type", json_string("ROUTE"));
            json_object_set_new(jsonHop, "nextHop", e->nextHop.toJson());
            json_object_set_new(jsonHop, "route", e->route.toJson());
            json_object_set_new(jsonHop, "ifIndex", json_integer(e->ifIndex));
            json_object_set_new(jsonHop, "interfaceName", accessible ? json_string_t(e->name) : json_null());
            break;
         case NetworkPathElementType::DESTINATION:
            json_object_set_new(jsonHop, "type", json_string("DESTINATION"));
            break;
         case NetworkPathElementType::L2_LINK:
            json_object_set_new(jsonHop, "type", json_string("L2_LINK"));
            json_object_set_new(jsonHop, "ifIndex", json_integer(e->ifIndex));
            json_object_set_new(jsonHop, "interfaceName", accessible ? json_string_t(e->name) : json_null());
            break;
      }
      json_array_append_new(hops, jsonHop);
   }
   json_object_set_new(path, "sourceAddress", m_sourceAddress.toJson());
   json_object_set_new(path, "isComplete", json_boolean(m_complete));
   json_object_set_new(path, "hops", hops);
   return path;
}

/**
 * Print network path to server console
 */
void NetworkPath::print(ServerConsole *console, int padding) const
{
   shared_ptr<Interface> iface;
   TCHAR nextHop[64];
   for(int i = 0; i < m_path.size(); i++)
   {
      NetworkPathElement *hop = m_path.get(i);
      switch(hop->type)
      {
         case NetworkPathElementType::DESTINATION:
            console->printf(_T("%*s[%u] %s\n"),
                  padding, _T(""),
                  hop->object->getId(),
                  hop->object->getName());
            break;
         case NetworkPathElementType::PROXY:
            console->printf(_T("%*s[%u] %s ==> proxy link via %s [%u]\n"),
                  padding, _T(""),
                  hop->object->getId(),
                  hop->object->getName(),
                  GetObjectName(hop->ifIndex, _T("(unknown)")),
                  hop->ifIndex);
            break;
         case NetworkPathElementType::ROUTE:
            iface = static_cast<Node&>(*hop->object).findInterfaceByIndex(hop->ifIndex);
            console->printf(_T("%*s[%u] %s ==> %s via %s [%u]\n"),
                  padding, _T(""),
                  hop->object->getId(),
                  hop->object->getName(),
                  hop->nextHop.toString(nextHop),
                  (iface != nullptr) ? iface->getName() : _T("unknown"),
                  hop->ifIndex);
            break;
         case NetworkPathElementType::VPN:
            console->printf(_T("%*s[%u] %s ==> VPN via %u\n"),
                  padding, _T(""),
                  hop->object->getId(),
                  hop->object->getName(),
                  GetObjectName(hop->ifIndex, _T("(unknown)")),
                  hop->ifIndex);
            break;
         case NetworkPathElementType::L2_LINK:
            iface = static_cast<Node&>(*hop->object).findInterfaceByIndex(hop->ifIndex);
            console->printf(_T("%*s[%u] %s ==> L2 via %s [ifIndex=%u]\n"),
                  padding, _T(""),
                  hop->object->getId(),
                  hop->object->getName(),
                  (iface != nullptr) ? iface->getName() : _T("unknown"),
                  hop->ifIndex);
            break;
      }
   }
}

/**
 * Trace route between two nodes
 */
shared_ptr<NetworkPath> NXCORE_EXPORTABLE TraceRoute(const shared_ptr<Node>& src, const shared_ptr<Node>& dest)
{
   uint32_t srcIfIndex;
   InetAddress srcAddr;
   if (!src->getOutwardInterface(dest->getIpAddress(), &srcAddr, &srcIfIndex))
      srcAddr = src->getIpAddress();

   auto path = make_shared<NetworkPath>(srcAddr);

   int hopCount = 0;
   shared_ptr<Node> curr(src), next;

   // Check if source node is NetXMS server itself - then check for proxy settings on destination
   if ((curr->getId() == g_dwMgmtNode) && IsZoningEnabled() && (dest->getZoneUIN() != 0))
   {
      shared_ptr<Zone> zone = FindZoneByUIN(dest->getZoneUIN());
      if ((zone != nullptr) && !zone->isProxyNode(dest->getId()))
      {
         uint32_t proxyId = zone->getAvailableProxyNodeId(dest.get());
         shared_ptr<Node> proxy = static_pointer_cast<Node>(FindObjectById(proxyId, OBJECT_NODE));
         if (proxy != nullptr)
         {
            path->addHop(curr, NetworkPathElementType::PROXY, proxy->getId(), proxy->getName());
            curr = proxy;
         }
      }
   }

   for(; (curr != dest) && (curr != nullptr) && (hopCount < 30); curr = next, hopCount++)
   {
      uint32_t ifIndex;
      InetAddress nextHop;
      InetAddress route;
      bool isVpn;
      TCHAR name[MAX_OBJECT_NAME];
      if (curr->getNextHop(srcAddr, dest->getIpAddress(), &nextHop, &route, &ifIndex, &isVpn, name))
      {
         next = FindNodeByIP(dest->getZoneUIN(), nextHop);
         if (isVpn)
            path->addHop(curr, NetworkPathElementType::VPN, ifIndex, name);
         else
            path->addHop(curr, nextHop, route, ifIndex, name);
         if ((next == curr) || !nextHop.isValid())
            next.reset();     // Directly connected subnet or too many hops, stop trace
      }
      else
      {
         next.reset();
      }
   }
   if (curr == dest)
   {
      path->addHop(curr, NetworkPathElementType::DESTINATION, 0, _T(""));
      path->setComplete();
   }

   return path;
}

/**
 * Trace L2 (switch-level) path between two nodes using MAC forwarding tables
 */
shared_ptr<NetworkPath> NXCORE_EXPORTABLE TraceL2Path(const shared_ptr<Node>& src, const shared_ptr<Node>& dest)
{
   auto path = make_shared<NetworkPath>(src->getIpAddress());

   MacAddress targetMac = dest->getPrimaryMacAddress();
   if (!targetMac.isValid())
      return path;

   // Phase A: Find the first switch (starting point)

   // Step 1: Check if source and destination are directly connected (L2 peers)
   unique_ptr<SharedObjectArray<NetObj>> srcInterfaces = src->getChildren(OBJECT_INTERFACE);
   for (int i = 0; i < srcInterfaces->size(); i++)
   {
      Interface *iface = static_cast<Interface*>(srcInterfaces->get(i));
      if (iface->getPeerNodeId() == dest->getId())
      {
         path->addHop(src, NetworkPathElementType::L2_LINK, 0, iface->getName());
         path->addHop(dest, NetworkPathElementType::DESTINATION, 0, L"");
         path->setComplete();
         return path;
      }
   }

   // Step 2: Find interface in same subnet as destination and check if its peer is a bridge
   uint32_t firstSwitchId = 0;
   const wchar_t *srcOutIfName = L"";
   shared_ptr<Interface> srcIface = src->findInterfaceInSameSubnet(dest->getIpAddress());
   if (srcIface != nullptr)
   {
      uint32_t peerId = srcIface->getPeerNodeId();
      if (peerId != 0)
      {
         shared_ptr<Node> peer = static_pointer_cast<Node>(FindObjectById(peerId, OBJECT_NODE));
         if ((peer != nullptr) && peer->isBridge())
         {
            firstSwitchId = peerId;
            srcOutIfName = srcIface->getName();
         }
      }
   }

   // Step 3: If step 2 didn't find a bridge, scan all L2 peers of source
   if (firstSwitchId == 0)
   {
      for (int i = 0; i < srcInterfaces->size(); i++)
      {
         Interface *iface = static_cast<Interface*>(srcInterfaces->get(i));
         uint32_t peerId = iface->getPeerNodeId();
         if (peerId == 0)
            continue;

         shared_ptr<Node> peer = static_pointer_cast<Node>(FindObjectById(peerId, OBJECT_NODE));
         if ((peer == nullptr) || !peer->isBridge())
            continue;

         shared_ptr<ForwardingDatabase> fdb = peer->getCachedSwitchForwardingDatabase();
         if (fdb == nullptr)
            continue;

         bool isStatic;
         if (fdb->findMacAddress(targetMac, &isStatic) != 0)
         {
            firstSwitchId = peerId;
            srcOutIfName = iface->getName();
            break;
         }
      }
   }

   // Step 4: If source itself is a bridge, check its own FDB
   if ((firstSwitchId == 0) && src->isBridge())
   {
      shared_ptr<ForwardingDatabase> fdb = src->getCachedSwitchForwardingDatabase();
      if (fdb != nullptr)
      {
         bool isStatic;
         if (fdb->findMacAddress(targetMac, &isStatic) != 0)
            firstSwitchId = src->getId();
      }
   }

   if (firstSwitchId == 0)
      return path;  // Cannot find starting switch

   // Add source as L2 link hop if it is not itself the first switch
   if (firstSwitchId != src->getId())
      path->addHop(src, NetworkPathElementType::L2_LINK, 0, srcOutIfName);

   // Phase B: Walk the FDB chain
   HashSet<uint32_t> visitedNodes;
   uint32_t currentNodeId = firstSwitchId;

   for (int hop = 0; hop < 30; hop++)
   {
      if (currentNodeId == dest->getId())
      {
         path->addHop(dest, NetworkPathElementType::DESTINATION, 0, L"");
         path->setComplete();
         return path;
      }

      if (visitedNodes.contains(currentNodeId))
         break;  // Loop detected
      visitedNodes.put(currentNodeId);

      shared_ptr<Node> switchNode = static_pointer_cast<Node>(FindObjectById(currentNodeId, OBJECT_NODE));
      if (switchNode == nullptr)
         break;

      shared_ptr<ForwardingDatabase> fdb = switchNode->getCachedSwitchForwardingDatabase();
      if (fdb == nullptr)
         break;

      bool isStatic;
      uint32_t ifIndex = fdb->findMacAddress(targetMac, &isStatic);
      if (ifIndex == 0)
         break;  // Target MAC not found in FDB

      shared_ptr<Interface> outIface = switchNode->findInterfaceByIndex(ifIndex);
      path->addHop(switchNode, NetworkPathElementType::L2_LINK, ifIndex,
            (outIface != nullptr) ? outIface->getName() : L"");

      if (outIface == nullptr)
         break;

      uint32_t nextNodeId = outIface->getPeerNodeId();
      if (nextNodeId == dest->getId())
      {
         path->addHop(dest, NetworkPathElementType::DESTINATION, 0, L"");
         path->setComplete();
         return path;
      }

      if (nextNodeId == 0)
      {
         if (fdb->isSingleMacOnPort(ifIndex))
         {
            // Single MAC on port — likely direct connection to destination
            path->addHop(dest, NetworkPathElementType::DESTINATION, 0, L"");
            path->setComplete();
         }
         return path;
      }

      shared_ptr<Node> nextNode = static_pointer_cast<Node>(FindObjectById(nextNodeId, OBJECT_NODE));
      if ((nextNode == nullptr) || !nextNode->isBridge())
         break;  // Next hop is not a bridge, stop

      currentNodeId = nextNodeId;
   }

   return path;
}

/**
 * Select best route to given destination from routing table
 */
const ROUTE NXCORE_EXPORTABLE *SelectBestRoute(const RoutingTable& routes, const InetAddress& destination)
{
   const ROUTE *bestRoute = nullptr;
   for(int i = 0; i < routes.size(); i++)
   {
      const ROUTE *route = routes.get(i);
      if (!route->destination.contains(destination))
         continue;

      if ((bestRoute == nullptr) ||
          (bestRoute->destination.getMaskBits() < route->destination.getMaskBits()) ||
          ((bestRoute->destination.getMaskBits() == route->destination.getMaskBits()) && (bestRoute->metric > route->metric)))
      {
         bestRoute = route;
         if (bestRoute->destination.getHostBits() == 0)
            break;   // Host route found
      }
   }
   return bestRoute;
}
