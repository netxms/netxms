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
** File: session_topology.cpp
**
**/

#include "nxcore.h"
#include <nxcore_discovery.h>
#include <netxms_maps.h>
#include <traffic-connector.h>

void StartManualActiveDiscovery(ObjectArray<InetAddressListElement> *addressList);

void GetObjectPhysicalLinks(const NetObj *object, uint32_t userId, uint32_t patchPanelId, NXCPMessage *msg);
uint32_t AddPhysicalLink(const NXCPMessage& msg, uint32_t userId);
bool DeletePhysicalLink(uint32_t id, uint32_t userId);

/**
 * Query layer 2 topology from device
 */
void ClientSession::queryL2Topology(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

	shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID));
	if (object != nullptr)
	{
		if (object->checkAccessRights(m_userId, OBJECT_ACCESS_READ))
		{
			if (object->getObjectClass() == OBJECT_NODE)
			{
            bool useL1Topology = request.getFieldAsBoolean(VID_USE_L1_TOPOLOGY);
            int radius = request.getFieldAsInt32(VID_DISCOVERY_RADIUS);
            uint32_t rcc;
			   shared_ptr<NetworkMapObjectList> topology = static_cast<Node&>(*object).getAndUpdateL2Topology(&rcc, radius, useL1Topology);
				if (topology != nullptr)
				{
					response.setField(VID_RCC, RCC_SUCCESS);
					topology->createMessage(&response);
				}
				else
				{
					response.setField(VID_RCC, rcc);
				}
			}
			else
			{
				response.setField(VID_RCC, RCC_INCOMPATIBLE_OPERATION);
			}
		}
		else
		{
			response.setField(VID_RCC, RCC_ACCESS_DENIED);
		}
	}
	else
	{
		response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
	}

	sendMessage(response);
}

/**
 * Query IP topology from device
 */
void ClientSession::queryIPTopology(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID));
   if (object != nullptr)
   {
      if (object->checkAccessRights(m_userId, OBJECT_ACCESS_READ))
      {
         if (object->getObjectClass() == OBJECT_NODE)
         {
            int radius = request.getFieldAsInt32(VID_DISCOVERY_RADIUS);
            unique_ptr<NetworkMapObjectList> topology = BuildIPTopology(static_pointer_cast<Node>(object), nullptr, radius, true);
            response.setField(VID_RCC, RCC_SUCCESS);
            topology->createMessage(&response);
         }
         else
         {
            response.setField(VID_RCC, RCC_INCOMPATIBLE_OPERATION);
         }
      }
      else
      {
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   sendMessage(response);
}

/**
 * Query object internal connection topology
 */
void ClientSession::queryInternalCommunicationTopology(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID));
   if (object != nullptr)
   {
      if (object->checkAccessRights(m_userId, OBJECT_ACCESS_READ))
      {
         shared_ptr<NetworkMapObjectList> topology;
         if (object->isDataCollectionTarget())
         {
            topology = static_cast<DataCollectionTarget&>(*object).buildInternalCommunicationTopology();
         }

         if (topology != nullptr)
         {
            response.setField(VID_RCC, RCC_SUCCESS);
            topology->createMessage(&response);
         }
         else
         {
            response.setField(VID_RCC, RCC_INCOMPATIBLE_OPERATION);
         }
      }
      else
      {
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   sendMessage(response);
}

/**
 * Query OSPF topology from device
 */
void ClientSession::queryOSPFTopology(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID));
   if (object != nullptr)
   {
      if (object->checkAccessRights(m_userId, OBJECT_ACCESS_READ))
      {
         if (object->getObjectClass() == OBJECT_NODE)
         {
            unique_ptr<NetworkMapObjectList> topology = BuildOSPFTopology(static_pointer_cast<Node>(object), nullptr, -1);
            if (topology != nullptr)
            {
               response.setField(VID_RCC, RCC_SUCCESS);
               topology->createMessage(&response);
            }
            else
            {
               response.setField(VID_RCC, RCC_INTERNAL_ERROR);
            }
         }
         else
         {
            response.setField(VID_RCC, RCC_INCOMPATIBLE_OPERATION);
         }
      }
      else
      {
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   sendMessage(response);
}

/**
 * Get list of dependent nodes
 */
void ClientSession::getDependentNodes(const NXCPMessage& request)
{
   NXCPMessage msg(CMD_REQUEST_COMPLETED, request.getId());

   shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(VID_NODE_ID));
   if (object != nullptr)
   {
      if (object->checkAccessRights(m_userId, OBJECT_ACCESS_READ))
      {
         if (object->getObjectClass() == OBJECT_NODE)
         {
            unique_ptr<StructArray<DependentNode>> dependencies = GetNodeDependencies(object->getId());
            msg.setField(VID_NUM_ELEMENTS, dependencies->size());
            UINT32 fieldId = VID_ELEMENT_LIST_BASE;
            for(int i = 0; i < dependencies->size(); i++)
            {
               msg.setField(fieldId++, dependencies->get(i)->nodeId);
               msg.setField(fieldId++, dependencies->get(i)->dependencyType);
               fieldId += 8;
            }
            msg.setField(VID_RCC, RCC_SUCCESS);
         }
         else
         {
            msg.setField(VID_RCC, RCC_INCOMPATIBLE_OPERATION);
         }
      }
      else
      {
         msg.setField(VID_RCC, RCC_ACCESS_DENIED);
      }
   }
   else
   {
      msg.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   sendMessage(&msg);
}

/**
 * Find connection point for the node
 */
void ClientSession::findNodeConnection(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

	uint32_t objectId = request.getFieldAsUInt32(VID_OBJECT_ID);
	shared_ptr<NetObj> object = FindObjectById(objectId);
	if ((object != nullptr) && !object->isDeleted())
	{
		if (object->checkAccessRights(m_userId, OBJECT_ACCESS_READ))
		{
			debugPrintf(5, _T("findNodeConnection: objectId=%d class=%d name=\"%s\""), objectId, object->getObjectClass(), object->getName());
			shared_ptr<NetObj> cp;
			uint32_t localNodeId, localIfId;
			BYTE localMacAddr[MAC_ADDR_LENGTH];
			int type = 0;
			if (object->getObjectClass() == OBJECT_NODE)
			{
				localNodeId = objectId;
				cp = static_cast<Node&>(*object).findConnectionPoint(&localIfId, localMacAddr, &type);
				response.setField(VID_RCC, RCC_SUCCESS);
			}
			else if (object->getObjectClass() == OBJECT_INTERFACE)
			{
				localNodeId = static_cast<Interface&>(*object).getParentNodeId();
				localIfId = objectId;
				memcpy(localMacAddr, static_cast<Interface&>(*object).getMacAddress().value(), MAC_ADDR_LENGTH);
				cp = FindInterfaceConnectionPoint(MacAddress(localMacAddr, MAC_ADDR_LENGTH), &type);
				response.setField(VID_RCC, RCC_SUCCESS);
			}
         else if (object->getObjectClass() == OBJECT_ACCESSPOINT)
			{
				localNodeId = 0;
				localIfId = 0;
				memcpy(localMacAddr, static_cast<AccessPoint&>(*object).getMacAddress().value(), MAC_ADDR_LENGTH);
				cp = FindInterfaceConnectionPoint(MacAddress(localMacAddr, MAC_ADDR_LENGTH), &type);
				response.setField(VID_RCC, RCC_SUCCESS);
			}
			else
			{
				response.setField(VID_RCC, RCC_INCOMPATIBLE_OPERATION);
			}

			if (cp != nullptr)
         {
            debugPrintf(5, _T("findNodeConnection: cp=%s [%u] type=%d"), cp->getName(), cp->getId(), type);
            shared_ptr<Node> node;
            if (cp->getObjectClass() == OBJECT_INTERFACE)
               node = static_cast<Interface&>(*cp).getParentNode();
            if (node != nullptr)
            {
               response.setField(VID_OBJECT_ID, node->getId());
				   response.setField(VID_INTERFACE_ID, cp->getId());
               response.setField(VID_IF_INDEX, (cp->getObjectClass() == OBJECT_INTERFACE) ? static_cast<Interface&>(*cp).getIfIndex() : (UINT32)0);
				   response.setField(VID_LOCAL_NODE_ID, localNodeId);
				   response.setField(VID_LOCAL_INTERFACE_ID, localIfId);
				   response.setField(VID_MAC_ADDR, localMacAddr, MAC_ADDR_LENGTH);
				   response.setField(VID_CONNECTION_TYPE, static_cast<uint16_t>(type));
               if (cp->getObjectClass() == OBJECT_INTERFACE)
                  debugPrintf(5, _T("findNodeConnection: nodeId=%u ifId=%u ifName=%s ifIndex=%u"), node->getId(), cp->getId(), cp->getName(), static_cast<Interface&>(*cp).getIfIndex());
               else
                  debugPrintf(5, _T("findNodeConnection: nodeId=%u apId=%u apName=%s"), node->getId(), cp->getId(), cp->getName());
            }
            else
            {
               debugPrintf(5, _T("findNodeConnection: cp=(null)"));
      			response.setField(VID_RCC, RCC_INTERNAL_ERROR);
            }
			}
		}
		else
		{
			response.setField(VID_RCC, RCC_ACCESS_DENIED);
		}
	}
	else
	{
		response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
	}

	sendMessage(&response);
}

/**
 * Find nodes and/or connection ports for given MAC address pattern
 */
void ClientSession::findMacAddress(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   if (!checkSystemAccessRights(SYSTEM_ACCESS_SEARCH_NETWORK))
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
      sendMessage(response);
      return;
   }

   BYTE macPattern[MAC_ADDR_LENGTH];
   size_t macPatternSize = request.getFieldAsBinary(VID_MAC_ADDR, macPattern, MAC_ADDR_LENGTH);
   int searchLimit = request.getFieldAsInt32(VID_MAX_RECORDS);

   ObjectArray<MacAddressInfo> icpl(0, 16, Ownership::True);
   FindMacAddresses(macPattern, macPatternSize, &icpl, searchLimit);

   response.setField(VID_RCC, RCC_SUCCESS);

   if (icpl.isEmpty())
   {
      response.setField(VID_NUM_ELEMENTS, 0);
   }
   else
   {
      response.setField(VID_NUM_ELEMENTS, icpl.size());
      uint32_t base = VID_ELEMENT_LIST_BASE;
      for (int i = 0; i < icpl.size(); i++)
      {
         icpl.get(i)->fillMessage(&response, base);
         base += 10;
      }
   }

   sendMessage(response);
}

