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
shared_ptr<LinkLayerNeighbors> NXCORE_EXPORTABLE BuildLinkLayerNeighborList(Node *node)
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

/**
 * Check if two optional values are equal (all invalid values are considered equal)
 */
template<typename T> static inline bool IsSameOptionalValue(const T& a, const T& b)
{
   return (a.isValid() || b.isValid()) ? a.equals(b) : true;
}

/**
 * Compare two observations. Management addresses are not compared because they are not saved to database.
 */
bool LinkLayerObservation::equals(const LinkLayerObservation& other) const
{
   return (source == other.source) && (protocol == other.protocol) && (isPtToPt == other.isPtToPt) &&
          (localPort == other.localPort) && localPortName.equals(other.localPortName) &&
          (remoteChassisIdSubtype == other.remoteChassisIdSubtype) && (remoteChassisIdLength == other.remoteChassisIdLength) &&
          !memcmp(remoteChassisId, other.remoteChassisId, remoteChassisIdLength) &&
          (remotePortIdSubtype == other.remotePortIdSubtype) && (remotePortIdLength == other.remotePortIdLength) &&
          !memcmp(remotePortId, other.remotePortId, remotePortIdLength) &&
          (remotePortNumber == other.remotePortNumber) && remotePortName.equals(other.remotePortName) &&
          remoteSystemName.equals(other.remoteSystemName) && remoteSystemDescription.equals(other.remoteSystemDescription) &&
          IsSameOptionalValue(remoteIpAddress, other.remoteIpAddress) && IsSameOptionalValue(remoteMacAddress, other.remoteMacAddress) &&
          (localIfIndex == other.localIfIndex) && (remoteObjectId == other.remoteObjectId) && (remoteIfIndex == other.remoteIfIndex);
}

/**
 * Compare two sets of link layer neighbors. Observations are compared in order, because order defines which source
 * wins. Neighbor list is compared regardless of order (it has at most one entry for each local interface). List of
 * multipoint interfaces is not compared, because it is used only by the topology poll that built the object.
 */
bool LinkLayerNeighbors::equals(const LinkLayerNeighbors& other) const
{
   if ((m_observations.size() != other.m_observations.size()) || (m_connections.size() != other.m_connections.size()))
      return false;

   for(int i = 0; i < m_observations.size(); i++)
      if (!m_observations.get(i)->equals(*other.m_observations.get(i)))
         return false;

   for(int i = 0; i < m_connections.size(); i++)
   {
      LL_NEIGHBOR_INFO *a = m_connections.get(i);
      LL_NEIGHBOR_INFO *b = nullptr;
      for(int j = 0; j < other.m_connections.size(); j++)
      {
         if (other.m_connections.get(j)->ifLocal == a->ifLocal)
         {
            b = other.m_connections.get(j);
            break;
         }
      }
      if ((b == nullptr) || (a->ifRemote != b->ifRemote) || (a->objectId != b->objectId) ||
          (a->isPtToPt != b->isPtToPt) || (a->protocol != b->protocol) || (a->isCached != b->isCached))
         return false;
   }
   return true;
}

/**
 * Bind string to statement, or NULL if string is empty
 */
static inline void BindOptionalString(DB_STATEMENT hStmt, int pos, const MutableString& value, int maxLen)
{
   if (value.isEmpty())
      DBBind(hStmt, pos, DB_SQLTYPE_VARCHAR, static_cast<const wchar_t*>(nullptr), DB_BIND_STATIC);
   else if (maxLen > 0)
      DBBind(hStmt, pos, DB_SQLTYPE_VARCHAR, value, DB_BIND_STATIC, maxLen);
   else
      DBBind(hStmt, pos, DB_SQLTYPE_TEXT, value, DB_BIND_STATIC);
}

/**
 * Save link layer neighbors of given node to database. Existing records should be deleted by caller.
 */
