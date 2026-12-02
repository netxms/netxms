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
** File: lln.cpp
**
**/

#include "nxcore.h"

/**
 * Check if given information is duplicate
 */
bool LinkLayerNeighbors::isDuplicate(const LL_NEIGHBOR_INFO& info)
{
	for(int i = 0; i < m_connections.size(); i++)
	{
	   LL_NEIGHBOR_INFO *n = m_connections.get(i);
		if (n->ifLocal == info.ifLocal)
		{
		   if ((n->ifRemote != info.ifRemote) || (n->objectId != info.objectId))
		   {
		      nxlog_debug_tag(DEBUG_TAG_TOPO_LINK, 5, _T("LinkLayerNeighbors::isDuplicate: inconsistent data: %s(ifLocal=%d remote=%d/%d) %s(ifLocal=%d remote=%d/%d)"),
		                  GetLinkLayerProtocolName(n->protocol), n->ifLocal, n->objectId, n->ifRemote,
                        GetLinkLayerProtocolName(info.protocol), info.ifLocal, info.objectId, info.ifRemote);
		   }
         return true;
		}
      if ((n->ifRemote == info.ifRemote) && (n->objectId == info.objectId))
      {
         if (n->ifLocal != info.ifLocal)
         {
            nxlog_debug_tag(DEBUG_TAG_TOPO_LINK, 5, _T("LinkLayerNeighbors::isDuplicate: inconsistent data: %s(ifLocal=%d remote=%d/%d) %s(ifLocal=%d remote=%d/%d)"),
                        GetLinkLayerProtocolName(n->protocol), n->ifLocal, n->objectId, n->ifRemote,
                        GetLinkLayerProtocolName(info.protocol), info.ifLocal, info.objectId, info.ifRemote);
         }
         return true;
      }
	}
	return false;
}

/**
 * Add neighbors reported by driver. Returns false if standard MIBs should be skipped.
 */
static bool AddDriverNeighbors(Node *node, LinkLayerNeighbors *nbs)
{
   NodeDeviceContext context(node->self());
   auto driver = node->getUsableDriverWithData(&context);
   if (driver.first == nullptr)
      return true;

   nxlog_debug_tag(DEBUG_TAG_TOPO_DRIVER, 5, _T("Collecting topology information from driver %s for node %s [%u]"), driver.first->getName(), node->getName(), node->getId());
   bool ignoreStandardMibs = false;
   ObjectArray<LinkLayerNeighborInfo> *neighbors = driver.first->getLinkLayerNeighbors(&context, driver.second.get(), &ignoreStandardMibs);
   if (neighbors != nullptr)
   {
      nxlog_debug_tag(DEBUG_TAG_TOPO_DRIVER, 5, _T("%d link layer neighbors reported by driver for node %s [%u]"), neighbors->size(), node->getName(), node->getId());
      for(LinkLayerNeighborInfo *n : *neighbors)
      {
         auto observation = new LinkLayerObservation(LinkLayerDataSource::DRIVER, n->protocol);
         observation->isPtToPt = n->isPtToPt;
         observation->localPort = n->ifLocal;
         if (n->ifRemote.type == InterfaceIdType::NAME)
            observation->remotePortName = n->ifRemote.value.ifName;
         else
            observation->remotePortNumber = n->ifRemote.value.ifIndex;
         observation->remoteSystemName = n->remoteName;
         observation->remoteIpAddress = n->remoteIP;
         observation->remoteMacAddress = n->remoteMAC;
         nbs->addObservation(observation);
      }
      delete neighbors;
   }
   else
   {
      nxlog_debug_tag(DEBUG_TAG_TOPO_DRIVER, 5, _T("Driver for node %s [%u] cannot provide link layer topology information"), node->getName(), node->getId());
   }
   return !ignoreStandardMibs;
}

/**
 * Resolve neighbor reported by driver to objects
 */