/**
 * Find connection port for given IP address
 */
void ClientSession::findIpAddress(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   if (!checkSystemAccessRights(SYSTEM_ACCESS_SEARCH_NETWORK))
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
      sendMessage(response);
      return;
   }

   TCHAR ipAddrText[64];
	response.setField(VID_RCC, RCC_SUCCESS);

	MacAddress macAddr;
	bool found = false;
	int32_t zoneUIN = request.getFieldAsUInt32(VID_ZONE_UIN);
	InetAddress ipAddr = request.getFieldAsInetAddress(VID_IP_ADDRESS);
	shared_ptr<Interface> iface = FindInterfaceByIP(zoneUIN, ipAddr);
	if ((iface != nullptr) && iface->getMacAddress().isValid())
	{
		macAddr = iface->getMacAddress();
		found = true;
		debugPrintf(5, _T("findIpAddress(%s): endpoint iface=%s"), ipAddr.toString(ipAddrText), iface->getName());
	}
	else
	{
		// no interface object with this IP or MAC address not known, try to find it in ARP caches
		debugPrintf(5, _T("findIpAddress(%s): interface not found, looking in ARP cache"), ipAddr.toString(ipAddrText));
		shared_ptr<Subnet> subnet = FindSubnetForNode(zoneUIN, ipAddr);
		if (subnet != nullptr)
		{
			debugPrintf(5, _T("findIpAddress(%s): found subnet %s"), ipAddrText, subnet->getName());
			macAddr = subnet->findMacAddress(ipAddr);
			found = macAddr.isValid();
		}
		else
		{
			debugPrintf(5, _T("findIpAddress(%s): subnet not found"), ipAddrText);
		}
	}

	// Find switch port
	if (found)
	{
		int type;
		shared_ptr<NetObj> cp = FindInterfaceConnectionPoint(macAddr, &type);
		if (cp != nullptr)
		{
			uint32_t localNodeId, localIfId;
			shared_ptr<Interface> localIf = (iface != nullptr) ? iface : FindInterfaceByMAC(macAddr);
			if (localIf != nullptr)
			{
				localIfId = localIf->getId();
				localNodeId = localIf->getParentNodeId();
			}
			else
			{
				localIfId = 0;
				localNodeId = 0;
			}

         shared_ptr<Node> node;
         if (cp->getObjectClass() == OBJECT_INTERFACE)
            node = static_cast<Interface&>(*cp).getParentNode();
         if (node != nullptr)
         {
		      response.setField(VID_OBJECT_ID, node->getId());
			   response.setField(VID_INTERFACE_ID, cp->getId());
            response.setField(VID_IF_INDEX, (cp->getObjectClass() == OBJECT_INTERFACE) ? static_cast<Interface&>(*cp).getIfIndex() : (UINT32)0);
			   response.setField(VID_LOCAL_NODE_ID, localNodeId);
			   response.setField(VID_LOCAL_INTERFACE_ID, localIfId);
			   response.setField(VID_MAC_ADDR, macAddr);
			   response.setField(VID_IP_ADDRESS, ipAddr);
			   response.setField(VID_CONNECTION_TYPE, (UINT16)type);
            if (cp->getObjectClass() == OBJECT_INTERFACE)
            {
               debugPrintf(5, _T("findIpAddress(%s): nodeId=%u ifId=%u ifName=%s ifIndex=%u"), ipAddr.toString(ipAddrText),
                        node->getId(), cp->getId(), cp->getName(), static_cast<Interface&>(*cp).getIfIndex());
            }
            else
            {
               debugPrintf(5, _T("findIpAddress(%s): nodeId=%u apId=%u apName=%s"), ipAddr.toString(ipAddrText), node->getId(), cp->getId(), cp->getName());
            }
         }
		}
		else if (iface != nullptr)
		{
		   // Connection not found but node with given IP address registered in the system
         response.setField(VID_CONNECTION_TYPE, (UINT16)CP_TYPE_UNKNOWN);
         response.setField(VID_MAC_ADDR, macAddr);
         response.setField(VID_IP_ADDRESS, ipAddr);
         response.setField(VID_LOCAL_NODE_ID, iface->getParentNodeId());
         response.setField(VID_LOCAL_INTERFACE_ID, iface->getId());
		}
	}
   else if (iface != nullptr)
   {
      // Connection not found but node with given IP address registered in the system
      response.setField(VID_CONNECTION_TYPE, (UINT16)CP_TYPE_UNKNOWN);
      response.setField(VID_IP_ADDRESS, ipAddr);
      response.setField(VID_LOCAL_NODE_ID, iface->getParentNodeId());
      response.setField(VID_LOCAL_INTERFACE_ID, iface->getId());
   }

	sendMessage(response);
}

/**
 * Find nodes by hostname
 */