bool LinkLayerNeighbors::saveToDatabase(DB_HANDLE hdb, uint32_t nodeId) const
{
   bool success = true;

   if (!m_observations.isEmpty())
   {
      DB_STATEMENT hStmt = DBPrepare(hdb,
            L"INSERT INTO link_layer_observations (node_id,sequence_number,source,protocol,is_pt_to_pt,local_port,local_port_name,"
            L"chassis_id_subtype,chassis_id,port_id_subtype,port_id,remote_port_number,remote_port_name,remote_system_name,"
            L"remote_system_description,remote_ip_address,remote_mac_address,local_if_index,remote_object_id,remote_if_index) "
            L"VALUES (?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?)", m_observations.size() > 1);
      if (hStmt != nullptr)
      {
         DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, nodeId);
         for(int i = 0; (i < m_observations.size()) && success; i++)
         {
            LinkLayerObservation *o = m_observations.get(i);
            DBBind(hStmt, 2, DB_SQLTYPE_INTEGER, i);
            DBBind(hStmt, 3, DB_SQLTYPE_INTEGER, static_cast<int32_t>(o->source));
            DBBind(hStmt, 4, DB_SQLTYPE_INTEGER, static_cast<int32_t>(o->protocol));
            DBBind(hStmt, 5, DB_SQLTYPE_VARCHAR, o->isPtToPt ? L"1" : L"0", DB_BIND_STATIC);
            DBBind(hStmt, 6, DB_SQLTYPE_INTEGER, o->localPort);
            BindOptionalString(hStmt, 7, o->localPortName, 255);
            DBBind(hStmt, 8, DB_SQLTYPE_INTEGER, o->remoteChassisIdSubtype);
            if (o->remoteChassisIdLength > 0)
               DBBind(hStmt, 9, DB_SQLTYPE_VARCHAR, o->remoteChassisId, o->remoteChassisIdLength, DB_BIND_STATIC);
            else
               DBBind(hStmt, 9, DB_SQLTYPE_VARCHAR, static_cast<const wchar_t*>(nullptr), DB_BIND_STATIC);
            DBBind(hStmt, 10, DB_SQLTYPE_INTEGER, o->remotePortIdSubtype);
            if (o->remotePortIdLength > 0)
               DBBind(hStmt, 11, DB_SQLTYPE_VARCHAR, o->remotePortId, o->remotePortIdLength, DB_BIND_STATIC);
            else
               DBBind(hStmt, 11, DB_SQLTYPE_VARCHAR, static_cast<const wchar_t*>(nullptr), DB_BIND_STATIC);
            DBBind(hStmt, 12, DB_SQLTYPE_INTEGER, o->remotePortNumber);
            BindOptionalString(hStmt, 13, o->remotePortName, 255);
            BindOptionalString(hStmt, 14, o->remoteSystemName, 255);
            BindOptionalString(hStmt, 15, o->remoteSystemDescription, 0);
            if (o->remoteIpAddress.isValid())
               DBBind(hStmt, 16, DB_SQLTYPE_VARCHAR, o->remoteIpAddress);
            else
               DBBind(hStmt, 16, DB_SQLTYPE_VARCHAR, static_cast<const wchar_t*>(nullptr), DB_BIND_STATIC);
            if (o->remoteMacAddress.isValid())
               DBBind(hStmt, 17, DB_SQLTYPE_VARCHAR, o->remoteMacAddress);
            else
               DBBind(hStmt, 17, DB_SQLTYPE_VARCHAR, static_cast<const wchar_t*>(nullptr), DB_BIND_STATIC);
            DBBind(hStmt, 18, DB_SQLTYPE_INTEGER, o->localIfIndex);
            DBBind(hStmt, 19, DB_SQLTYPE_INTEGER, o->remoteObjectId);
            DBBind(hStmt, 20, DB_SQLTYPE_INTEGER, o->remoteIfIndex);
            success = DBExecute(hStmt);
         }
         DBFreeStatement(hStmt);
      }
      else
      {
         success = false;
      }
   }

   if (success && !m_connections.isEmpty())
   {
      DB_STATEMENT hStmt = DBPrepare(hdb,
            L"INSERT INTO link_layer_neighbors (node_id,local_if_index,remote_object_id,remote_if_index,protocol,is_pt_to_pt,is_cached) VALUES (?,?,?,?,?,?,?)",
            m_connections.size() > 1);
      if (hStmt != nullptr)
      {
         DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, nodeId);
         for(int i = 0; (i < m_connections.size()) && success; i++)
         {
            LL_NEIGHBOR_INFO *n = m_connections.get(i);
            DBBind(hStmt, 2, DB_SQLTYPE_INTEGER, n->ifLocal);
            DBBind(hStmt, 3, DB_SQLTYPE_INTEGER, n->objectId);
            DBBind(hStmt, 4, DB_SQLTYPE_INTEGER, n->ifRemote);
            DBBind(hStmt, 5, DB_SQLTYPE_INTEGER, static_cast<int32_t>(n->protocol));
            DBBind(hStmt, 6, DB_SQLTYPE_VARCHAR, n->isPtToPt ? L"1" : L"0", DB_BIND_STATIC);
            DBBind(hStmt, 7, DB_SQLTYPE_VARCHAR, n->isCached ? L"1" : L"0", DB_BIND_STATIC);
            success = DBExecute(hStmt);
         }
         DBFreeStatement(hStmt);
      }
      else
      {
         success = false;
      }
   }

   return success;
}

