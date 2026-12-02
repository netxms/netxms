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
** File: stp.cpp
**
**/

#include "nxcore.h"

#define DEBUG_TAG _T("topology.stp")

/**
 * Spanning tree state as text
 */
const wchar_t NXCORE_EXPORTABLE *STPPortStateToText(SpanningTreePortState state)
{
   static const wchar_t *stpStateText[] =
   {
      L"UNKNOWN",
      L"DISABLED",
      L"BLOCKING",
      L"LISTENING",
      L"LEARNING",
      L"FORWARDING",
      L"BROKEN"
   };
   int index = static_cast<int>(state);
   return (index <= static_cast<int>(SpanningTreePortState::BROKEN)) && (index >= 0) ? stpStateText[index] : stpStateText[0];
}


/**
 * Context for STP port table walk
 */
struct STPWalkContext
{
   Node *node;
   LinkLayerNeighbors *nbs;
};

/**
 * STP port table walker's callback
 */
static uint32_t STPPortListHandler(SNMP_Variable *var, SNMP_Transport *transport, STPWalkContext *context)
{
	int state = var->getValueAsInt();
	if ((state != 2) && (state != 5))
		return SNMP_ERR_SUCCESS;  // port state not "blocked" or "forwarding"

	uint32_t oid[64];
   size_t oidLen = MIN(var->getName().length(), static_cast<size_t>(64));
   memcpy(oid, var->getName().value(), oidLen * sizeof(uint32_t));
   if (oidLen < 12)
      return SNMP_ERR_SUCCESS;

   Node *node = context->node;

   // Get designated bridge and designated port for this port
   SNMP_PDU request(SNMP_GET_REQUEST, SnmpNewRequestId(), transport->getSnmpVersion());

   oid[10] = 8;   // dot1dStpPortDesignatedBridge
   request.bindVariable(new SNMP_Variable(oid, oidLen));

   oid[10] = 9;   // dot1dStpPortDesignatedPort
   request.bindVariable(new SNMP_Variable(oid, oidLen));

	SNMP_PDU *response = nullptr;
   uint32_t rcc = transport->doRequest(&request, &response);
	if (rcc != SNMP_ERR_SUCCESS)
	{
      nxlog_debug_tag(DEBUG_TAG, 6, _T("SNMP failure reading additional STP data for node %s [%u]"), node->getName(), node->getId());
      return SNMP_ERR_SUCCESS;
	}

   if (response->getNumVariables() >= 2)
   {
      BYTE designatedBridge[16], designatedPort[4];
      size_t dblen = response->getVariable(0)->getRawValue(designatedBridge, 16);
      size_t dplen = response->getVariable(1)->getRawValue(designatedPort, 4);

      if ((dblen >= 8) && (dplen >= 2) &&
               memcmp(designatedBridge, "\x00\x00\x00\x00\x00\x00\x00\x00", 8) &&
               memcmp(designatedPort, "\x00\x00", 2))
      {
         // Designated port ID is two octets: port priority followed by port number. Port number occupies
         // low 12 bits (802.1t; on legacy 802.1D devices priority takes the whole first octet and port
         // number is below 256, so the same masking applies).
         uint32_t designatedPortNumber = (static_cast<uint32_t>(designatedPort[0] & 0x0F) << 8) | designatedPort[1];

         // Skip ports for which the local node itself is the designated bridge for its own port - such a
         // port is the designated port for its own segment, not an uplink. Both halves of that test are
         // required: bridge ID alone is not sufficient because MC-LAG / V-STP implementations share a
         // single bridge ID across the pair (read via driver in addition to dot1dBaseBridgeAddress), and
         // on the chassis that does not own that ID it also appears on genuine uplinks toward the peer.
         if (node->matchBridgeId(&designatedBridge[2]) && (designatedPortNumber == oid[11]))
         {
            nxlog_debug_tag(DEBUG_TAG, 6, _T("Designated STP bridge for node %s [%u] port %u is the node itself"),
                  node->getName(), node->getId(), oid[11]);
         }
         else
         {
            auto observation = new LinkLayerObservation(LinkLayerDataSource::STP, LL_PROTO_STP);
            observation->localPort = oid[11];
            observation->setRemoteChassisId(0, designatedBridge, 8);
            observation->remoteMacAddress = MacAddress(&designatedBridge[2], MAC_ADDR_LENGTH);
            observation->remotePortNumber = designatedPortNumber;
            context->nbs->addObservation(observation);
         }
      }
      else
      {
         nxlog_debug_tag(DEBUG_TAG, 6, _T("Designated bridge or designated port is invalid for port %u on node %s [%u]"), oid[11], node->getName(), node->getId());
      }
   }
	delete response;
	return SNMP_ERR_SUCCESS;
}

/**
 * Add STP-discovered neighbors
 */
void AddSTPNeighbors(Node *node, LinkLayerNeighbors *nbs)
{
	if (!(node->getCapabilities() & NC_IS_STP))
		return;

	nxlog_debug_tag(DEBUG_TAG, 5, _T("Collecting STP topology information for node %s [%u]"), node->getName(), node->getId());
	STPWalkContext context = { node, nbs };
	node->callSnmpEnumerate(_T(".1.3.6.1.2.1.17.2.15.1.3"), STPPortListHandler, &context);
	nxlog_debug_tag(DEBUG_TAG, 5, _T("Finished collecting STP topology information for node %s [%u]"), node->getName(), node->getId());
}

/**
 * Resolve STP neighbor to objects
 */
void ResolveSTPNeighbor(Node *node, LinkLayerObservation *observation)
{
   // Usually bridge ID is a MAC address of one of bridge interfaces
   // If this will not work, try to find bridge by bridge ID value
   shared_ptr<Node> bridge = FindNodeByMAC(&observation->remoteChassisId[2]);
   if (bridge == nullptr)
      bridge = FindNodeByBridgeId(&observation->remoteChassisId[2]);
   if ((bridge == nullptr) || (bridge->getId() == node->getId()))
      return;

   nxlog_debug_tag(DEBUG_TAG, 6, _T("Found designated STP bridge %s [%u] for node %s [%u] port %u"),
         bridge->getName(), bridge->getId(), node->getName(), node->getId(), observation->localPort);
   observation->remoteObjectId = bridge->getId();

   shared_ptr<Interface> ifLocal = node->findBridgePort(observation->localPort);
   if (ifLocal == nullptr)
   {
      nxlog_debug_tag(DEBUG_TAG, 6, _T("Bridge port number %u is invalid for node %s [%u]"), observation->localPort, node->getName(), node->getId());
      return;
   }
   nxlog_debug_tag(DEBUG_TAG, 6, _T("Found local port %s [%u] for node %s [%u]"), ifLocal->getName(), ifLocal->getId(), node->getName(), node->getId());
   observation->localIfIndex = ifLocal->getIfIndex();

   shared_ptr<Interface> ifRemote = bridge->findBridgePort(observation->remotePortNumber);
   if (ifRemote != nullptr)
   {
      nxlog_debug_tag(DEBUG_TAG, 6, _T("Found remote port %s [%u] on node %s [%u]"), ifRemote->getName(), ifRemote->getId(), bridge->getName(), bridge->getId());
      observation->remoteIfIndex = ifRemote->getIfIndex();
   }
   else
   {
      nxlog_debug_tag(DEBUG_TAG, 6, _T("Bridge port number %u is invalid for node %s [%u]"), observation->remotePortNumber, bridge->getName(), bridge->getId());
   }
}