void ClientSession::findHostname(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   response.setField(VID_RCC, RCC_SUCCESS);

   int32_t zoneUIN = request.getFieldAsUInt32(VID_ZONE_UIN);
   TCHAR hostname[MAX_DNS_NAME];
   request.getFieldAsString(VID_HOSTNAME, hostname, MAX_DNS_NAME);

   unique_ptr<SharedObjectArray<NetObj>> nodes = FindNodesByHostname(zoneUIN, hostname);

   int count = 0;
   uint32_t fieldId = VID_ELEMENT_LIST_BASE;
   for(int i = 0; i < nodes->size(); i++)
   {
      NetObj *node = nodes->get(i);
      if (!node->checkAccessRights(m_userId, OBJECT_ACCESS_READ))
         continue;
      response.setField(fieldId++, node->getId());
      count++;
   }
   response.setField(VID_NUM_ELEMENTS, count);

   sendMessage(response);
}

/**
 * Get VLANs configured on device
 */
void ClientSession::getVlans(const NXCPMessage& request)
{
	NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

	shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID));
	if (object != nullptr)
	{
		if (object->checkAccessRights(m_userId, OBJECT_ACCESS_READ))
		{
			if (object->getObjectClass() == OBJECT_NODE)
			{
				shared_ptr<VlanList> vlans = static_cast<Node&>(*object).getVlans();
				if (vlans != nullptr)
				{
					vlans->fillMessage(&response);
					response.setField(VID_RCC, RCC_SUCCESS);
		         writeAuditLog(AUDIT_OBJECTS, true, object->getId(), _T("VLAN information read"));
				}
				else
				{
					response.setField(VID_RCC, RCC_RESOURCE_NOT_AVAILABLE);
				}
			}
			else
			{
				response.setField(VID_RCC, RCC_INCOMPATIBLE_OPERATION);
			}
		}
		else
		{
			response.setField(VID_RCC, RCC_ACCESS_DENIED);
			writeAuditLog(AUDIT_OBJECTS, false, object->getId(), _T("Access denied on reading VLAN information"));
		}
	}
	else
	{
		response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
	}

	sendMessage(response);
}

/**
 * Get network path between two nodes
 */
void ClientSession::getNetworkPath(const NXCPMessage& request)
{
	NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

	shared_ptr<NetObj> node1 = FindObjectById(request.getFieldAsUInt32(VID_SOURCE_OBJECT_ID));
	shared_ptr<NetObj> node2 = FindObjectById(request.getFieldAsUInt32(VID_DESTINATION_OBJECT_ID));

	if ((node1 != nullptr) && (node2 != nullptr))
	{
		if (node1->checkAccessRights(m_userId, OBJECT_ACCESS_READ) &&
		    node2->checkAccessRights(m_userId, OBJECT_ACCESS_READ))
		{
			if ((node1->getObjectClass() == OBJECT_NODE) && (node2->getObjectClass() == OBJECT_NODE))
			{
				shared_ptr<NetworkPath> path = TraceRoute(static_pointer_cast<Node>(node1), static_pointer_cast<Node>(node2));
				if (path != nullptr)
				{
					response.setField(VID_RCC, RCC_SUCCESS);
					path->fillMessage(&response);
				}
				else
				{
					response.setField(VID_RCC, RCC_INTERNAL_ERROR);
				}
			}
			else
			{
				response.setField(VID_RCC, RCC_INCOMPATIBLE_OPERATION);
			}
		}
		else
		{
			response.setField(VID_RCC, RCC_ACCESS_DENIED);
		}
	}
	else
	{
		response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
	}

	sendMessage(response);
}

/**
 * Get L2 network path between two nodes
 */
void ClientSession::getL2NetworkPath(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   shared_ptr<NetObj> node1 = FindObjectById(request.getFieldAsUInt32(VID_SOURCE_OBJECT_ID));
   shared_ptr<NetObj> node2 = FindObjectById(request.getFieldAsUInt32(VID_DESTINATION_OBJECT_ID));

   if ((node1 != nullptr) && (node2 != nullptr))
   {
      if (node1->checkAccessRights(m_userId, OBJECT_ACCESS_READ) &&
          node2->checkAccessRights(m_userId, OBJECT_ACCESS_READ))
      {
         if ((node1->getObjectClass() == OBJECT_NODE) && (node2->getObjectClass() == OBJECT_NODE))
         {
            shared_ptr<NetworkPath> path = TraceL2Path(static_pointer_cast<Node>(node1), static_pointer_cast<Node>(node2));
            if (path != nullptr)
            {
               response.setField(VID_RCC, RCC_SUCCESS);
               path->fillMessage(&response);
            }
            else
            {
               response.setField(VID_RCC, RCC_INTERNAL_ERROR);
            }
         }
         else
         {
            response.setField(VID_RCC, RCC_INCOMPATIBLE_OPERATION);
         }
      }
      else
      {
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   sendMessage(response);
}

/**
 * Get list of wireless stations registered on controller
 */
void ClientSession::getWirelessStations(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

	shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID), { OBJECT_NODE, OBJECT_ACCESSPOINT });
   if (object != nullptr)
   {
      if (object->checkAccessRights(m_userId, OBJECT_ACCESS_READ))
      {
         if (object->getObjectClass() == OBJECT_ACCESSPOINT)
         {
            if (static_cast<AccessPoint&>(*object).writeWsListToMessage(&response))
            {
               response.setField(VID_RCC, RCC_SUCCESS);
            }
            else
            {
               response.setField(VID_RCC, RCC_CONTROLLER_UNAVAILABLE);
            }
         }
         else if (object->getObjectClass() == OBJECT_NODE)
         {
            if (static_cast<Node&>(*object).isWirelessAccessPoint() || static_cast<Node&>(*object).isWirelessController())
            {
               static_cast<Node&>(*object).writeWsListToMessage(&response);
               response.setField(VID_RCC, RCC_SUCCESS);
            }
            else
            {
               response.setField(VID_RCC, RCC_INCOMPATIBLE_OPERATION);
            }
         }
         else
         {
            response.setField(VID_RCC, RCC_INCOMPATIBLE_OPERATION);
         }
      }
      else
      {
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
      }
   }
   else  // No object with given ID
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   sendMessage(response);
}

/**
 * Convert data collection error from DHCP information read to RCC
 */
static uint32_t RCCFromDhcpReadError(DataCollectionError e)
{
   switch(e)
   {
      case DCE_SUCCESS:
         return RCC_SUCCESS;
      case DCE_COMM_ERROR:
         return RCC_COMM_FAILURE;
      case DCE_NOT_SUPPORTED:
         return RCC_DCI_NOT_SUPPORTED;
      case DCE_NO_SUCH_INSTANCE:
         return RCC_NO_SUCH_INSTANCE;
      case DCE_ACCESS_DENIED:
         return RCC_ACCESS_DENIED;
      default:
         return RCC_AGENT_ERROR;
   }
}

/**
 * Find DHCP server node for DHCP information request. Sets RCC in response and returns nullptr on failure.
 */
shared_ptr<Node> ClientSession::findDhcpServerNode(const NXCPMessage& request, NXCPMessage *response)
{
   shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID), OBJECT_NODE);
   if (object == nullptr)
   {
      response->setField(VID_RCC, RCC_INVALID_OBJECT_ID);
      return shared_ptr<Node>();
   }
   if (!object->checkAccessRights(m_userId, OBJECT_ACCESS_READ))
   {
      response->setField(VID_RCC, RCC_ACCESS_DENIED);
      return shared_ptr<Node>();
   }
   if (!static_cast<Node&>(*object).isDHCPServer())
   {
      response->setField(VID_RCC, RCC_INCOMPATIBLE_OPERATION);
      return shared_ptr<Node>();
   }
   return static_pointer_cast<Node>(object);
}