/**
 * Load link layer neighbors of given node from database. Returns nullptr if there are no saved records
 * (neighbor list is not known yet) or on database error.
 */
shared_ptr<LinkLayerNeighbors> LinkLayerNeighbors::loadFromDatabase(DB_HANDLE hdb, uint32_t nodeId)
{
   auto nbs = make_shared<LinkLayerNeighbors>();

   DB_STATEMENT hStmt = DBPrepare(hdb,
         L"SELECT source,protocol,is_pt_to_pt,local_port,local_port_name,chassis_id_subtype,chassis_id,port_id_subtype,port_id,"
         L"remote_port_number,remote_port_name,remote_system_name,remote_system_description,remote_ip_address,remote_mac_address,"
         L"local_if_index,remote_object_id,remote_if_index FROM link_layer_observations WHERE node_id=? ORDER BY sequence_number");
   if (hStmt == nullptr)
      return shared_ptr<LinkLayerNeighbors>();

   DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, nodeId);
   DB_RESULT hResult = DBSelectPrepared(hStmt);
   if (hResult == nullptr)
   {
      DBFreeStatement(hStmt);
      return shared_ptr<LinkLayerNeighbors>();
   }

   int count = DBGetNumRows(hResult);
   for(int i = 0; i < count; i++)
   {
      auto o = new LinkLayerObservation(static_cast<LinkLayerDataSource>(DBGetFieldInt32(hResult, i, 0)), static_cast<LinkLayerProtocol>(DBGetFieldInt32(hResult, i, 1)));
      o->isPtToPt = (DBGetFieldInt32(hResult, i, 2) != 0);
      o->localPort = DBGetFieldUInt32(hResult, i, 3);
      o->localPortName = DBGetFieldAsString(hResult, i, 4);
      o->remoteChassisIdSubtype = DBGetFieldUInt32(hResult, i, 5);
      o->remoteChassisIdLength = DBGetFieldBinary(hResult, i, 6, o->remoteChassisId, sizeof(o->remoteChassisId));
      o->remotePortIdSubtype = DBGetFieldUInt32(hResult, i, 7);
      o->remotePortIdLength = DBGetFieldBinary(hResult, i, 8, o->remotePortId, sizeof(o->remotePortId));
      o->remotePortNumber = DBGetFieldUInt32(hResult, i, 9);
      o->remotePortName = DBGetFieldAsString(hResult, i, 10);
      o->remoteSystemName = DBGetFieldAsString(hResult, i, 11);
      o->remoteSystemDescription = DBGetFieldAsString(hResult, i, 12);
      o->remoteIpAddress = DBGetFieldInetAddr(hResult, i, 13);
      o->remoteMacAddress = DBGetFieldMacAddr(hResult, i, 14);
      o->localIfIndex = DBGetFieldUInt32(hResult, i, 15);
      o->remoteObjectId = DBGetFieldUInt32(hResult, i, 16);
      o->remoteIfIndex = DBGetFieldUInt32(hResult, i, 17);
      nbs->m_observations.add(o);
   }
   DBFreeResult(hResult);
   DBFreeStatement(hStmt);

   hStmt = DBPrepare(hdb, L"SELECT local_if_index,remote_object_id,remote_if_index,protocol,is_pt_to_pt,is_cached FROM link_layer_neighbors WHERE node_id=? ORDER BY local_if_index");
   if (hStmt == nullptr)
      return shared_ptr<LinkLayerNeighbors>();

   DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, nodeId);
   hResult = DBSelectPrepared(hStmt);
   if (hResult == nullptr)
   {
      DBFreeStatement(hStmt);
      return shared_ptr<LinkLayerNeighbors>();
   }

   count = DBGetNumRows(hResult);
   for(int i = 0; i < count; i++)
   {
      LL_NEIGHBOR_INFO *n = nbs->m_connections.addPlaceholder();
      n->ifLocal = DBGetFieldUInt32(hResult, i, 0);
      n->objectId = DBGetFieldUInt32(hResult, i, 1);
      n->ifRemote = DBGetFieldUInt32(hResult, i, 2);
      n->protocol = static_cast<LinkLayerProtocol>(DBGetFieldInt32(hResult, i, 3));
      n->isPtToPt = (DBGetFieldInt32(hResult, i, 4) != 0);
      n->isCached = (DBGetFieldInt32(hResult, i, 5) != 0);
   }
   DBFreeResult(hResult);
   DBFreeStatement(hStmt);

   if (nbs->m_observations.isEmpty() && nbs->m_connections.isEmpty())
      return shared_ptr<LinkLayerNeighbors>();
   return nbs;
}

