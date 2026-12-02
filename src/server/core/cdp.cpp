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
** File: cdp.cpp
**/

#include "nxcore.h"
#include <map>

/**
 * Build key for cdpCacheTable entry from its index (cdpCacheIfIndex, cdpCacheDeviceIndex)
 */
static inline uint64_t CDPCacheEntryKey(const SNMP_ObjectId& oid)
{
   return (static_cast<uint64_t>(oid.getElement(oid.length() - 2)) << 32) | static_cast<uint64_t>(oid.getElement(oid.length() - 1));
}

/**
 * Context for cdpCacheTable walk
 */
struct CDPWalkContext
{
   Node *node;
   std::map<uint64_t, LinkLayerObservation*> entries;  // Ordered by table index, same as order of entries returned by device
   MutableString LinkLayerObservation::*field;
};

/**
 * Walker's callback for cdpCacheAddress column - creates entries
 */
static uint32_t CDPAddressHandler(SNMP_Variable *var, SNMP_Transport *transport, CDPWalkContext *context)
{
   const SNMP_ObjectId& oid = var->getName();
   if (oid.length() < 16)
      return SNMP_ERR_SUCCESS;

   uint32_t remoteIp = 0;
   var->getRawValue(reinterpret_cast<BYTE*>(&remoteIp), sizeof(uint32_t));

   auto observation = new LinkLayerObservation(LinkLayerDataSource::CDP, LL_PROTO_CDP);
   observation->localPort = oid.getElement(oid.length() - 2);  // cdpCacheIfIndex
   observation->remoteIpAddress = InetAddress(ntohl(remoteIp));
   if (!context->entries.emplace(CDPCacheEntryKey(oid), observation).second)
   {
      delete observation;  // Duplicate index, should not happen in correct walk
      return SNMP_ERR_SUCCESS;
   }

   TCHAR ipAddrText[64];
   nxlog_debug_tag(DEBUG_TAG_TOPO_CDP, 6, _T("CDP(%s [%u]): remote IP address %s on local interface %u"), context->node->getName(), context->node->getId(),
         observation->remoteIpAddress.toString(ipAddrText), observation->localPort);
   return SNMP_ERR_SUCCESS;
}

/**
 * Walker's callback for text columns of cdpCacheTable - sets field selected in context on already known entries
 */
static uint32_t CDPTextColumnHandler(SNMP_Variable *var, SNMP_Transport *transport, CDPWalkContext *context)
{
   auto it = context->entries.find(CDPCacheEntryKey(var->getName()));
   if (it != context->entries.end())
   {
      wchar_t buffer[256];
      it->second->*(context->field) = var->getValueAsString(buffer, 256);
   }
   return SNMP_ERR_SUCCESS;
}

/**
 * Add CDP-discovered neighbors
 */
void AddCDPNeighbors(Node *node, LinkLayerNeighbors *nbs)
{
	if (!(node->getCapabilities() & NC_IS_CDP))
		return;

	nxlog_debug_tag(DEBUG_TAG_TOPO_CDP, 5, _T("CDP: collecting topology information for node %s [%u]"), node->getName(), node->getId());

   CDPWalkContext context;
   context.node = node;
   context.field = nullptr;
   node->callSnmpEnumerate(_T(".1.3.6.1.4.1.9.9.23.1.2.1.1.4"), CDPAddressHandler, &context);  // cdpCacheAddress
   if (!context.entries.empty())
   {
      context.field = &LinkLayerObservation::remoteSystemName;
      node->callSnmpEnumerate(_T(".1.3.6.1.4.1.9.9.23.1.2.1.1.6"), CDPTextColumnHandler, &context);  // cdpCacheDeviceId
      context.field = &LinkLayerObservation::remotePortName;
      node->callSnmpEnumerate(_T(".1.3.6.1.4.1.9.9.23.1.2.1.1.7"), CDPTextColumnHandler, &context);  // cdpCacheDevicePort
      context.field = &LinkLayerObservation::remoteSystemDescription;
      node->callSnmpEnumerate(_T(".1.3.6.1.4.1.9.9.23.1.2.1.1.8"), CDPTextColumnHandler, &context);  // cdpCachePlatform
   }

   std::map<uint64_t, LinkLayerObservation*>& entries = context.entries;
   for(auto it = entries.begin(); it != entries.end(); it++)
      nbs->addObservation(it->second);

	nxlog_debug_tag(DEBUG_TAG_TOPO_CDP, 5, _T("CDP: finished collecting topology information for node %s [%u] (%d entries)"), node->getName(), node->getId(), static_cast<int>(entries.size()));
}

/**
 * Resolve CDP neighbor to objects
 */
void ResolveCDPNeighbor(Node *node, LinkLayerObservation *observation)
{
   observation->localIfIndex = observation->localPort;

   TCHAR ipAddrText[64];
   shared_ptr<Node> remoteNode = FindNodeByIP(node->getZoneUIN(), observation->remoteIpAddress);
   if (remoteNode == nullptr)
   {
      nxlog_debug_tag(DEBUG_TAG_TOPO_CDP, 6, _T("CDP(%s [%u]): node object for remote IP %s not found"), node->getName(), node->getId(), observation->remoteIpAddress.toString(ipAddrText));
      return;
   }
   nxlog_debug_tag(DEBUG_TAG_TOPO_CDP, 6, _T("CDP(%s [%u]): remote node is %s [%u], remote port is \"%s\""), node->getName(), node->getId(),
         remoteNode->getName(), remoteNode->getId(), observation->remotePortName.cstr());
   observation->remoteObjectId = remoteNode->getId();

   shared_ptr<Interface> ifRemote = !observation->remotePortName.isEmpty() ? remoteNode->findInterfaceByName(observation->remotePortName) : shared_ptr<Interface>();
   if (ifRemote != nullptr)
   {
      nxlog_debug_tag(DEBUG_TAG_TOPO_CDP, 6, _T("CDP(%s [%u]): remote interface object is %s [%u]"), node->getName(), node->getId(), ifRemote->getName(), ifRemote->getId());
      observation->remoteIfIndex = ifRemote->getIfIndex();
   }
}