/**
 * Get DHCP scopes from DHCP server node
 */
void ClientSession::getDhcpScopes(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   shared_ptr<Node> node = findDhcpServerNode(request, &response);
   if (node != nullptr)
   {
      ObjectArray<DhcpScopeInfo> scopes(0, 32, Ownership::True);
      uint32_t rcc = RCCFromDhcpReadError(node->getDhcpScopes(&scopes));
      if (rcc == RCC_SUCCESS)
      {
         uint32_t fieldId = VID_ELEMENT_LIST_BASE;
         for(int i = 0; i < scopes.size(); i++, fieldId += 20)
            scopes.get(i)->fillMessage(&response, fieldId);
         response.setField(VID_NUM_ELEMENTS, scopes.size());
      }
      response.setField(VID_RCC, rcc);
   }
   sendMessage(response);
}

/**
 * Get DHCP leases from DHCP server node
 */
void ClientSession::getDhcpLeases(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   shared_ptr<Node> node = findDhcpServerNode(request, &response);
   if (node != nullptr)
   {
      // Leases from all scopes are requested by omitting scope ID; empty scope ID is passed on and rejected as non-existing scope
      wchar_t scopeId[256];
      const wchar_t *scopeFilter = nullptr;
      if (request.isFieldExist(VID_SCOPE_ID))
      {
         request.getFieldAsString(VID_SCOPE_ID, scopeId, 256);
         scopeFilter = scopeId;
      }
      ObjectArray<DhcpLeaseInfo> leases(0, 256, Ownership::True);
      uint32_t rcc = RCCFromDhcpReadError(node->getDhcpLeases(scopeFilter, &leases));
      if (rcc == RCC_SUCCESS)
      {
         uint32_t fieldId = VID_ELEMENT_LIST_BASE;
         for(int i = 0; i < leases.size(); i++, fieldId += 20)
            leases.get(i)->fillMessage(&response, fieldId);
         response.setField(VID_NUM_ELEMENTS, leases.size());
      }
      response.setField(VID_RCC, rcc);
   }
   sendMessage(response);
}

/**
 * Get address map for a subnet
 */
void ClientSession::getSubnetAddressMap(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   // Get node id and check object class and access rights
   shared_ptr<NetObj> subnet = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID), OBJECT_SUBNET);
   if (subnet != nullptr)
   {
      if (subnet->checkAccessRights(m_userId, OBJECT_ACCESS_READ))
      {
         int length;
         UINT32 *map = static_cast<Subnet&>(*subnet).buildAddressMap(&length);
			if (map != nullptr)
			{
				response.setField(VID_RCC, RCC_SUCCESS);
            response.setFieldFromInt32Array(VID_ADDRESS_MAP, (UINT32)length, map);
            MemFree(map);
			}
			else
			{
				response.setField(VID_RCC, RCC_INTERNAL_ERROR);
			}
      }
      else
      {
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
      }
   }
   else  // No object with given ID
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   sendMessage(response);
}

/**
 * Get switch forwarding database
 */
void ClientSession::getSwitchForwardingDatabase(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   // Get node id and check object class and access rights
   shared_ptr<NetObj> node = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID), OBJECT_NODE);
   if (node != nullptr)
   {
      if (node->checkAccessRights(m_userId, OBJECT_ACCESS_READ))
      {
         shared_ptr<ForwardingDatabase> fdb = static_cast<Node&>(*node).getSwitchForwardingDatabase();
         if (fdb != nullptr)
         {
            response.setField(VID_RCC, RCC_SUCCESS);
            fdb->fillMessage(&response);
         }
         else
         {
            response.setField(VID_RCC, RCC_NO_FDB);
         }
      }
      else
      {
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
         writeAuditLog(AUDIT_OBJECTS, false, node->getId(), _T("Access denied on reading FDB"));
      }
   }
   else  // No object with given ID
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   // Send response
   sendMessage(&response);
}

/**
 * Get link layer neighbor records of a node
 */
void ClientSession::getLinkLayerNeighbors(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   shared_ptr<NetObj> node = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID), OBJECT_NODE);
   if (node != nullptr)
   {
      if (node->checkAccessRights(m_userId, OBJECT_ACCESS_READ))
      {
         shared_ptr<LinkLayerNeighbors> nbs = static_cast<Node&>(*node).getLinkLayerNeighbors();
         if (nbs != nullptr)
         {
            response.setField(VID_RCC, RCC_SUCCESS);
            nbs->fillMessage(&response, static_cast<Node&>(*node));
         }
         else
         {
            response.setField(VID_RCC, RCC_NO_L2_TOPOLOGY_SUPPORT);
         }
      }
      else
      {
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
         writeAuditLog(AUDIT_OBJECTS, false, node->getId(), L"Access denied on reading link layer neighbors");
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   sendMessage(response);
}

/**
 * Get routing table
 */
void ClientSession::getRoutingTable(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   // Get node id and check object class and access rights
   shared_ptr<NetObj> node = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID), OBJECT_NODE);
   if (node != nullptr)
   {
      if (node->checkAccessRights(m_userId, OBJECT_ACCESS_READ))
      {
         shared_ptr<RoutingTable> rt = static_cast<Node&>(*node).getRoutingTable();
         if (rt != nullptr)
         {
            response.setField(VID_RCC, RCC_SUCCESS);
            response.setField(VID_NUM_ELEMENTS, rt->size());
            uint32_t id = VID_ELEMENT_LIST_BASE;
            for(int i = 0; i < rt->size(); i++)
            {
               const ROUTE *route = rt->get(i);
               response.setField(id++, route->destination);
               response.setField(id++, route->nextHop);
               response.setField(id++, route->ifIndex);
               response.setField(id++, route->routeType);
               response.setField(id++, route->metric);
               response.setField(id++, route->protocol);
               shared_ptr<Interface> iface = static_cast<Node&>(*node).findInterfaceByIndex(route->ifIndex);
               if (iface != nullptr)
               {
                  response.setField(id++, iface->getName());
               }
               else if (route->ifIndex != 0)
               {
                  wchar_t buffer[32];
                  _sntprintf(buffer, 32, L"[%u]", route->ifIndex);
                  response.setField(id++, buffer);
               }
               else
               {
                  response.setField(id++, L"");
               }
               id += 3;
            }
         }
         else
         {
            response.setField(VID_RCC, RCC_NO_ROUTING_TABLE);
         }
      }
      else
      {
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
         WriteAuditLog(AUDIT_OBJECTS, FALSE, m_userId, m_workstation, m_id, node->getId(), L"Access denied on reading routing table");
      }
   }
   else  // No object with given ID
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   sendMessage(response);
}

/**
 * Get ARP cache
 */