static void ResolveDriverNeighbor(Node *node, LinkLayerObservation *observation)
{
   observation->localIfIndex = observation->localPort;

   shared_ptr<Node> remoteNode;
   if (observation->remoteIpAddress.isValidUnicast())
   {
      remoteNode = FindNodeByIP(node->getZoneUIN(), false, observation->remoteIpAddress);
   }
   else if (observation->remoteMacAddress.isValid())
   {
      remoteNode = FindNodeByMAC(observation->remoteMacAddress);
   }
   else if (!observation->remoteSystemName.isEmpty())
   {
      remoteNode = FindNodeBySysName(observation->remoteSystemName);
      if (remoteNode == nullptr)
      {
         InetAddress a = ResolveHostName(node->getZoneUIN(), observation->remoteSystemName);
         if (a.isValidUnicast())
            remoteNode = FindNodeByIP(node->getZoneUIN(), a);
      }
   }

   TCHAR ipAddrText[64], macAddrText[64];
   if (remoteNode == nullptr)
   {
      nxlog_debug_tag(DEBUG_TAG_TOPO_DRIVER, 5, _T("ResolveDriverNeighbor(%s [%u]): cannot find remote node (name=\"%s\", ip=%s, mac=%s)"),
         node->getName(), node->getId(), observation->remoteSystemName.cstr(), observation->remoteIpAddress.toString(ipAddrText), observation->remoteMacAddress.toString(macAddrText));
      return;
   }

   nxlog_debug_tag(DEBUG_TAG_TOPO_DRIVER, 5, _T("ResolveDriverNeighbor(%s [%u]): found remote node %s [%u] for entry %s / %s"),
      node->getName(), node->getId(), remoteNode->getName(), remoteNode->getId(), observation->remoteIpAddress.toString(ipAddrText), observation->remoteMacAddress.toString(macAddrText));
   observation->remoteObjectId = remoteNode->getId();

   shared_ptr<Interface> ifRemote = !observation->remotePortName.isEmpty() ?
         remoteNode->findInterfaceByName(observation->remotePortName) : remoteNode->findInterfaceByIndex(observation->remotePortNumber);
   if (ifRemote != nullptr)
   {
      nxlog_debug_tag(DEBUG_TAG_TOPO_DRIVER, 5, _T("ResolveDriverNeighbor(%s [%u]): found remote interface %s [%u] on remote node %s [%u]"),
         node->getName(), node->getId(), ifRemote->getName(), ifRemote->getId(), remoteNode->getName(), remoteNode->getId());
      observation->remoteIfIndex = ifRemote->getIfIndex();
   }
}

/**
 * Resolve neighbor found in switch forwarding database to objects
 */
static void ResolveFDBNeighbor(Node *node, LinkLayerObservation *observation)
{
   observation->localIfIndex = observation->localPort;

   shared_ptr<Interface> ifRemote = FindInterfaceByMAC(observation->remoteMacAddress);
   if (ifRemote == nullptr)
      return;

   nxlog_debug_tag(DEBUG_TAG_TOPOLOGY_POLL, 6, _T("ResolveFDBNeighbor(%s [%u]): found remote interface %s [%u]"), node->getName(), node->getId(), ifRemote->getName(), ifRemote->getId());
   shared_ptr<Node> peerNode = ifRemote->getParentNode();
   if (peerNode == nullptr)
      return;

   if (peerNode->getId() == node->getId())
   {
      TCHAR macAddrText[64];
      nxlog_debug_tag(DEBUG_TAG_TOPOLOGY_POLL, 6, _T("ResolveFDBNeighbor(%s [%u]): found own MAC address %s"), node->getName(), node->getId(), observation->remoteMacAddress.toString(macAddrText));
      return;
   }

   observation->remoteObjectId = peerNode->getId();
   observation->remoteIfIndex = ifRemote->getIfIndex();
}

/**
 * Gather link layer connectivity information from node. Neighbor records are collected from all sources first,
 * then resolved to objects, and then neighbor list is built from resolved records.
 */
