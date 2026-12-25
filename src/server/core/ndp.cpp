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
** File: ndp.cpp
**
**/

#include "nxcore.h"

/**
 * Read remote slot and port from s5EnMsTopNmmEosTable. Returns slot in high 16 bits and port in low 16 bits.
 */
static uint32_t ReadRemoteSlotAndPort(const SNMP_ObjectId& oid, SNMP_Transport *transport)
{
	// Read data from appropriate entry in s5EnMsTopNmmEosTable
	uint32_t eosEntryOID[64];
	if (oid.length() > sizeof(eosEntryOID) / sizeof(uint32_t))
		return 0;
	memcpy(eosEntryOID, oid.value(), oid.length() * sizeof(uint32_t));
	eosEntryOID[11] = 3;
	eosEntryOID[12] = 1;
	eosEntryOID[13] = 1;

   SNMP_PDU request(SNMP_GET_REQUEST, SnmpNewRequestId(), transport->getSnmpVersion());
	request.bindVariable(new SNMP_Variable(eosEntryOID, oid.length()));

	uint32_t result = 0;
	SNMP_PDU *response = nullptr;
   uint32_t rcc = transport->doRequest(&request, &response);
	if ((rcc == SNMP_ERR_SUCCESS) && (response->getNumVariables() > 0) && (response->getVariable(0)->getType() == ASN_OCTET_STRING))
   {
		BYTE eosEntry[128];
		response->getVariable(0)->getRawValue(eosEntry, 128);
		result = (static_cast<uint32_t>(eosEntry[7]) << 16) | static_cast<uint32_t>(eosEntry[8]);	// Slot in byte 7 and port in byte 8
	}
	delete response;
	return result;
}

/**
 * Context for NDP topology table walk
 */
struct NDPWalkContext
{
   Node *node;
   LinkLayerNeighbors *nbs;
};

/**
 * Topology table walker's callback for NDP topology table
 */
static uint32_t NDPTopoHandler(SNMP_Variable *var, SNMP_Transport *transport, NDPWalkContext *context)
{
   const SNMP_ObjectId& oid = var->getName();
   if (oid.length() < 16)
      return SNMP_ERR_SUCCESS;

   // Entries indexed by slot, port, IP address, and segment ID
   uint32_t slot = oid.getElement(14);
   uint32_t port = oid.getElement(15);

   // Table always contains record with slot=0 and port=0 which
   // represents local chassis. We should ignore this record.
   if ((slot == 0) && (port == 0))
      return SNMP_ERR_SUCCESS;

   uint32_t remoteIp = 0;
   var->getRawValue(reinterpret_cast<BYTE*>(&remoteIp), sizeof(uint32_t));

   auto observation = new LinkLayerObservation(LinkLayerDataSource::NDP, LL_PROTO_NDP);
   observation->localPort = (slot << 16) | port;
   observation->remoteIpAddress = InetAddress(ntohl(remoteIp));
   observation->remotePortNumber = ReadRemoteSlotAndPort(oid, transport);
   context->nbs->addObservation(observation);

   TCHAR ipAddrText[64];
   nxlog_debug_tag(DEBUG_TAG_TOPO_NDP, 6, _T("NDP(%s [%u]): found peer at %u.%u IP address %s remote slot/port %u.%u"), context->node->getName(), context->node->getId(),
         slot, port, observation->remoteIpAddress.toString(ipAddrText), observation->remotePortNumber >> 16, observation->remotePortNumber & 0xFFFF);
   return SNMP_ERR_SUCCESS;
}

/**
 * Add NDP-discovered neighbors
 */
void AddNDPNeighbors(Node *node, LinkLayerNeighbors *nbs)
{
	if (!(node->getCapabilities() & NC_IS_NDP))
		return;

	nxlog_debug_tag(DEBUG_TAG_TOPO_NDP, 5, _T("NDP: collecting topology information for node %s [%u]"), node->getName(), node->getId());
	NDPWalkContext context = { node, nbs };
	node->callSnmpEnumerate(_T(".1.3.6.1.4.1.45.1.6.13.2.1.1.3"), NDPTopoHandler, &context);
	nxlog_debug_tag(DEBUG_TAG_TOPO_NDP, 5, _T("NDP: finished collecting topology information for node %s [%u]"), node->getName(), node->getId());
}

/**
 * Resolve NDP neighbor to objects
 */
void ResolveNDPNeighbor(Node *node, LinkLayerObservation *observation)
{
   TCHAR ipAddrText[64];
	shared_ptr<Node> remoteNode = FindNodeByIP(node->getZoneUIN(), observation->remoteIpAddress);
	if (remoteNode == nullptr)
	{
		nxlog_debug_tag(DEBUG_TAG_TOPO_NDP, 6, _T("NDP(%s [%u]): node object for IP %s not found"), node->getName(), node->getId(), observation->remoteIpAddress.toString(ipAddrText));
		return;
	}
	observation->remoteObjectId = remoteNode->getId();

	shared_ptr<Interface> ifLocal = node->findInterfaceByLocation(InterfacePhysicalLocation(0, observation->localPort >> 16, 0, observation->localPort & 0xFFFF));
	nxlog_debug_tag(DEBUG_TAG_TOPO_NDP, 6, _T("NDP(%s [%u]): remote node is %s [%u], local interface object \"%s\""), node->getName(), node->getId(),
	          remoteNode->getName(), remoteNode->getId(), (ifLocal != nullptr) ? ifLocal->getName() : _T("(null)"));
	if (ifLocal == nullptr)
	   return;
	observation->localIfIndex = ifLocal->getIfIndex();

	if (observation->remotePortNumber != 0)
	{
		shared_ptr<Interface> ifRemote = remoteNode->findInterfaceByLocation(InterfacePhysicalLocation(0, observation->remotePortNumber >> 16, 0, observation->remotePortNumber & 0xFFFF));
		if (ifRemote != nullptr)
			observation->remoteIfIndex = ifRemote->getIfIndex();
	}
}