void ClientSession::getArpCache(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   // Get node id and check object class and access rights
   shared_ptr<NetObj> node = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID), OBJECT_NODE);
   if (node != nullptr)
   {
      if (node->checkAccessRights(m_userId, OBJECT_ACCESS_READ))
      {
         shared_ptr<ArpCache> arpCache = static_cast<Node&>(*node).getArpCache(request.getFieldAsBoolean(VID_FORCE_RELOAD));
         if (arpCache != nullptr)
         {
            response.setField(VID_RCC, RCC_SUCCESS);

            int size = arpCache->size();
            response.setField(VID_NUM_ELEMENTS, size);
            uint32_t fieldId = VID_ELEMENT_LIST_BASE;
            for(int i = 0; i < size; i++)
            {
               const ArpEntry *e = arpCache->get(i);
               response.setField(fieldId++, e->ipAddr);
               response.setField(fieldId++, e->macAddr);
               response.setField(fieldId++, e->ifIndex);

               shared_ptr<Interface> iface = static_cast<Node&>(*node).findInterfaceByIndex(e->ifIndex);
               response.setField(fieldId++, (iface != nullptr) ? iface->getName() : _T(""));

               shared_ptr<Node> remoteNode = FindNodeByIP(static_cast<Node&>(*node).getZoneUIN(), e->ipAddr);
               if ((remoteNode != nullptr) && remoteNode->checkAccessRights(m_userId, OBJECT_ACCESS_READ))
               {
                  response.setField(fieldId++, remoteNode->getId());
                  response.setField(fieldId++, remoteNode->getName());
               }
               else
               {
                  response.setField(fieldId++, 0);
                  response.setField(fieldId++, _T(""));
               }

               fieldId += 4;
            }
         }
         else
         {
            response.setField(VID_RCC, RCC_NO_ARP_CACHE);
         }
      }
      else
      {
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
         WriteAuditLog(AUDIT_OBJECTS, FALSE, m_userId, m_workstation, m_id, node->getId(), _T("Access denied on reading routing table"));
      }
   }
   else  // No object with given ID
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   sendMessage(response);
}

/**
 * Start active discovery with provided range
 */
void ClientSession::startActiveDiscovery(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   if (m_systemAccessRights & SYSTEM_ACCESS_SCAN_NETWORK)
   {
      int count = request.getFieldAsInt32(VID_NUM_RECORDS);
      if (count > 0)
      {
         UINT32 fieldId = VID_ADDR_LIST_BASE;
         ObjectArray<InetAddressListElement> *addressList = new ObjectArray<InetAddressListElement>(0, 16, Ownership::True);
         StringBuffer ranges;
         for (int i = 0; i < count; i++, fieldId += 10)
         {
            if (ranges.length() > 0)
               ranges.append(_T(", "));
            InetAddressListElement *el = new InetAddressListElement(request, fieldId);
            addressList->add(el);
            ranges.append(el->toString());
         }

         ThreadPoolExecute(g_clientThreadPool, StartManualActiveDiscovery, addressList);
         WriteAuditLog(AUDIT_NETWORK, true, m_userId, m_workstation, m_id, 0, _T("Manual active discovery started for ranges: %s"), (const TCHAR *)ranges);
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
      WriteAuditLog(AUDIT_NETWORK, false, m_userId, m_workstation, m_id, 0, _T("Access denied on manual active discovery"));
   }

   sendMessage(response);
}

/**
 * Interactive network range scan. Validates the request, builds an
 * InteractiveScanContext with an NXCP-streaming emitter, and delegates to
 * ScanNetworkRangeInteractive in the discovery layer. The scan logic itself
 * is transport-agnostic so it can also be driven from the REST API.
 */
void ClientSession::scanNetworkRange(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   if (!(m_systemAccessRights & SYSTEM_ACCESS_SCAN_NETWORK))
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
      writeAuditLog(AUDIT_NETWORK, false, 0, L"Access denied on network range scan");
      sendMessage(response);
      return;
   }

   InetAddressListElement range(request, VID_IP_ADDRESS_LIST_BASE);
   if ((range.getZoneUIN() != 0) && (FindZoneByUIN(range.getZoneUIN()) == nullptr))
   {
      response.setField(VID_RCC, RCC_INVALID_ZONE_ID);
      sendMessage(response);
      return;
   }

   InetAddress start;
   InetAddress end;
   if (range.getType() == InetAddressListElement_RANGE)
   {
      start = range.getBaseAddress();
      end = range.getEndAddress();
   }
   else
   {
      start = range.getBaseAddress().getSubnetAddress();
      end = range.getBaseAddress().getSubnetBroadcast();
   }

   if (!start.isValid() || !end.isValid() || (start.getFamily() != AF_INET) || (end.getFamily() != AF_INET))
   {
      response.setField(VID_RCC, RCC_INVALID_IP_ADDR);
      response.setField(VID_ERROR_TEXT, L"Only IPv4 ranges are supported");
      sendMessage(response);
      return;
   }

   uint32_t startV4 = start.getAddressV4();
   uint32_t endV4 = end.getAddressV4();
   if ((startV4 > endV4) || end.isBroadcast() || start.isAnyLocal())
   {
      response.setField(VID_RCC, RCC_INVALID_ARGUMENT);
      response.setField(VID_ERROR_TEXT, L"Invalid address range");
      sendMessage(response);
      return;
   }

   uint32_t rangeSize = endV4 - startV4 + 1;
   static const uint32_t MAX_SCAN_RANGE = 65536;
   if (rangeSize > MAX_SCAN_RANGE)
   {
      response.setField(VID_RCC, RCC_INVALID_ARGUMENT);
      wchar_t errText[256];
      nx_swprintf(errText, 256, L"Range size %u exceeds maximum of %u addresses", rangeSize, MAX_SCAN_RANGE);
      response.setField(VID_ERROR_TEXT, errText);
      sendMessage(response);
      return;
   }

   InteractiveScanContext context;
   context.startAddress = start;
   context.endAddress = end;
   context.zoneUIN = range.getZoneUIN();
   context.flags = request.getFieldAsUInt32(VID_FLAGS);

   int portCount = request.getFieldAsInt32(VID_NUM_ELEMENTS);
   uint32_t fieldId = VID_ELEMENT_LIST_BASE;
   for(int i = 0; i < portCount; i++)
   {
      uint16_t port = static_cast<uint16_t>(request.getFieldAsUInt32(fieldId++));
      if (port != 0)
         context.tcpPorts.add(port);
   }

   uint32_t requestId = request.getId();
   context.emitter = [this, requestId](const InetAddress& addr, const InteractiveScanRecord& record)
   {
      NXCPMessage msg(CMD_RANGE_SCAN_RESULT, requestId);
      msg.setField(VID_IP_ADDRESS, addr);
      msg.setField(VID_FLAGS, record.protocolFlags);
      if (record.nodeId != 0)
         msg.setField(VID_NODE_ID, record.nodeId);
      if (record.rtt != 0)
         msg.setField(VID_RESPONSE_TIME, record.rtt);
      if (record.agentPort != 0)
         msg.setField(VID_AGENT_PORT, record.agentPort);
      if (record.snmpVersion >= 0)
         msg.setField(VID_SNMP_VERSION, record.snmpVersion);
      if (!record.openTcpPorts.isEmpty())
      {
         msg.setField(VID_NUM_ELEMENTS, record.openTcpPorts.size());
         uint32_t portField = VID_ELEMENT_LIST_BASE;
         for(int i = 0; i < record.openTcpPorts.size(); i++)
            msg.setField(portField++, record.openTcpPorts.get(i));
      }
      sendMessage(msg);
   };
   context.cancelCheck = [this]() { return isTerminated(); };

   uint32_t scanErrorRcc = RCC_SUCCESS;
   context.errorReporter = [&scanErrorRcc](uint32_t rcc) { scanErrorRcc = rcc; };

   IntegerArray<uint32_t> scanWarnings;  // (probe flag, RCC) pairs
   context.warningReporter = [&scanWarnings](uint32_t probe, uint32_t rcc)
   {
      scanWarnings.add(probe);
      scanWarnings.add(rcc);
   };

   writeAuditLog(AUDIT_NETWORK, true, 0,
         L"Network range scan started: %s - %s (zone=%d, %llu addresses, flags=0x%04x, %d TCP ports)",
         start.toString().cstr(), end.toString().cstr(), context.zoneUIN,
         static_cast<unsigned long long>(rangeSize), context.flags, context.tcpPorts.size());
   debugPrintf(4, L"Network range scan %s - %s (zone=%d, %u addresses)", start.toString().cstr(), end.toString().cstr(), context.zoneUIN, rangeSize);

   uint32_t reportedHosts = 0;
   ScanNetworkRangeInteractive(context, &reportedHosts);

   NXCPMessage terminator(CMD_RANGE_SCAN_RESULT, requestId);
   terminator.setEndOfSequence();
   sendMessage(terminator);

   if (scanErrorRcc != RCC_SUCCESS)
   {
      response.setField(VID_RCC, scanErrorRcc);
   }
   else
   {
      response.setField(VID_RCC, RCC_SUCCESS);
      response.setField(VID_NUM_RECORDS, reportedHosts);
      response.setField(VID_NUM_ELEMENTS, rangeSize);
      response.setField(VID_NUM_WARNINGS, static_cast<uint32_t>(scanWarnings.size() / 2));
      uint32_t warningFieldId = VID_WARNING_LIST_BASE;
      for(int i = 0; i < scanWarnings.size(); i += 2)
      {
         response.setField(warningFieldId++, scanWarnings.get(i));      // probe flag
         response.setField(warningFieldId++, scanWarnings.get(i + 1));  // RCC
      }
   }
   sendMessage(response);

   debugPrintf(4, L"Network range scan finished: %u hosts reported across %u addresses%s", reportedHosts, rangeSize, isTerminated() ? L" (session terminating)" : L"");
}