/**
 * Convert LLDP chassis or port ID to text. MAC addresses and network addresses are converted to their usual text
 * form, IDs consisting of printable characters are returned as is, everything else is returned as hex string.
 */
static String LldpIdToText(uint32_t subtype, const BYTE *data, size_t length, uint32_t macAddressSubtype, uint32_t networkAddressSubtype)
{
   if (length == 0)
      return String();

   if (subtype == macAddressSubtype)
   {
      // Some devices return MAC address followed by zero bytes
      bool trailingZeroes = (length >= MAC_ADDR_LENGTH);
      for(size_t i = MAC_ADDR_LENGTH; (i < length) && trailingZeroes; i++)
         if (data[i] != 0)
            trailingZeroes = false;
      if (trailingZeroes)
         return MacAddress(data, MAC_ADDR_LENGTH).toString();
   }
   else if (subtype == networkAddressSubtype)
   {
      // First byte is IANA address family
      if ((length == 5) && (data[0] == 1))
      {
         uint32_t addr;
         memcpy(&addr, &data[1], 4);
         return InetAddress(ntohl(addr)).toString();
      }
      if ((length == 17) && (data[0] == 2))
         return InetAddress(&data[1]).toString();
   }

   size_t textLength = length;
   while((textLength > 0) && (data[textLength - 1] == 0))
      textLength--;
   bool printable = (textLength > 0);
   for(size_t i = 0; (i < textLength) && printable; i++)
      if ((data[i] < 0x20) || (data[i] == 0x7F))
         printable = false;
   if (printable)
   {
      wchar_t text[260];
      size_t chars = utf8_to_wchar(reinterpret_cast<const char*>(data), textLength, text, 259);
      text[chars] = 0;
      return String(text);
   }

   StringBuffer sb;
   sb.appendAsHexString(data, length);
   return sb;
}

/**
 * Get remote chassis ID as text. For STP records chassis ID is designated bridge ID, which is returned as priority and MAC address.
 */
String LinkLayerObservation::getRemoteChassisIdAsText() const
{
   if ((source == LinkLayerDataSource::STP) && (remoteChassisIdLength == 8))
   {
      wchar_t buffer[64];
      nx_swprintf(buffer, 64, L"%u/%s", (static_cast<uint32_t>(remoteChassisId[0]) << 8) | remoteChassisId[1],
            MacAddress(&remoteChassisId[2], MAC_ADDR_LENGTH).toString().cstr());
      return String(buffer);
   }
   return LldpIdToText(remoteChassisIdSubtype, remoteChassisId, remoteChassisIdLength, 4, 5);
}