shared_ptr<LinkLayerNeighbors> BuildLinkLayerNeighborList(Node *node)
{
   nxlog_debug_tag(DEBUG_TAG_TOPO_LINK, 5, _T("BuildLinkLayerNeighborList(%s [%u]): building link level topology"), node->getName(), node->getId());

	LinkLayerNeighbors *nbs = new LinkLayerNeighbors();

	bool processStandardMibs = AddDriverNeighbors(node, nbs);
	if (processStandardMibs)
	{
      if (node->getCapabilities() & NC_HAS_AGENT_LLDP)
         AddLLDPNeighborsFromAgent(node, nbs);
      else
         AddLLDPNeighbors(node, nbs);
      AddCDPNeighbors(node, nbs);
      AddNDPNeighbors(node, nbs);
	}
	else
	{
	   nxlog_debug_tag(DEBUG_TAG_TOPO_LINK, 5, _T("BuildLinkLayerNeighborList(%s [%u]): standard MIB processing is disabled for this node"), node->getName(), node->getId());
	}

	// For bridges get STP data and scan forwarding database
	if (node->isBridge())
	{
	   // STP-based topology discovery can be disabled globally (Topology.EnableSTPDiscovery) and
	   // overridden per node via SysConfig:Topology.EnableSTPDiscovery custom attribute. It is useful
	   // to turn off for devices where STP data produces false inter-switch links (e.g. MC-LAG / V-STP).
	   if (processStandardMibs &&
	       node->getCustomAttributeAsBoolean(L"SysConfig:Topology.EnableSTPDiscovery", ConfigReadBoolean(L"Topology.EnableSTPDiscovery", true)))
	      AddSTPNeighbors(node, nbs);
		node->addHostConnections(nbs);
	}

   nxlog_debug_tag(DEBUG_TAG_TOPO_LINK, 5, _T("BuildLinkLayerNeighborList(%s [%u]): %d neighbor records collected"), node->getName(), node->getId(), nbs->getObservationCount());

   // Resolve neighbor records to objects and build neighbor list from them. Records are processed in the order
   // they were collected, so when sources disagree, the source collected first wins.
   for(int i = 0; i < nbs->getObservationCount(); i++)
   {
      LinkLayerObservation *observation = nbs->getObservation(i);
      switch(observation->source)
      {
         case LinkLayerDataSource::DRIVER:
            ResolveDriverNeighbor(node, observation);
            break;
         case LinkLayerDataSource::LLDP:
         case LinkLayerDataSource::LLDP_V2:
         case LinkLayerDataSource::LLDP_AGENT:
            ResolveLLDPNeighbor(node, observation);
            break;
         case LinkLayerDataSource::CDP:
            ResolveCDPNeighbor(node, observation);
            break;
         case LinkLayerDataSource::NDP:
            ResolveNDPNeighbor(node, observation);
            break;
         case LinkLayerDataSource::STP:
            ResolveSTPNeighbor(node, observation);
            break;
         case LinkLayerDataSource::FDB:
            ResolveFDBNeighbor(node, observation);
            break;
      }

      if (observation->remoteObjectId != 0)
      {
         LL_NEIGHBOR_INFO info;
         info.ifLocal = observation->localIfIndex;
         info.ifRemote = observation->remoteIfIndex;
         info.objectId = observation->remoteObjectId;
         info.isPtToPt = observation->isPtToPt;
         info.protocol = observation->protocol;
         info.isCached = false;
         nbs->addConnection(info);
      }
   }

   nxlog_debug_tag(DEBUG_TAG_TOPO_LINK, 5, _T("BuildLinkLayerNeighborList(%s [%u]): %d connections found"), node->getName(), node->getId(), nbs->size());

   // Add existing connections from interfaces. Mostly useful
   // for end nodes, because interfaces of end nodes should be linked to switches already,
   // but can be useful in other situations (for example, STP topology data can be obtained only on one side),
   // so we just walk node's interfaces and copy connection point information
   node->addExistingConnections(nbs);
	return shared_ptr<LinkLayerNeighbors>(nbs);
}

/**
 * Return protocol name
 */
const TCHAR NXCORE_EXPORTABLE *GetLinkLayerProtocolName(LinkLayerProtocol p)
{
   switch(p)
   {
      case LL_PROTO_FDB:
         return _T("FDB");
      case LL_PROTO_CDP:
         return _T("CDP");
      case LL_PROTO_LLDP:
         return _T("LLDP");
      case LL_PROTO_MANUAL:
         return _T("MANUAL");
      case LL_PROTO_NDP:
         return _T("NDP");
      case LL_PROTO_EDP:
         return _T("EDP");
      case LL_PROTO_STP:
         return _T("STP");
      case LL_PROTO_OTHER:
         return _T("OTHER");
      default:
         return _T("UNKNOWN");
   }
}

/**
 * Return name of link layer data source
 */
const wchar_t NXCORE_EXPORTABLE *GetLinkLayerDataSourceName(LinkLayerDataSource s)
{
   switch(s)
   {
      case LinkLayerDataSource::DRIVER:
         return L"DRIVER";
      case LinkLayerDataSource::LLDP:
         return L"LLDP";
      case LinkLayerDataSource::LLDP_V2:
         return L"LLDP-V2";
      case LinkLayerDataSource::LLDP_AGENT:
         return L"LLDP-AGENT";
      case LinkLayerDataSource::CDP:
         return L"CDP";
      case LinkLayerDataSource::NDP:
         return L"NDP";
      case LinkLayerDataSource::STP:
         return L"STP";
      case LinkLayerDataSource::FDB:
         return L"FDB";
      default:
         return L"UNKNOWN";
   }
}