/**
 * Get physical links
 */
void ClientSession::getPhysicalLinks(const NXCPMessage& request)
{
   NXCPMessage msg(CMD_REQUEST_COMPLETED, request.getId());
   bool success = true;
   shared_ptr<NetObj> object = FindObjectById(request.getFieldAsInt32(VID_OBJECT_ID));
   if(request.isFieldExist(VID_OBJECT_ID)) //Field won't exist if we need full list
   {
      if (object == nullptr)
      {
         msg.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
         success = false;
      }
      else if (!object->checkAccessRights(getUserId(), OBJECT_ACCESS_READ))
      {
         WriteAuditLog(AUDIT_SYSCFG, false, m_userId, m_workstation, m_id, object->getId(), _T("Access denied on object read"));
         msg.setField(VID_RCC, RCC_ACCESS_DENIED);
         success = false;
      }
   }

   if (success)
   {
      GetObjectPhysicalLinks(object.get(), getUserId(), request.getFieldAsInt32(VID_PATCH_PANNEL_ID), &msg);
      msg.setField(VID_RCC, RCC_SUCCESS);
   }

   sendMessage(&msg);
}

/**
 * Create or modify physical link
 */
void ClientSession::updatePhysicalLink(const NXCPMessage& request)
{
   NXCPMessage msg(CMD_REQUEST_COMPLETED, request.getId());

   uint32_t rcc = AddPhysicalLink(request, getUserId());
   if (rcc == RCC_SUCCESS)
   {
      msg.setField(VID_RCC, RCC_SUCCESS);
      WriteAuditLog(AUDIT_SYSCFG, true, m_userId, m_workstation, m_id, 0, _T("Physical link [%u] updated"), request.getFieldAsUInt32(VID_OBJECT_LINKS_BASE));
   }
   else if (rcc == RCC_ACCESS_DENIED)
   {
      WriteAuditLog(AUDIT_SYSCFG, false, m_userId, m_workstation, m_id, 0, _T("Access denied on physical link [%u] update"), request.getFieldAsUInt32(VID_OBJECT_LINKS_BASE));
      msg.setField(VID_RCC, RCC_ACCESS_DENIED);
   }
   else
   {
      msg.setField(VID_RCC, rcc);
   }

   sendMessage(&msg);
}

/**
 * Delete physical link
 */
void ClientSession::deletePhysicalLink(const NXCPMessage& request)
{
   NXCPMessage msg(CMD_REQUEST_COMPLETED, request.getId());

   if (DeletePhysicalLink(request.getFieldAsUInt32(VID_PHYSICAL_LINK_ID), getUserId()))
   {
      WriteAuditLog(AUDIT_SYSCFG, true, m_userId, m_workstation, m_id, 0, _T("Physical link [%u] deleted"), request.getFieldAsUInt32(VID_PHYSICAL_LINK_ID));
      msg.setField(VID_RCC, RCC_SUCCESS);
   }
   else
   {
      WriteAuditLog(AUDIT_SYSCFG, false, m_userId, m_workstation, m_id, 0, _T("Access denied on physical link [%u] delete"), request.getFieldAsUInt32(VID_PHYSICAL_LINK_ID));
      msg.setField(VID_RCC, RCC_ACCESS_DENIED);
   }

   sendMessage(&msg);
}

/**
 * Find proxy for node
 */