/**
 * Get remote port ID as text
 */
String LinkLayerObservation::getRemotePortIdAsText() const
{
   return LldpIdToText(remotePortIdSubtype, remotePortId, remotePortIdLength, 3, 4);
}

/**
 * Check if given observation was selected into neighbor list
 */
bool LinkLayerNeighbors::isSelected(const LinkLayerObservation& observation) const
{
   if (observation.remoteObjectId == 0)
      return false;
   for(int i = 0; i < m_connections.size(); i++)
   {
      LL_NEIGHBOR_INFO *n = m_connections.get(i);
      if ((n->ifLocal == observation.localIfIndex) && (n->objectId == observation.remoteObjectId) && (n->ifRemote == observation.remoteIfIndex) && !n->isCached)
         return true;
   }
   return false;
}

/**
 * Get interface of remote node referenced by observation (nullptr if remote object is not a node or interface is not known)
 */
static shared_ptr<Interface> GetRemoteInterface(const shared_ptr<NetObj>& remoteObject, uint32_t ifIndex)
{
   if ((remoteObject == nullptr) || (remoteObject->getObjectClass() != OBJECT_NODE) || (ifIndex == 0))
      return shared_ptr<Interface>();
   return static_cast<Node&>(*remoteObject).findInterfaceByIndex(ifIndex);
}

/**
 * Fill NXCP message with neighbor records
 */
void LinkLayerNeighbors::fillMessage(NXCPMessage *msg, const Node& owner) const
{
   msg->setField(VID_NUM_ELEMENTS, m_observations.size());
   uint32_t fieldId = VID_ELEMENT_LIST_BASE;
   for(int i = 0; i < m_observations.size(); i++, fieldId += 32)
   {
      LinkLayerObservation *o = m_observations.get(i);
      msg->setField(fieldId, static_cast<int16_t>(o->source));
      msg->setField(fieldId + 1, static_cast<int16_t>(o->protocol));
      msg->setField(fieldId + 2, o->isPtToPt);
      msg->setField(fieldId + 3, o->localPort);
      msg->setField(fieldId + 4, o->localPortName);
      msg->setField(fieldId + 5, o->remoteChassisIdSubtype);
      msg->setField(fieldId + 6, o->getRemoteChassisIdAsText());
      msg->setField(fieldId + 7, o->remotePortIdSubtype);
      msg->setField(fieldId + 8, o->getRemotePortIdAsText());
      msg->setField(fieldId + 9, o->remotePortNumber);
      msg->setField(fieldId + 10, o->remotePortName);
      msg->setField(fieldId + 11, o->remoteSystemName);
      msg->setField(fieldId + 12, o->remoteSystemDescription);
      msg->setField(fieldId + 13, o->remoteIpAddress);
      msg->setField(fieldId + 14, o->remoteMacAddress);
      msg->setField(fieldId + 15, o->localIfIndex);
      shared_ptr<Interface> localInterface = (o->localIfIndex != 0) ? owner.findInterfaceByIndex(o->localIfIndex) : shared_ptr<Interface>();
      msg->setField(fieldId + 16, (localInterface != nullptr) ? localInterface->getId() : 0);
      msg->setField(fieldId + 17, o->remoteObjectId);
      msg->setField(fieldId + 18, o->remoteIfIndex);
      shared_ptr<Interface> remoteInterface = GetRemoteInterface(FindObjectById(o->remoteObjectId), o->remoteIfIndex);
      msg->setField(fieldId + 19, (remoteInterface != nullptr) ? remoteInterface->getId() : 0);
      msg->setField(fieldId + 20, isSelected(*o));
   }
}

/**
 * Create JSON representation of neighbor record with given index. Empty values are omitted. Resolved remote object
 * is included only if given user has read access to it.
 */