void ClientSession::findProxyForNode(const NXCPMessage& request)
{
   NXCPMessage msg(CMD_REQUEST_COMPLETED, request.getId());

   shared_ptr<Node> node = static_pointer_cast<Node>(FindObjectById(request.getFieldAsUInt32(VID_NODE_ID), OBJECT_NODE));
   if (node != nullptr)
   {
      if (node->checkAccessRights(m_userId, OBJECT_ACCESS_READ))
      {
         msg.setField(VID_AGENT_PROXY, node->getEffectiveAgentProxy());
         msg.setField(VID_RCC, RCC_SUCCESS);
      }
      else
      {
         msg.setField(VID_RCC, RCC_ACCESS_DENIED);
      }
   }
   else
   {
      msg.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   sendMessage(&msg);
}

/**
 * Clone network map
 */
void ClientSession::cloneNetworkMap(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   shared_ptr<NetObj> map = FindObjectById(request.getFieldAsUInt32(VID_MAP_ID), OBJECT_NETWORKMAP);
   if (map != nullptr)
   {
      // Clone is placed under first parent of source map
      unique_ptr<SharedObjectArray<NetObj>> parents = map->getParents();
      shared_ptr<NetObj> parent = !parents->isEmpty() ? parents->getShared(0) : shared_ptr<NetObj>();
      if (parent == nullptr)
      {
         response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
      }
      else if (map->checkAccessRights(m_userId, OBJECT_ACCESS_READ) && parent->checkAccessRights(m_userId, OBJECT_ACCESS_CREATE))
      {
         SharedString name = request.getFieldAsSharedString(VID_NAME);
         SharedString alias = request.getFieldAsSharedString(VID_ALIAS);
         static_cast<NetworkMap&>(*map).clone(name, alias, parent);
         writeAuditLog(AUDIT_OBJECTS, true, map->getId(), L"Network map cloned successfully");
         response.setField(VID_RCC, RCC_SUCCESS);
      }
      else
      {
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
         writeAuditLog(AUDIT_OBJECTS, false, map->getId(), L"Access denied on clone network map");
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   sendMessage(response);
}

/**
 * Find vendor by MAC address
 */
void ClientSession::findVendorByMac(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   FindVendorByMacList(request, &response);
   response.setField(VID_RCC, RCC_SUCCESS);
   sendMessage(response);
}

/**
 * Get OSPF data for given node
 */
void ClientSession::getOspfData(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   shared_ptr<NetObj> node = FindObjectById(request.getFieldAsUInt32(VID_NODE_ID), OBJECT_NODE);
   if (node != nullptr)
   {
      if (node->checkAccessRights(m_userId, OBJECT_ACCESS_READ))
      {
         if (static_cast<Node&>(*node).isOSPFSupported())
         {
            static_cast<Node&>(*node).writeOSPFDataToMessage(&response);
            response.setField(VID_RCC, RCC_SUCCESS);
         }
         else
         {
            response.setField(VID_RCC, RCC_INCOMPATIBLE_OPERATION);
         }
      }
      else
      {
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
         writeAuditLog(AUDIT_OBJECTS, false, node->getId(), L"Access denied on reading OSPF information");
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   sendMessage(response);
}

/**
 * Update network map element location
 */
void ClientSession::updateNetworkMapElementLocaiton(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   shared_ptr<NetworkMap> networkMap = static_pointer_cast<NetworkMap>(FindObjectById(request.getFieldAsUInt32(VID_MAP_ID), OBJECT_NETWORKMAP));
   if (networkMap != nullptr)
   {
      if (networkMap->checkAccessRights(m_userId, OBJECT_ACCESS_MODIFY))
      {
         json_t *oldValue = networkMap->toJson(OBJECT_JSON_SERVER_SIDE_ATTRIBUTES);
         networkMap->updateObjectLocation(request);
         json_t *newValue = networkMap->toJson(OBJECT_JSON_SERVER_SIDE_ATTRIBUTES);
         writeAuditLogWithValues(AUDIT_OBJECTS, true, networkMap->getId(), oldValue, newValue, L"Object %s modified from client", networkMap->getName());
         json_decref(oldValue);
         json_decref(newValue);
         response.setField(VID_RCC, RCC_SUCCESS);
      }
      else
      {
         writeAuditLog(AUDIT_OBJECTS, false, networkMap->getId(), L"Access denied on \"%s\" [%u] network map object location update", networkMap->getName(), networkMap->getId());
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   sendMessage(response);
}

/**
 * Update peer interface
 *
 * Called by:
 * CMD_UPDATE_PEER_INTERFACE
 *
 * Expected input parameters:
 * VID_LOCAL_INTERFACE_ID      local interface
 * VID_PEER_INTERFACE_ID       peer interface
 *
 * Return values:
 * VID_RCC                          Request completion code
 */
void ClientSession::updatePeerInterface(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   shared_ptr<Interface> localInterface = static_pointer_cast<Interface>(FindObjectById(request.getFieldAsUInt32(VID_LOCAL_INTERFACE_ID), OBJECT_INTERFACE));
   shared_ptr<Interface> peerInterface = static_pointer_cast<Interface>(FindObjectById(request.getFieldAsUInt32(VID_PEER_INTERFACE_ID), OBJECT_INTERFACE));
   if (localInterface != nullptr && peerInterface != nullptr)
   {
      if (localInterface->checkAccessRights(m_userId, OBJECT_ACCESS_MODIFY) && peerInterface->checkAccessRights(m_userId, OBJECT_ACCESS_MODIFY))
      {
         if (LinkInterfaces(localInterface.get(), peerInterface.get()))
         {
            response.setField(VID_RCC, RCC_SUCCESS);
            writeAuditLog(AUDIT_OBJECTS, true, localInterface->getId(), L"Peer interface set to %s [%u]", peerInterface->getName(), peerInterface->getId());
            writeAuditLog(AUDIT_OBJECTS, true, peerInterface->getId(), L"Peer interface set to %s [%u]", localInterface->getName(), localInterface->getId());
         }
         else
         {
            response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
         }
      }
      else
      {
         writeAuditLog(AUDIT_OBJECTS, false, localInterface->getId(), L"Access denied on setting peer interface");
         writeAuditLog(AUDIT_OBJECTS, false, peerInterface->getId(), L"Access denied on setting peer interface");
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   sendMessage(response);
}

/**
 * Clear peer interface
 *
 * Called by:
 * CMD_UPDATE_PEER_INTERFACE
 *
 * Expected input parameters:
 * VID_INTERFACE_ID      interface ID to clear peer from
 *
 * Return values:
 * VID_RCC                          Request completion code
 */
void ClientSession::clearPeerInterface(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   shared_ptr<Interface> iface = static_pointer_cast<Interface>(FindObjectById(request.getFieldAsUInt32(VID_INTERFACE_ID), OBJECT_INTERFACE));
   if (iface != nullptr)
   {
      if (iface->checkAccessRights(m_userId, OBJECT_ACCESS_MODIFY))
      {
         if (iface->getPeerInterfaceId() != 0)
         {
            ClearPeer(iface->getPeerInterfaceId());
            ClearPeer(iface->getId());
         }
         writeAuditLog(AUDIT_OBJECTS, true, iface->getId(), L"Interface peer information cleared");
      }
      else
      {
         writeAuditLog(AUDIT_OBJECTS, false, iface->getId(), L"Access denied on clearing interface peer");
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   sendMessage(response);
}

/**
 * Autoconnect network map nodes based on topology information
 */
void ClientSession::autoConnectNetworkMapNodes(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   shared_ptr<NetObj> map = FindObjectById(request.getFieldAsUInt32(VID_MAP_ID), OBJECT_NETWORKMAP);
   if (map != nullptr)
   {
      if (map->checkAccessRights(m_userId, OBJECT_ACCESS_MODIFY))
      {
         IntegerArray<uint32_t> nodeList;
         request.getFieldAsInt32Array(VID_NODE_LIST, &nodeList);
         static_cast<NetworkMap&>(*map).autoConnectNodes(nodeList);
         writeAuditLog(AUDIT_OBJECTS, true, map->getId(), L"Network map nodes auto-connected successfully");
         response.setField(VID_RCC, RCC_SUCCESS);
      }
      else
      {
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
         writeAuditLog(AUDIT_OBJECTS, false, map->getId(), L"Access denied on auto-connecting network map nodes");
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   sendMessage(response);
}

/**
 * Get available traffic connectors with their credential field descriptors
 *
 * Called by:
 * CMD_GET_TRAFFIC_CONNECTORS
 */
void ClientSession::getTrafficConnectors(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   // Each connector occupies a block of 0x1000 field IDs: name, field count, then
   // one sub-block of 0x10 IDs per credential field starting at offset 0x10
   StringList names = GetTrafficConnectorNames();
   uint32_t fieldId = VID_ELEMENT_LIST_BASE;
   for(int i = 0; i < names.size(); i++, fieldId += 0x1000)
   {
      TrafficConnectorInterface *connector = FindTrafficConnector(names.get(i));
      response.setField(fieldId, names.get(i));
      size_t count = (connector != nullptr) ? connector->credentialFieldCount : 0;
      response.setField(fieldId + 1, static_cast<uint32_t>(count));
      uint32_t id = fieldId + 0x10;
      for(size_t j = 0; j < count; j++, id += 0x10)
      {
         const TrafficCredentialField& field = connector->credentialFields[j];
         response.setFieldFromUtf8String(id, field.name);
         response.setField(id + 1, field.displayName);
         response.setField(id + 2, CHECK_NULL_EX(field.description));
         response.setField(id + 3, static_cast<int16_t>(field.type));
         response.setField(id + 4, field.required);
         response.setField(id + 5, CHECK_NULL_EX(field.defaultValue));
      }
   }
   response.setField(VID_NUM_ELEMENTS, static_cast<uint32_t>(names.size()));
   response.setField(VID_RCC, RCC_SUCCESS);
   sendMessage(response);
}

/**
 * Get traffic metric definitions for the DCI editor metric picker.
 * Resolves the connector and metric level from the target object, calls the
 * connector's metric catalog, and filters by the observer's capability set.
 *
 * Called by:
 * CMD_GET_TRAFFIC_METRIC_DEFS
 */
void ClientSession::getTrafficMetricDefinitions(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID));
   if (object == nullptr)
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
      sendMessage(response);
      return;
   }
   if (!object->checkAccessRights(m_userId, OBJECT_ACCESS_READ))
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
      sendMessage(response);
      return;
   }

   // Resolve metric level, connector, credentials and capability set from the target object
   TrafficMetricLevel level;
   shared_ptr<TrafficObserver> observer;
   switch(object->getObjectClass())
   {
      case OBJECT_TRAFFICOBSERVER:
         level = TrafficMetricLevel::OBSERVER;
         observer = static_pointer_cast<TrafficObserver>(object);
         break;
      case OBJECT_OBSERVATIONPOINT:
         level = TrafficMetricLevel::POINT;
         observer = static_cast<ObservationPoint*>(object.get())->getOwner();
         break;
      case OBJECT_NODE:
      case OBJECT_TEMPLATE:
         level = TrafficMetricLevel::HOST;
         break;
      default:
         response.setField(VID_RCC, RCC_INCOMPATIBLE_OPERATION);
         sendMessage(response);
         return;
   }

   // Observer and point level: the observer's connector, filtered by its capability set.
   // Host level on Node/Template: every registered connector (a template can be applied to
   // nodes observed by different analyzers), merged by metric name, no capability filtering.
   StringList connectorNames;
   uint64_t capabilities = 0;
   bool filterByCapabilities = false;
   if (observer != nullptr)
   {
      connectorNames.add(observer->getConnectorName());
      capabilities = observer->getCapabilities();
      filterByCapabilities = true;
   }
   else
   {
      connectorNames.addAll(GetTrafficConnectorNames());
   }

   StringSet listedMetrics;
   uint32_t count = 0, fieldId = VID_TRAFFIC_METRIC_LIST_BASE;
   for (int n = 0; n < connectorNames.size(); n++)
   {
      TrafficConnectorInterface *connector = FindTrafficConnector(connectorNames.get(n));
      if ((connector == nullptr) || (connector->GetMetricDefinitions == nullptr))
         continue;

      json_t *credentials = (observer != nullptr) ? observer->getCredentials() : nullptr;
      ObjectArray<TrafficMetricDefinition> *definitions = connector->GetMetricDefinitions(level, credentials);
      json_decref(credentials);
      if (definitions == nullptr)
         continue;

      for (int i = 0; i < definitions->size(); i++)
      {
         TrafficMetricDefinition *d = definitions->get(i);
         if (filterByCapabilities && (d->requiredCapability != 0) && ((capabilities & d->requiredCapability) == 0))
            continue;
         if (listedMetrics.contains(d->name))
            continue;
         listedMetrics.add(d->name);
         response.setField(fieldId++, d->name);
         response.setField(fieldId++, d->displayName);
         response.setField(fieldId++, d->unit);
         response.setField(fieldId++, d->description);
         response.setField(fieldId++, d->isTable);
         response.setField(fieldId++, d->requiredCapability);
         fieldId += 4;   // reserved for future fields
         count++;
      }
      delete definitions;
   }

   // Sync status metrics on the observer level are served by the core, not the connector
   if ((level == TrafficMetricLevel::OBSERVER) && (!filterByCapabilities || ((capabilities & TRAFFIC_CAPABILITY_SYNC_HOST_ALIASES) != 0)))
   {
      static const struct
      {
         const wchar_t *name;
         const wchar_t *displayName;
         const wchar_t *description;
      } syncMetrics[] =
      {
         { L"Sync.HostAliases.LastRun", L"Host alias sync: last run", L"Timestamp of the last host alias synchronization run" },
         { L"Sync.HostAliases.RecordsSynced", L"Host alias sync: records synced", L"Number of host aliases in sync with the analyzer after the last successful synchronization run" },
         { L"Sync.HostAliases.Errors", L"Host alias sync: errors", L"Number of failed host alias synchronization runs since server start" }
      };
      for (size_t i = 0; i < sizeof(syncMetrics) / sizeof(syncMetrics[0]); i++)
      {
         response.setField(fieldId++, syncMetrics[i].name);
         response.setField(fieldId++, syncMetrics[i].displayName);
         response.setField(fieldId++, L"");
         response.setField(fieldId++, syncMetrics[i].description);
         response.setField(fieldId++, false);
         response.setField(fieldId++, TRAFFIC_CAPABILITY_SYNC_HOST_ALIASES);
         fieldId += 4;   // reserved for future fields
         count++;
      }
   }

   response.setField(VID_NUM_ELEMENTS, count);
   response.setField(VID_RCC, RCC_SUCCESS);
   sendMessage(response);
}

/**
 * Live traffic data query: active host list of an observation point, peers of any host seen
 * at an observation point, and metric history of an observation point or of a node's host
 * record. Current point/host metrics and tables are queried through the generic
 * CMD_QUERY_PARAMETER/CMD_QUERY_TABLE with origin DS_TRAFFIC_OBSERVER.
 *
 * Called by:
 * CMD_QUERY_TRAFFIC_DATA
 */
void ClientSession::queryTrafficData(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID));
   if (object != nullptr)
   {
      if (object->checkAccessRights(m_userId, OBJECT_ACCESS_READ))
      {
         uint16_t queryType = request.getFieldAsUInt16(VID_TRAFFIC_QUERY_TYPE);
         if ((queryType == TRAFFIC_QUERY_ACTIVE_HOSTS) && (object->getObjectClass() == OBJECT_OBSERVATIONPOINT))
         {
            shared_ptr<Table> table;
            uint32_t rcc = GetObservationPointActiveHosts(static_cast<ObservationPoint*>(object.get()), m_userId, &table);
            response.setField(VID_RCC, rcc);
            if (rcc == RCC_SUCCESS)
               table->fillMessage(&response, 0, -1);
         }
         else if ((queryType == TRAFFIC_QUERY_HOST_PEERS) && (object->getObjectClass() == OBJECT_OBSERVATIONPOINT))
         {
            char hostKey[128] = "";
            request.getFieldAsUtf8String(VID_INSTANCE, hostKey, sizeof(hostKey));
            shared_ptr<Table> table;
            uint32_t rcc = GetObservationPointHostPeers(static_cast<ObservationPoint*>(object.get()), hostKey, m_userId, &table);
            response.setField(VID_RCC, rcc);
            if (rcc == RCC_SUCCESS)
               table->fillMessage(&response, 0, -1);
         }
         else if (queryType == TRAFFIC_QUERY_TIMESERIES)
         {
            wchar_t metric[MAX_PARAM_NAME], instance[256];
            request.getFieldAsString(VID_NAME, metric, MAX_PARAM_NAME);
            request.getFieldAsString(VID_INSTANCE, instance, 256);
            time_t to = request.getFieldAsTime(VID_TIME_TO);
            if (to == 0)
               to = time(nullptr);
            time_t from = request.getFieldAsTime(VID_TIME_FROM);
            if ((from == 0) || (from >= to))
               from = to - 3600;
            uint32_t maxPoints = request.getFieldAsUInt32(VID_MAX_RECORDS);
            if (maxPoints == 0)
               maxPoints = 500;

            shared_ptr<Table> table;
            uint32_t rcc = GetTrafficTimeseries(object.get(), instance, metric, from, to, maxPoints, &table);
            response.setField(VID_RCC, rcc);
            if (rcc == RCC_SUCCESS)
               table->fillMessage(&response, 0, -1);
         }
         else
         {
            response.setField(VID_RCC, RCC_INCOMPATIBLE_OPERATION);
         }
      }
      else
      {
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   sendMessage(response);
}

/**
 * Get connection history records
 *
 * Called by:
 * CMD_GET_CONNECTION_HISTORY
 */
void ClientSession::getConnectionHistory(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   if (m_systemAccessRights & SYSTEM_ACCESS_SEARCH_NETWORK)
   {
      GetConnectionHistory(request, &response);
   }
   else
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
      writeAuditLog(AUDIT_SECURITY, false, 0, L"Access denied for reading connection history");
   }
   sendMessage(response);
}