json_t *LinkLayerNeighbors::observationToJson(int index, const Node& owner, uint32_t userId) const
{
   LinkLayerObservation *o = m_observations.get(index);
   if (o == nullptr)
      return json_null();

   json_t *json = json_object();
   json_object_set_new(json, "source", json_string_w(GetLinkLayerDataSourceName(o->source)));
   json_object_set_new(json, "protocol", json_string_w(GetLinkLayerProtocolName(o->protocol)));
   json_object_set_new(json, "pointToPoint", json_boolean(o->isPtToPt));
   json_object_set_new(json, "selected", json_boolean(isSelected(*o)));

   json_object_set_new(json, "localPort", json_integer(o->localPort));
   if (!o->localPortName.isEmpty())
      json_object_set_new(json, "localPortName", json_string_w(o->localPortName));
   if (o->localIfIndex != 0)
   {
      json_object_set_new(json, "localIfIndex", json_integer(o->localIfIndex));
      shared_ptr<Interface> localInterface = owner.findInterfaceByIndex(o->localIfIndex);
      if (localInterface != nullptr)
      {
         json_object_set_new(json, "localInterfaceId", json_integer(localInterface->getId()));
         json_object_set_new(json, "localInterfaceName", json_string_w(localInterface->getName()));
      }
   }

   if (o->remoteChassisIdLength > 0)
   {
      json_object_set_new(json, "remoteChassisIdSubtype", json_string_w((o->source == LinkLayerDataSource::STP) ? L"bridgeId" : ChassisIdSubtypeAsText(o->remoteChassisIdSubtype)));
      json_object_set_new(json, "remoteChassisId", json_string_w(o->getRemoteChassisIdAsText()));
   }
   if (o->remotePortIdLength > 0)
   {
      json_object_set_new(json, "remotePortIdSubtype", json_string_w(PortIdSubtypeAsText(o->remotePortIdSubtype)));
      json_object_set_new(json, "remotePortId", json_string_w(o->getRemotePortIdAsText()));
   }
   if (o->remotePortNumber != 0)
      json_object_set_new(json, "remotePortNumber", json_integer(o->remotePortNumber));
   if (!o->remotePortName.isEmpty())
      json_object_set_new(json, "remotePortName", json_string_w(o->remotePortName));
   if (!o->remoteSystemName.isEmpty())
      json_object_set_new(json, "remoteSystemName", json_string_w(o->remoteSystemName));
   if (!o->remoteSystemDescription.isEmpty())
      json_object_set_new(json, "remoteSystemDescription", json_string_w(o->remoteSystemDescription));
   if (o->remoteIpAddress.isValid())
      json_object_set_new(json, "remoteIpAddress", json_string_w(o->remoteIpAddress.toString()));
   if (o->remoteMacAddress.isValid())
      json_object_set_new(json, "remoteMacAddress", o->remoteMacAddress.toJson());

   shared_ptr<NetObj> remoteObject = (o->remoteObjectId != 0) ? FindObjectById(o->remoteObjectId) : shared_ptr<NetObj>();
   if ((remoteObject != nullptr) && remoteObject->checkAccessRights(userId, OBJECT_ACCESS_READ))
   {
      json_object_set_new(json, "remoteObjectId", json_integer(o->remoteObjectId));
      json_object_set_new(json, "remoteObjectName", json_string_w(remoteObject->getName()));
      json_object_set_new(json, "remoteObjectClass", json_string(NetObj::getObjectClassNameA(remoteObject->getObjectClass())));
      if (o->remoteIfIndex != 0)
      {
         json_object_set_new(json, "remoteIfIndex", json_integer(o->remoteIfIndex));
         shared_ptr<Interface> remoteInterface = GetRemoteInterface(remoteObject, o->remoteIfIndex);
         if (remoteInterface != nullptr)
         {
            json_object_set_new(json, "remoteInterfaceId", json_integer(remoteInterface->getId()));
            json_object_set_new(json, "remoteInterfaceName", json_string_w(remoteInterface->getName()));
         }
      }
   }
   return json;
}
