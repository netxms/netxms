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
** File: lldp.cpp
**
**/

#include "nxcore.h"

/**
 * Get LLDP chassis ID subtype value as text
 */
const wchar_t *ChassisIdSubtypeAsText(uint32_t chassisIdSubtype)
{
   switch(chassisIdSubtype)
   {
      case 1:
         return _T("chassisComponent");
      case 2:
         return _T("interfaceAlias");
      case 3:
         return _T("portComponent");
      case 4:
         return _T("macAddress");
      case 5:
         return _T("networkAddress");
      case 6:
         return _T("interfaceName");
      case 7:
         return _T("local");
   }
   return _T("unknown");
}

/**
 * Get LLDP port ID subtype value as text
 */
const wchar_t *PortIdSubtypeAsText(uint32_t portIdSubtype)
{
   switch(portIdSubtype)
   {
      case 1:
         return _T("interfaceAlias");
      case 2:
         return _T("portComponent");
      case 3:
         return _T("macAddress");
      case 4:
         return _T("networkAddress");
      case 5:
         return _T("interfaceName");
      case 6:
         return _T("agentCircuitId");
      case 7:
         return _T("local");
   }
   return _T("unknown");
}

/**
 * Handler for walking local port table
 */
static void PortLocalInfoHandler(SNMP_Variable *var, SNMP_Transport *transport, ObjectArray<LLDP_LOCAL_PORT_INFO> *ports, const Node& node)
{
	LLDP_LOCAL_PORT_INFO *port = new LLDP_LOCAL_PORT_INFO;
	memset(port, 0, sizeof(LLDP_LOCAL_PORT_INFO));
   port->portNumber = var->getName().getLastElement();
	port->localIdLen = var->getRawValue(port->localId, 256);

	const SNMP_ObjectId& oid = var->getName();
	uint32_t newOid[128];
	memcpy(newOid, oid.value(), oid.length() * sizeof(uint32_t));
   SNMP_PDU request(SNMP_GET_REQUEST, SnmpNewRequestId(), transport->getSnmpVersion());

	newOid[oid.length() - 2] = 4;	// lldpLocPortDescr
	request.bindVariable(new SNMP_Variable(newOid, oid.length()));

   newOid[oid.length() - 2] = 2;   // lldpLocPortIdSubtype
   request.bindVariable(new SNMP_Variable(newOid, oid.length()));

	SNMP_PDU *responsePDU = nullptr;
   uint32_t rcc = transport->doRequest(&request, &responsePDU);
	if (rcc == SNMP_ERR_SUCCESS)
   {
	   if (responsePDU->getNumVariables() >= 2)
	   {
	      responsePDU->getVariable(0)->getValueAsString(port->ifDescr, 192);
	      port->localIdSubtype = responsePDU->getVariable(1)->getValueAsUInt();
	   }
		delete responsePDU;
	}
	else
	{
		_tcscpy(port->ifDescr, _T("###error###"));
	   nxlog_debug_tag(DEBUG_TAG_TOPO_LLDP, 5, _T("PortLocalInfoHandler: failed SNMP request for port information (%s)"), SnmpGetErrorText(rcc));
	}

	TCHAR ifName[130];
	shared_ptr<Interface> iface;
	switch(port->localIdSubtype)
	{
      case 1:  // interfaceAlias
         mbcp_to_wchar((char *)port->localId, port->localIdLen, ifName, 128, "ISO-8859-1");
         ifName[MIN(port->localIdLen, 127)] = 0;
         iface = node.findInterfaceByAlias(ifName);
         break;
	   case 3:  // macAddress
	      if (port->localIdLen == 17)
	      {
	         // Mikrotik RouterOS devices may report MAC address for lldpLocPortIdSubtype=3 as text
	         char text[18];
	         memcpy(text, port->localId, 17);
	         text[17] = 0;
	         MacAddress macAddress = MacAddress::parse(text);
	         if (macAddress.isValid())
	            iface = node.findInterfaceByMAC(macAddress);
	      }
	      else
	      {
	         iface = node.findInterfaceByMAC(MacAddress(port->localId, port->localIdLen));
	      }
	      break;
      case 5:  // interfaceName
         mbcp_to_wchar((char *)port->localId, port->localIdLen, ifName, 128, "ISO-8859-1");
         ifName[MIN(port->localIdLen, 127)] = 0;
         iface = node.findInterfaceByName(ifName);
         if (iface == nullptr)
            iface = node.findInterfaceByAlias(ifName); // some devices may report interface alias as description in LLDP local port list
         break;
      default:
         break;
	}
	if (iface != nullptr)
	   port->ifIndex = iface->getIfIndex();

	for(int i = 0; i < ports->size(); i++)
	{
	   LLDP_LOCAL_PORT_INFO *p = ports->get(i);
	   if (p->portNumber == port->portNumber)
	   {
	      // If port with same number already exist, ignore new entry unless information for existing entry is incomplete
	      if (!_tcscmp(p->ifDescr, _T("###error###")))
	      {
	         ports->remove(i);
	      }
	      else
	      {
	         if (port->ifIndex != 0)
	            p->ifIndex = port->ifIndex;   // Update ifIndex value
	         delete_and_null(port);
	      }
	      break;
	   }
	}

	if (port != nullptr)
	   ports->add(port);
}

/**
 * Get information about LLDP local ports
 */
ObjectArray<LLDP_LOCAL_PORT_INFO> *GetLLDPLocalPortInfo(const Node& node, SNMP_Transport *snmp)
{
   nxlog_debug_tag(DEBUG_TAG_TOPO_LLDP, 5, _T("Reading LLDP local port information from node %s [%u]"), node.getName(), node.getId());

   ObjectArray<LLDP_LOCAL_PORT_INFO> *ports = new ObjectArray<LLDP_LOCAL_PORT_INFO>(64, 64, Ownership::True);

   bool failure = false;
   if (SnmpWalk(snmp, LLDP_OID(_T("1.3.7.1.3"), false),
      [snmp, ports, &node] (SNMP_Variable *var) -> uint32_t
      {
         PortLocalInfoHandler(var, snmp, ports, node);
         return SNMP_ERR_SUCCESS;
      }) != SNMP_ERR_SUCCESS)
   {
      failure = true;
   }

	if (node.isLLDPV2MIBSupported())
	{
	   if (SnmpWalk(snmp, LLDP_OID(_T("1.3.7.1.3"), true),
	      [snmp, ports, &node] (SNMP_Variable *var) -> uint32_t
	      {
	         PortLocalInfoHandler(var, snmp, ports, node);
	         return SNMP_ERR_SUCCESS;
	      }) == SNMP_ERR_SUCCESS)
	   {
	      failure = false;
	   }
	}

	if (failure)
	{
		delete ports;
		return nullptr;
	}

	if (nxlog_get_debug_level_tag(DEBUG_TAG_TOPO_LLDP) >= 6)
	{
	   nxlog_debug_tag(DEBUG_TAG_TOPO_LLDP, 6, _T("GetLLDPLocalPortInfo(%s [%u]): %d ports"), node.getName(), node.getId(), ports->size());

	   TCHAR buffer[LLDP_ID_TEXT_BUFFER_SIZE];
	   for(int i = 0; i < ports->size(); i++)
	   {
	      LLDP_LOCAL_PORT_INFO *p = ports->get(i);
	      nxlog_debug_tag(DEBUG_TAG_TOPO_LLDP, 6, _T("GetLLDPLocalPortInfo(%s [%u]): port=%u, idSubType=%s(%u), idLen=%d, id=%s, ifDescr=\"%s\""), node.getName(), node.getId(),
	               p->portNumber, PortIdSubtypeAsText(p->localIdSubtype), p->localIdSubtype, (int)p->localIdLen, BinToStr(p->localId, MIN(p->localIdLen, MAX_LLDP_ID_TEXT_LEN), buffer), p->ifDescr);
	   }
	}
	return ports;
}

/**
 * Find remote interface
 *
 * @param node remote node
 * @param idType port ID type (value of lldpRemPortIdSubtype)
 * @param id port ID
 * @param idLen port ID length in bytes
 */
static shared_ptr<Interface> FindRemoteInterface(Node *node, uint32_t idSubType, BYTE *id, size_t idLen)
{
	TCHAR buffer[LLDP_ID_TEXT_BUFFER_SIZE];
   nxlog_debug_tag(DEBUG_TAG_TOPO_LLDP, 5, _T("FindRemoteInterface(%s [%u]): idSubType=%s(%u) id=%s (%d)"), node->getName(), node->getId(), PortIdSubtypeAsText(idSubType), idSubType, BinToStr(id, MIN(idLen, MAX_LLDP_ID_TEXT_LEN), buffer), (int)idLen);

	// Try local LLDP port info first
   shared_ptr<Interface> ifc;
   LLDP_LOCAL_PORT_INFO port;
   if (node->getLldpLocalPortInfo(idSubType, id, idLen, &port))
   {
      nxlog_debug_tag(DEBUG_TAG_TOPO_LLDP, 5, _T("FindRemoteInterface(%s [%u]): getLldpLocalPortInfo found port: lldpLocPortNum=%u lldpLocPortDesc=\"%s\", ifIndex=%u"),
         node->getName(), node->getId(), port.portNumber, port.ifDescr, port.ifIndex);
      if (port.ifIndex != 0)
         ifc = node->findInterfaceByIndex(port.ifIndex);
      if ((ifc == nullptr) && node->isBridge() && !node->isLldpRemTableUsingIfIndex())
         ifc = node->findBridgePort(port.portNumber);
      if (ifc == nullptr)  // unable to find interface by bridge port number or device is not a bridge
         ifc = node->findInterfaceByIndex(port.portNumber);
      if (ifc == nullptr)  // unable to find interface by bridge port number or interface index, try description
         ifc = node->findInterfaceByName(port.ifDescr);
      if (ifc == nullptr)  // some devices may report interface alias as description in LLDP local port list
         ifc = node->findInterfaceByAlias(port.ifDescr);
      if (ifc != nullptr)
         return ifc;
   }

   nxlog_debug_tag(DEBUG_TAG_TOPO_LLDP, 5, _T("FindRemoteInterface(%s [%u]): interface not found by getLldpLocalPortInfo"), node->getName(), node->getId());
   TCHAR ifName[130];
	switch(idSubType)
	{
		case 1:	// Interface alias
			mbcp_to_wchar((char *)id, (int)idLen, ifName, 128, "ISO-8859-1");
			ifName[MIN(idLen, 127)] = 0;
			nxlog_debug_tag(DEBUG_TAG_TOPO_LLDP, 5, _T("FindRemoteInterface(%s [%u]): ifAlias=\"%s\""), node->getName(), node->getId(), ifName);
			ifc = node->findInterfaceByAlias(ifName);
			if (ifc == nullptr)
			   ifc = node->findInterfaceByName(ifName);
			return ifc;
		case 3:	// MAC address
		   if ((idLen == 6) || (idLen == 8))
		      return node->findInterfaceByMAC(MacAddress(id, idLen));

		   // Some devices returns MAC address as string
		   if ((idLen >= 12) && (idLen <= 23))
		   {
		      char s[24];
		      memcpy(s, id, idLen);
		      s[idLen] = 0;
		      MacAddress a = MacAddress::parse(s);
		      if (a.isValid())
	            return node->findInterfaceByMAC(a);
		   }
		   return shared_ptr<Interface>();
		case 4:	// Network address
			if ((id[0] == 1) && (idLen >= 5))	// IPv4
			{
				uint32_t ipAddr;
				memcpy(&ipAddr, &id[1], sizeof(uint32_t));
				return node->findInterfaceByIP(ntohl(ipAddr));
			}
			return shared_ptr<Interface>();
		case 5:	// Interface name
			mbcp_to_wchar((char *)id, (int)idLen, ifName, 128, "ISO-8859-1");
			ifName[MIN(idLen, 127)] = 0;
		   nxlog_debug_tag(DEBUG_TAG_TOPO_LLDP, 5, _T("FindRemoteInterface(%s [%u]): ifName=\"%s\""), node->getName(), node->getId(), ifName);
			ifc = node->findInterfaceByName(ifName);
			if (ifc == nullptr)
			{
			   // Attempt to get alternative interface identification from driver
			   NodeDeviceContext context(node->self());
			   auto driver = node->getUsableDriverWithData(&context);
			   if (driver.first != nullptr)
			   {
			      InterfaceId iid;
			      if (driver.first->lldpNameToInterfaceId(&context, node, driver.second.get(), ifName, &iid))
			      {
			         switch(iid.type)
			         {
			            case InterfaceIdType::INDEX:
		                  nxlog_debug_tag(DEBUG_TAG_TOPO_LLDP, 5, _T("FindRemoteInterface(%s [%u]): alternative ID of type INDEX from driver for name \"%s\": %u"), node->getName(), node->getId(), ifName, iid.value.ifIndex);
		                  ifc = node->findInterfaceByIndex(iid.value.ifIndex);
		                  break;
                     case InterfaceIdType::NAME:
                        nxlog_debug_tag(DEBUG_TAG_TOPO_LLDP, 5, _T("FindRemoteInterface(%s [%u]): alternative ID of type NAME from driver for name \"%s\": \"%s\""), node->getName(), node->getId(), ifName, iid.value.ifName);
                        ifc = node->findInterfaceByName(iid.value.ifName);
                        break;
                     default:
                        nxlog_debug_tag(DEBUG_TAG_TOPO_LLDP, 5, _T("FindRemoteInterface(%s [%u]): alternative ID of type %d from driver for name \"%s\" (ignored)"),
                                 node->getName(), node->getId(), static_cast<int>(iid.type), ifName);
                        break;
			         }
			      }
			   }
	         if (ifc == nullptr)
			   {
		         nxlog_debug_tag(DEBUG_TAG_TOPO_LLDP, 5, _T("FindRemoteInterface(%s [%u]): interface cannot be found by name"), node->getName(), node->getId());
			   }
			}
			return ifc;
		case 7:	// local identifier
			return shared_ptr<Interface>();   // already tried to find port using local info
		default:
			return shared_ptr<Interface>();
	}
}

/**
 * Get variable from cache
 */
static const SNMP_Variable *GetVariableFromCache(uint32_t *oid, size_t oidLen, const StringObjectMap<SNMP_Variable>& cache)
{
   TCHAR oidText[MAX_OID_LEN * 6];
   SnmpConvertOIDToText(oidLen, oid, oidText, MAX_OID_LEN * 6);
   return cache.get(oidText);
}

/**
 * Read LLDP remote device table and table with management addresses of remote devices (lldpRemTable and lldpRemManAddrTable
 * or their LLDP-V2-MIB equivalents)
 */
static StringObjectMap<SNMP_Variable> *ReadLLDPRemoteTable(Node *node, bool lldpMibV2)
{
   // Entire table should be cached before processing because some devices (D-Link for example)
   // do not allow GET requests for table elements
   StringObjectMap<SNMP_Variable> *connections = nullptr;
   SNMP_Transport *snmp = node->createSnmpTransport();
   if (snmp != nullptr)
   {
      connections = new StringObjectMap<SNMP_Variable>(Ownership::True);
      SnmpWalk(snmp, LLDP_OID(_T("1.4.1.1"), lldpMibV2),
         [connections] (SNMP_Variable *v) -> uint32_t
         {
            wchar_t buffer[1024];
            v->getName().toString(buffer, 1024);
            connections->set(buffer, new SNMP_Variable(std::move(*v)));
            return SNMP_ERR_SUCCESS;
         });
      if (connections->size() > 0)
      {
         nxlog_debug_tag(DEBUG_TAG_TOPO_LLDP, 5, _T("%d entries in %s connection database for node %s [%u]"), connections->size(), LLDP_MIB_NAME(lldpMibV2), node->getName(), node->getId());
         SnmpWalk(snmp, LLDP_OID(L"1.4.2.1", lldpMibV2),
            [connections] (SNMP_Variable *v) -> uint32_t
            {
               wchar_t buffer[1024];
               v->getName().toString(buffer, 1024);
               connections->set(buffer, new SNMP_Variable(std::move(*v)));
               return SNMP_ERR_SUCCESS;
            });
      }
      else
      {
         nxlog_debug_tag(DEBUG_TAG_TOPO_LLDP, 5, _T("%s connection database empty for node %s [%u]"), LLDP_MIB_NAME(lldpMibV2), node->getName(), node->getId());
         delete_and_null(connections);
      }
      delete snmp;
   }
   else
   {
      nxlog_debug_tag(DEBUG_TAG_TOPO_LLDP, 5, _T("Cannot create SNMP transport for node %s [%u]"), node->getName(), node->getId());
   }
   return connections;
}

/**
 * Get management addresses of remote system described by given lldpRemTable entry. Index of lldpRemManAddrTable consists
 * of index of lldpRemTable entry, address subtype (IANA address family number), address length, and address itself.
 */
static InetAddressList GetRemoteManagementAddresses(const StringObjectMap<SNMP_Variable>& connections, const SNMP_ObjectId& remTableEntry, bool lldpMibVersion2)
{
   const size_t tableNumberPos = lldpMibVersion2 ? 10 : 8;
   const size_t indexPos = lldpMibVersion2 ? 13 : 11;
   const size_t addressPos = remTableEntry.length();

   InetAddressList addresses;
   connections.forEach(
      [&] (const wchar_t *key, const SNMP_Variable *v) -> EnumerationCallbackResult
      {
         const SNMP_ObjectId& oid = v->getName();
         if ((oid.length() <= addressPos + 2) || (oid.getElement(tableNumberPos) != 2) ||
             memcmp(oid.value() + indexPos, remTableEntry.value() + indexPos, (addressPos - indexPos) * sizeof(uint32_t)))
            return _CONTINUE;

         uint32_t subtype = oid.getElement(addressPos);
         size_t length = oid.getElement(addressPos + 1);
         if ((length != oid.length() - addressPos - 2) || !(((subtype == 1) && (length == 4)) || ((subtype == 2) && (length == 16))))
            return _CONTINUE;

         BYTE bytes[16];
         for(size_t i = 0; i < length; i++)
         {
            uint32_t e = oid.getElement(addressPos + 2 + i);
            if (e > 255)
               return _CONTINUE;
            bytes[i] = static_cast<BYTE>(e);
         }

         if (subtype == 1)
         {
            uint32_t ipAddr;
            memcpy(&ipAddr, bytes, sizeof(uint32_t));
            addresses.add(InetAddress(ntohl(ipAddr)));
         }
         else
         {
            addresses.add(InetAddress(bytes));
         }
         return _CONTINUE;
      });
   return addresses;
}

/**
 * Find remote access point by chassis ID (byte form), management addresses, and fallback sysName.
 */
static shared_ptr<AccessPoint> FindRemoteLldpAccessPoint(Node *node, uint32_t idSubType, const BYTE *chassisId, size_t chassisIdLen, const InetAddressList& managementAddresses, const TCHAR *sysName)
{
   shared_ptr<AccessPoint> ap;

   // Try to find access point by MAC address if chassis ID type is "MAC address"
   if ((idSubType == 4) && (chassisIdLen >= 6))
   {
      // Some devices (definitely seen on Mikrotik) report chassisIdSubtype as 4 (MAC address)
      // but actually encode it not as 6 bytes value but in textual form (like 00:04:F2:E7:05:47).
      MacAddress macAddr;
      if (chassisIdLen > 8)
      {
         char buffer[64];
         size_t n = MIN(chassisIdLen, sizeof(buffer) - 1);
         memcpy(buffer, chassisId, n);
         buffer[n] = 0;
         macAddr = MacAddress::parse(buffer);
      }
      else
      {
         macAddr = MacAddress(chassisId, chassisIdLen);
      }
      nxlog_debug_tag(DEBUG_TAG_TOPO_LLDP, 5, _T("FindRemoteLldpAccessPoint(%s [%u]): remoteIdSubType is MAC address (\"%s\")"),
               node->getName(), node->getId(), macAddr.toString().cstr());
      ap = FindAccessPointByMAC(macAddr);
   }

   // Try to find access point by management address
   for(int i = 0; (i < managementAddresses.size()) && (ap == nullptr); i++)
   {
      ap = FindAccessPointByIP(node->getZoneUIN(), managementAddresses.get(i));
      if (ap != nullptr)
      {
         nxlog_debug_tag(DEBUG_TAG_TOPO_LLDP, 5, L"FindRemoteLldpAccessPoint(%s [%u]): found access point %s [%u] by management address %s",
                  node->getName(), node->getId(), ap->getName(), ap->getId(), managementAddresses.get(i).toString().cstr());
      }
   }

   // Try to find access point by sysName as fallback
   if ((ap == nullptr) && (sysName != nullptr) && (sysName[0] != 0))
   {
      TCHAR idBuffer[LLDP_ID_TEXT_BUFFER_SIZE];
      BinToStr(chassisId, MIN(chassisIdLen, MAX_LLDP_ID_TEXT_LEN), idBuffer);
      nxlog_debug_tag(DEBUG_TAG_TOPO_LLDP, 5, _T("FindRemoteLldpAccessPoint(%s [%u]): remoteIdSubType=%s(%u) remoteId=%s: lookup by MAC address and management address failed, fallback to sysName (\"%s\")"),
               node->getName(), node->getId(), ChassisIdSubtypeAsText(idSubType), idSubType, idBuffer, sysName);
      ap = static_pointer_cast<AccessPoint>(FindObjectByName(sysName, OBJECT_ACCESSPOINT));
   }

   return ap;
}

/**
 * Find remote node by chassis ID (byte form), management addresses, and fallback sysName.
 */
static shared_ptr<Node> FindRemoteLldpNode(Node *node, uint32_t idSubType, const BYTE *chassisId, size_t chassisIdLen, const InetAddressList& managementAddresses, const TCHAR *sysName)
{
   // Build LLDP ID for remote system
   String remoteId = BuildLldpId(idSubType, chassisId, chassisIdLen);
   shared_ptr<Node> remoteNode = FindNodeByLLDPId(remoteId);

   // Try to find node by interface MAC address if chassis ID type is "MAC address"
   if ((remoteNode == nullptr) && (idSubType == 4) && (chassisIdLen >= 6))
   {
      // Some devices (definitely seen on Mikrotik) report chassisIdSubtype as 4 (MAC address)
      // but actually encode it not as 6 bytes value but in textual form (like 00:04:F2:E7:05:47).
      MacAddress macAddr;
      if (chassisIdLen > 8)
      {
         char buffer[64];
         size_t n = MIN(chassisIdLen, sizeof(buffer) - 1);
         memcpy(buffer, chassisId, n);
         buffer[n] = 0;
         macAddr = MacAddress::parse(buffer);
      }
      else
      {
         macAddr = MacAddress(chassisId, chassisIdLen);
      }
      nxlog_debug_tag(DEBUG_TAG_TOPO_LLDP, 5, _T("FindRemoteLldpNode(%s [%u]): remoteIdSubType=%s(%u) remoteId=%s: FindNodeByLLDPId failed, fallback to interface MAC address (\"%s\")"),
               node->getName(), node->getId(), ChassisIdSubtypeAsText(idSubType), idSubType, remoteId.cstr(), macAddr.toString().cstr());
      remoteNode = FindNodeByMAC(macAddr);
   }

   // Try to find node by management address. Address that belongs to local node is ignored because remote system
   // can advertise address shared with local node (virtual address of redundant pair or factory default address).
   for(int i = 0; (i < managementAddresses.size()) && (remoteNode == nullptr); i++)
   {
      shared_ptr<Node> candidate = FindNodeByIP(node->getZoneUIN(), managementAddresses.get(i));
      if ((candidate != nullptr) && (candidate->getId() != node->getId()))
      {
         nxlog_debug_tag(DEBUG_TAG_TOPO_LLDP, 5, L"FindRemoteLldpNode(%s [%u]): remoteIdSubType=%s(%u) remoteId=%s: found node %s [%u] by management address %s",
                  node->getName(), node->getId(), ChassisIdSubtypeAsText(idSubType), idSubType, remoteId.cstr(),
                  candidate->getName(), candidate->getId(), managementAddresses.get(i).toString().cstr());
         remoteNode = candidate;
      }
   }

   // Try to find node by sysName as fallback
   if ((remoteNode == nullptr) && (sysName != nullptr))
   {
      nxlog_debug_tag(DEBUG_TAG_TOPO_LLDP, 5, _T("FindRemoteLldpNode(%s [%u]): remoteIdSubType=%s(%u) remoteId=%s: lookup by LLDP ID, MAC address, and management address failed, fallback to sysName (\"%s\")"),
               node->getName(), node->getId(), ChassisIdSubtypeAsText(idSubType), idSubType, remoteId.cstr(), sysName);
      remoteNode = FindNodeBySysName(sysName);
   }

   return remoteNode;
}

/**
 * Find remote node (SNMP variant)
 */
static shared_ptr<Node> FindRemoteNode(Node *node, const SNMP_Variable *lldpRemChassisId, const SNMP_Variable *lldpRemChassisIdSubtype,
         const InetAddressList& managementAddresses, const SNMP_Variable *lldpRemSysName)
{
   TCHAR sysName[256] = _T("");
   lldpRemSysName->getValueAsString(sysName, 256);
   Trim(sysName);
   return FindRemoteLldpNode(node, lldpRemChassisIdSubtype->getValueAsUInt(),
            lldpRemChassisId->getValue(), lldpRemChassisId->getValueLength(), managementAddresses, sysName);
}

/**
 * Find local node's interface in LLDP remote table on remote node
 */
static uint32_t FindLocalInterfaceOnRemoteNode(Node *thisNode, Node *remoteNode, bool lldpv2mib)
{
   StringObjectMap<SNMP_Variable> *connections = ReadLLDPRemoteTable(remoteNode, lldpv2mib);
   if (connections == nullptr)
   {
      nxlog_debug_tag(DEBUG_TAG_TOPO_LLDP, 5, _T("FindLocalInterfaceOnRemoteNode(%s [%u]): cannot get %s remote table from node %s [%u]"),
               thisNode->getName(), thisNode->getId(), LLDP_MIB_NAME(lldpv2mib), remoteNode->getName(), remoteNode->getId());
      return 0;
   }

   // Keys in remote table cache are OIDs in text form without leading dot
   const TCHAR *oidPrefix = lldpv2mib ? _T("1.3.111.2.802.1.1.13.1.4.1.1.6.") : _T("1.0.8802.1.1.2.1.4.1.1.5.");
   size_t oidPrefixLen = _tcslen(oidPrefix);

   uint32_t localIfIndex = 0;
   StringList oids = connections->keys();
   for(int i = 0; i < oids.size(); i++)
   {
      const TCHAR *oid = oids.get(i);
      if (_tcsncmp(oid, oidPrefix, oidPrefixLen))
         continue;

      SNMP_Variable *lldpRemChassisId = connections->get(oid);

      // Get additional info for current record
      const SNMP_ObjectId& name = lldpRemChassisId->getName();
      uint32_t newOid[128];
      memcpy(newOid, name.value(), name.length() * sizeof(uint32_t));

      if (lldpv2mib)
         newOid[12] = 5;   // lldpV2RemChassisIdSubtype
      else
         newOid[10] = 4;   // lldpRemChassisIdSubtype
      const SNMP_Variable *lldpRemChassisIdSubtype = GetVariableFromCache(newOid, name.length(), *connections);

      if (lldpv2mib)
         newOid[12] = 8;   // lldpV2RemPortId
      else
         newOid[10] = 7;   // lldpRemPortId
      const SNMP_Variable *lldpRemPortId = GetVariableFromCache(newOid, name.length(), *connections);

      if (lldpv2mib)
         newOid[12] = 7;   // lldpV2RemPortIdSubtype
      else
         newOid[10] = 6;   // lldpRemPortIdSubtype
      const SNMP_Variable *lldpRemPortIdSubtype = GetVariableFromCache(newOid, name.length(), *connections);

      if (lldpv2mib)
         newOid[12] = 10;   // lldpV2RemSysName
      else
         newOid[10] = 9;   // lldpRemSysName
      const SNMP_Variable *lldpRemSysName = GetVariableFromCache(newOid, name.length(), *connections);

      if ((lldpRemChassisIdSubtype == nullptr) || (lldpRemPortId == nullptr) || (lldpRemPortIdSubtype == nullptr) || (lldpRemSysName == nullptr))
      {
         nxlog_debug_tag(DEBUG_TAG_TOPO_LLDP, 5, _T("FindLocalInterfaceOnRemoteNode(%s [%u]): some OIDs are missing for base OID=\"%s\":%s%s%s%s"),
                  thisNode->getName(), thisNode->getId(), oid, (lldpRemChassisIdSubtype == nullptr) ? _T(" lldpRemChassisIdSubtype") : _T(""),
                  (lldpRemPortId == nullptr) ? _T(" lldpRemPortId") : _T(""), (lldpRemPortIdSubtype == nullptr) ? _T(" lldpRemPortIdSubtype") : _T(""),
                  (lldpRemSysName == nullptr) ? _T(" lldpRemSysName") : _T(""));
         continue;
      }

      shared_ptr<Node> node = FindRemoteNode(remoteNode, lldpRemChassisId, lldpRemChassisIdSubtype,
               GetRemoteManagementAddresses(*connections, name, lldpv2mib), lldpRemSysName);
      if ((node == nullptr) || (node->getId() != thisNode->getId()))
         continue;

      nxlog_debug_tag(DEBUG_TAG_TOPO_LLDP, 5, _T("FindLocalInterfaceOnRemoteNode(%s [%u]): found matching record in %s remote table on node %s [%u]"),
               thisNode->getName(), thisNode->getId(), LLDP_MIB_NAME(lldpv2mib), remoteNode->getName(), remoteNode->getId());

      BYTE localIfId[1024];
      size_t localIfIdLen = lldpRemPortId->getRawValue(localIfId, 1024);
      shared_ptr<Interface> ifLocal = FindRemoteInterface(thisNode, lldpRemPortIdSubtype->getValueAsUInt(), localIfId, localIfIdLen);
      if (ifLocal == nullptr)
      {
         // Try to find remote interface by description
         if (lldpv2mib)
            newOid[12] = 9;   // lldpV2RemPortDesc
         else
            newOid[10] = 8; // lldpRemPortDesc
         const SNMP_Variable *lldpRemPortDesc = GetVariableFromCache(newOid, name.length(), *connections);
         if (lldpRemPortDesc != nullptr)
         {
            TCHAR *ifDescr = lldpRemPortDesc->getValueAsString((TCHAR *)localIfId, 1024 / sizeof(TCHAR));
            Trim(ifDescr);
            nxlog_debug_tag(DEBUG_TAG_TOPO_LLDP, 5, _T("FindLocalInterfaceOnRemoteNode(%s [%u]): FindRemoteInterface failed, lookup by description (\"%s\")"), node->getName(), node->getId(), CHECK_NULL(ifDescr));
            if (ifDescr != nullptr)
               ifLocal = thisNode->findInterfaceByName(ifDescr);
         }
         else
         {
            nxlog_debug_tag(DEBUG_TAG_TOPO_LLDP, 5, _T("FindLocalInterfaceOnRemoteNode(%s [%u]): FindRemoteInterface failed and lldpRemPortDesc is not available in %s on node %s [%u]"),
                  node->getName(), node->getId(), LLDP_MIB_NAME(lldpv2mib), remoteNode->getName(), remoteNode->getId());
         }
      }

      if (ifLocal != nullptr)
      {
         nxlog_debug_tag(DEBUG_TAG_TOPO_LLDP, 5, _T("FindLocalInterfaceOnRemoteNode(%s [%u]): found interface %s in %s remote table on node %s [%u]"),
                  node->getName(), node->getId(), ifLocal->getName(), LLDP_MIB_NAME(lldpv2mib), remoteNode->getName(), remoteNode->getId());
         localIfIndex = ifLocal->getIfIndex();
         break;
      }
   }
   delete connections;
   return localIfIndex;
}

/**
 * Get local port number for lldpRemTable entry
 */
static uint32_t GetLLDPLocalPortNumber(Node *node, const SNMP_ObjectId& oid, bool lldpMibVersion2, const SNMP_Variable *lldpRemLocalPortNum)
{
   // Some devices may use incorrect indexing (without time mark and/or misplaced remote index).
   // Noticed on Alpha Bridge switches. To remedy this issue first try to use
   // value of lldpRemLocalPortNum from cached lldpRemTable, if available
   uint32_t localPort = 0;
   if (lldpRemLocalPortNum != nullptr)
   {
      localPort = lldpRemLocalPortNum->getValueAsUInt();
      nxlog_debug_tag(DEBUG_TAG_TOPO_LLDP, 5, _T("GetLLDPLocalPortNumber(%s [%u], %s): lldpRemLocalPortNum is available, value=%u"),
            node->getName(), node->getId(), LLDP_MIB_NAME(lldpMibVersion2), localPort);
   }

   // Index to lldpRemTable is lldpRemTimeMark, lldpRemLocalPortNum, lldpRemIndex
   // (lldpV2RemTimeMark, lldpV2RemLocalIfIndex, lldpV2RemLocalDestMACAddress, lldpV2RemIndex for LLDP-V2-MIB).
   // Normally lldpRemLocalPortNum should not be zero, but many (if not all)
   // Mikrotik RouterOS versions always report zero for any port. The only way to find
   // correct port number in that case is to try and find matching information on remote node.
   if (localPort == 0)
      localPort = lldpMibVersion2 ? oid.getElement(14) : oid.getElement(oid.length() - 2);
   return localPort;
}

/**
 * Find local interface index for local port number reported in lldpRemTable
 */
static uint32_t FindLocalInterfaceIndex(Node *node, uint32_t localPort, bool lldpMibVersion2, Node *remoteNode, Interface *ifRemote)
{
   uint32_t ifIndexLocal = 0;

   // Some devices are known to be returning invalid values for lldpRemLocalPortNum (some TP-Link models for example).
   // In that case do not attempt local port search by interface index or bridge port number.
   bool doRemoteLookup = (localPort == 0) || !node->isValidLldpRemLocalPortNum();

   nxlog_debug_tag(DEBUG_TAG_TOPO_LLDP, 5, _T("FindLocalInterfaceIndex(%s [%u], %s): localPort=%u doRemoteLookup=%s"),
         node->getName(), node->getId(), LLDP_MIB_NAME(lldpMibVersion2), localPort, BooleanToString(doRemoteLookup));

   if (localPort != 0)
   {
      if (lldpMibVersion2)
      {
         ifIndexLocal = localPort;
      }
      LLDP_LOCAL_PORT_INFO portInfo;
      if (node->getLldpLocalPortInfo(localPort, &portInfo))
      {
         ifIndexLocal = portInfo.ifIndex;
         nxlog_debug_tag(DEBUG_TAG_TOPO_LLDP, 5, _T("FindLocalInterfaceIndex(%s [%u], %s): found ifIndex=%u from local LLDP port info cache"),
               node->getName(), node->getId(), LLDP_MIB_NAME(lldpMibVersion2), ifIndexLocal);
      }
      else
      {
         nxlog_debug_tag(DEBUG_TAG_TOPO_LLDP, 5, _T("FindLocalInterfaceIndex(%s [%u], %s): port number %u not found in local LLDP port info cache"),
               node->getName(), node->getId(), LLDP_MIB_NAME(lldpMibVersion2), localPort);
      }

      if (ifIndexLocal == 0)
      {
         // Determine interface index from local port number. It can be
         // either ifIndex or dot1dBasePort, as described in LLDP MIB:
         //         A port number has no mandatory relationship to an
         //         InterfaceIndex object (of the interfaces MIB, IETF RFC 2863).
         //         If the LLDP agent is a IEEE 802.1D, IEEE 802.1Q bridge, the
         //         LldpPortNumber will have the same value as the dot1dBasePort
         //         object (defined in IETF RFC 1493) associated corresponding
         //         bridge port.  If the system hosting LLDP agent is not an
         //         IEEE 802.1D or an IEEE 802.1Q bridge, the LldpPortNumber
         //         will have the same value as the corresponding interface's
         //         InterfaceIndex object.
         if (node->isBridge() && !node->isLldpRemTableUsingIfIndex())
         {
            shared_ptr<Interface> localIf = node->findBridgePort(localPort);
            if (localIf != nullptr)
            {
               ifIndexLocal = localIf->getIfIndex();
               nxlog_debug_tag(DEBUG_TAG_TOPO_LLDP, 5, _T("FindLocalInterfaceIndex(%s [%u], %s): lookup bridge port: localPort=%u iface=%s"),
                     node->getName(), node->getId(), LLDP_MIB_NAME(lldpMibVersion2), localPort, localIf->getName());
            }
            else
            {
               nxlog_debug_tag(DEBUG_TAG_TOPO_LLDP, 5, _T("FindLocalInterfaceIndex(%s [%u], %s): cannot find interface with dot1dBasePort=%u"),
                     node->getName(), node->getId(), LLDP_MIB_NAME(lldpMibVersion2), localPort);
               doRemoteLookup = true;
            }
         }
         else if (node->findInterfaceByIndex(localPort) != nullptr)
         {
            ifIndexLocal = localPort;
         }
         else
         {
            nxlog_debug_tag(DEBUG_TAG_TOPO_LLDP, 5, _T("FindLocalInterfaceIndex(%s [%u], %s): cannot find interface with ifIndex=%u"),
                  node->getName(), node->getId(), LLDP_MIB_NAME(lldpMibVersion2), localPort);
            doRemoteLookup = true;
         }
      }
   }

   if (doRemoteLookup)
   {
      if ((remoteNode != nullptr) && (ifRemote != nullptr) && ((remoteNode->getCapabilities() & NC_IS_LLDP) != 0))
      {
         nxlog_debug_tag(DEBUG_TAG_TOPO_LLDP, 5, _T("FindLocalInterfaceIndex(%s [%u], %s): lldpRemLocalPortNum is invalid, attempt to find matching information on remote node %s [%u]"),
                  node->getName(), node->getId(), LLDP_MIB_NAME(lldpMibVersion2), remoteNode->getName(), remoteNode->getId());
         ifIndexLocal = FindLocalInterfaceOnRemoteNode(node, remoteNode, false);
         if ((ifIndexLocal == 0) && remoteNode->isLLDPV2MIBSupported())
            ifIndexLocal = FindLocalInterfaceOnRemoteNode(node, remoteNode, true);
         nxlog_debug_tag(DEBUG_TAG_TOPO_LLDP, 5, _T("FindLocalInterfaceIndex(%s [%u], %s): ifLocal=%u after lookup on remote node"), node->getName(), node->getId(), LLDP_MIB_NAME(lldpMibVersion2), ifIndexLocal);
      }
      else
      {
         nxlog_debug_tag(DEBUG_TAG_TOPO_LLDP, 5, _T("FindLocalInterfaceIndex(%s [%u], %s): lldpRemLocalPortNum is invalid and remote interface is not known"), node->getName(), node->getId(), LLDP_MIB_NAME(lldpMibVersion2));
      }
   }

   return ifIndexLocal;
}

/**
 * Process LLDP connection database entry
 */
static void ProcessLLDPConnectionEntry(Node *node, const StringObjectMap<SNMP_Variable>& connections, bool lldpMibVersion2, SNMP_Variable *lldpRemChassisId, LinkLayerNeighbors *nbs)
{
	const SNMP_ObjectId& oid = lldpRemChassisId->getName();

	// Get additional info for current record (element 12 for LLDP-V2-MIB and element 10 for LLDP-MIB is column number)
	uint32_t newOid[128];
	memcpy(newOid, oid.value(), oid.length() * sizeof(uint32_t));
	uint32_t& column = lldpMibVersion2 ? newOid[12] : newOid[10];

	column = lldpMibVersion2 ? 5 : 4;   // lldpRemChassisIdSubtype
	const SNMP_Variable *lldpRemChassisIdSubtype = GetVariableFromCache(newOid, oid.length(), connections);

	column = lldpMibVersion2 ? 8 : 7;   // lldpRemPortId
   const SNMP_Variable *lldpRemPortId = GetVariableFromCache(newOid, oid.length(), connections);

	column = lldpMibVersion2 ? 7 : 6;   // lldpRemPortIdSubtype
	const SNMP_Variable *lldpRemPortIdSubtype = GetVariableFromCache(newOid, oid.length(), connections);

	column = lldpMibVersion2 ? 9 : 8;   // lldpRemPortDesc
	const SNMP_Variable *lldpRemPortDesc = GetVariableFromCache(newOid, oid.length(), connections);

	column = lldpMibVersion2 ? 10 : 9;  // lldpRemSysName
   const SNMP_Variable *lldpRemSysName = GetVariableFromCache(newOid, oid.length(), connections);

	column = lldpMibVersion2 ? 11 : 10; // lldpRemSysDesc
   const SNMP_Variable *lldpRemSysDesc = GetVariableFromCache(newOid, oid.length(), connections);

   const SNMP_Variable *lldpRemLocalPortNum;
   if (!lldpMibVersion2)
   {
      newOid[10] = 2;   // lldpRemLocalPortNum
      lldpRemLocalPortNum = GetVariableFromCache(newOid, oid.length(), connections);
   }
   else
   {
      lldpRemLocalPortNum = nullptr;
   }

	if ((lldpRemChassisIdSubtype == nullptr) || (lldpRemPortId == nullptr) || (lldpRemPortIdSubtype == nullptr) || (lldpRemSysName == nullptr))
	{
      TCHAR remoteId[LLDP_ID_TEXT_BUFFER_SIZE];
      BinToStr(lldpRemChassisId->getValue(), MIN(lldpRemChassisId->getValueLength(), MAX_LLDP_ID_TEXT_LEN), remoteId);
	   nxlog_debug_tag(DEBUG_TAG_TOPO_LLDP, 5, _T("ProcessLLDPConnectionEntry(%s [%u], %s): SNMP get failed for remote ID %s"), node->getName(), node->getId(), LLDP_MIB_NAME(lldpMibVersion2), remoteId);
	   return;
	}

   auto observation = new LinkLayerObservation(lldpMibVersion2 ? LinkLayerDataSource::LLDP_V2 : LinkLayerDataSource::LLDP, LL_PROTO_LLDP);
   observation->localPort = GetLLDPLocalPortNumber(node, oid, lldpMibVersion2, lldpRemLocalPortNum);
   observation->setRemoteChassisId(lldpRemChassisIdSubtype->getValueAsUInt(), lldpRemChassisId->getValue(), lldpRemChassisId->getValueLength());

   BYTE portId[256];
   size_t portIdLength = lldpRemPortId->getRawValue(portId, sizeof(portId));
   observation->setRemotePortId(lldpRemPortIdSubtype->getValueAsUInt(), portId, portIdLength);

   wchar_t buffer[256];
   observation->remoteSystemName = Trim(lldpRemSysName->getValueAsString(buffer, 256));
   if (lldpRemPortDesc != nullptr)
      observation->remotePortName = Trim(lldpRemPortDesc->getValueAsString(buffer, 256));
   if (lldpRemSysDesc != nullptr)
      observation->remoteSystemDescription = Trim(lldpRemSysDesc->getValueAsString(buffer, 256));

   observation->remoteManagementAddresses = GetRemoteManagementAddresses(connections, oid, lldpMibVersion2);

   nbs->addObservation(observation);
}

/**
 * Resolve LLDP neighbor (reported by any source) to objects
 */
void ResolveLLDPNeighbor(Node *node, LinkLayerObservation *observation)
{
   bool lldpMibVersion2 = (observation->source == LinkLayerDataSource::LLDP_V2);
   const wchar_t *sourceName = GetLinkLayerDataSourceName(observation->source);

   // Agent reports local interface index and name directly
   shared_ptr<Interface> ifLocal;
   if (observation->source == LinkLayerDataSource::LLDP_AGENT)
   {
      if (observation->localPort != 0)
         ifLocal = node->findInterfaceByIndex(observation->localPort);
      if ((ifLocal == nullptr) && !observation->localPortName.isEmpty())
         ifLocal = node->findInterfaceByName(observation->localPortName);
      if (ifLocal == nullptr)
      {
         nxlog_debug_tag(DEBUG_TAG_TOPO_LLDP, 5, L"ResolveLLDPNeighbor(%s [%u], %s): cannot find local interface (ifIndex=%u name=\"%s\")",
                  node->getName(), node->getId(), sourceName, observation->localPort, observation->localPortName.cstr());
         return;
      }
      observation->localIfIndex = ifLocal->getIfIndex();
   }

   shared_ptr<Node> remoteNode = FindRemoteLldpNode(node, observation->remoteChassisIdSubtype, observation->remoteChassisId, observation->remoteChassisIdLength,
            observation->remoteManagementAddresses, observation->remoteSystemName);
   if (remoteNode != nullptr)
   {
      nxlog_debug_tag(DEBUG_TAG_TOPO_LLDP, 5, L"ResolveLLDPNeighbor(%s [%u], %s): remoteNode=%s [%u]", node->getName(), node->getId(), sourceName, remoteNode->getName(), remoteNode->getId());
      observation->remoteObjectId = remoteNode->getId();

      shared_ptr<Interface> ifRemote = FindRemoteInterface(remoteNode.get(), observation->remotePortIdSubtype, observation->remotePortId, observation->remotePortIdLength);
      if (ifRemote == nullptr)
      {
         // Try to find remote interface by description
         if (!observation->remotePortName.isEmpty())
         {
            nxlog_debug_tag(DEBUG_TAG_TOPO_LLDP, 5, L"ResolveLLDPNeighbor(%s [%u], %s): FindRemoteInterface failed, lookup by description (\"%s\")",
                  node->getName(), node->getId(), sourceName, observation->remotePortName.cstr());
            ifRemote = remoteNode->findInterfaceByName(observation->remotePortName);
         }
         else
         {
            nxlog_debug_tag(DEBUG_TAG_TOPO_LLDP, 5, L"ResolveLLDPNeighbor(%s [%u], %s): FindRemoteInterface failed and port description is not available", node->getName(), node->getId(), sourceName);
         }
      }
      if (ifRemote != nullptr)
         observation->remoteIfIndex = ifRemote->getIfIndex();

      if (ifLocal == nullptr)
         observation->localIfIndex = FindLocalInterfaceIndex(node, observation->localPort, lldpMibVersion2, remoteNode.get(), ifRemote.get());

      nxlog_debug_tag(DEBUG_TAG_TOPO_LLDP, 5, L"ResolveLLDPNeighbor(%s [%u], %s): resolved to objectId=%u (node) ifRemote=%u ifLocal=%u",
         node->getName(), node->getId(), sourceName, observation->remoteObjectId, observation->remoteIfIndex, observation->localIfIndex);
      return;
   }

   shared_ptr<AccessPoint> remoteAP = FindRemoteLldpAccessPoint(node, observation->remoteChassisIdSubtype, observation->remoteChassisId, observation->remoteChassisIdLength,
            observation->remoteManagementAddresses, observation->remoteSystemName);
   if (remoteAP != nullptr)
   {
      observation->remoteObjectId = remoteAP->getId();
      observation->remoteIfIndex = 1;  // Access point has single logical port
      if (ifLocal == nullptr)
         observation->localIfIndex = FindLocalInterfaceIndex(node, observation->localPort, lldpMibVersion2, nullptr, nullptr);
      nxlog_debug_tag(DEBUG_TAG_TOPO_LLDP, 5, L"ResolveLLDPNeighbor(%s [%u], %s): resolved to objectId=%u (access point) ifLocal=%u",
         node->getName(), node->getId(), sourceName, observation->remoteObjectId, observation->localIfIndex);
      return;
   }

   nxlog_debug_tag(DEBUG_TAG_TOPO_LLDP, 5, L"ResolveLLDPNeighbor(%s [%u], %s): remote node not found (chassisIdSubtype=%u sysName=\"%s\" managementAddresses=\"%s\")",
            node->getName(), node->getId(), sourceName, observation->remoteChassisIdSubtype, observation->remoteSystemName.cstr(),
            observation->remoteManagementAddresses.toString().cstr());
}

/**
 * Add LLDP-discovered neighbors using specific LLDP MIB version
 */
static void AddLLDPNeighbors(Node *node, LinkLayerNeighbors *nbs, bool lldpMibVersion2)
{
   StringObjectMap<SNMP_Variable> *connections = ReadLLDPRemoteTable(node, lldpMibVersion2);
   if (connections == nullptr)
      return;

   const TCHAR *oidPrefix = lldpMibVersion2 ? _T("1.3.111.2.802.1.1.13.1.4.1.1.6.") : _T("1.0.8802.1.1.2.1.4.1.1.5.");
   size_t oidPrefixLen = _tcslen(oidPrefix);

   StringList oids = connections->keys();
   for(int i = 0; i < oids.size(); i++)
   {
      const TCHAR *oid = oids.get(i);
      if (_tcsncmp(oid, oidPrefix, oidPrefixLen))
         continue;
      SNMP_Variable *var = connections->get(oid);
      ProcessLLDPConnectionEntry(node, *connections, lldpMibVersion2, var, nbs);
   }
   delete connections;
}

/**
 * Add LLDP-discovered neighbors
 */
void AddLLDPNeighbors(Node *node, LinkLayerNeighbors *nbs)
{
	if ((node->getCapabilities() & NC_IS_LLDP) == 0)
		return;

	nxlog_debug_tag(DEBUG_TAG_TOPO_LLDP, 5, _T("Collecting LLDP topology information for node %s [%u]"), node->getName(), node->getId());

	AddLLDPNeighbors(node, nbs, false);
	if (node->isLLDPV2MIBSupported())
	   AddLLDPNeighbors(node, nbs, true);

	nxlog_debug_tag(DEBUG_TAG_TOPO_LLDP, 5, _T("Finished collecting LLDP topology information for node %s [%u]"), node->getName(), node->getId());
}

/**
 * Parse MAC address. Could be without separators or with any separator char.
 */
static bool ParseMACAddress(const char *text, size_t length, BYTE *mac, size_t *macLength)
{
   bool withSeparator = false;
   char separator = 0;
   int p = 0;
   bool hi = true;
   for(size_t i = 0; (i < length) && (p < 64); i++)
   {
      char c = toupper(text[i]);
      if ((i % 3 == 2) && withSeparator)
      {
         if (c != separator)
            return false;
         continue;
      }
      if (!isdigit(c) && ((c < 'A') || (c > 'F')))
      {
         if (i == 2)
         {
            withSeparator = true;
            separator = c;
            continue;
         }
         return false;
      }
      if (hi)
      {
         mac[p] = (isdigit(c) ? (c - '0') : (c - 'A' + 10)) << 4;
         hi = false;
      }
      else
      {
         mac[p] |= (isdigit(c) ? (c - '0') : (c - 'A' + 10));
         p++;
         hi = true;
      }
   }
   *macLength = p;
   return true;
}

/**
 * Build LLDP ID for node
 */
String BuildLldpId(uint32_t type, const BYTE *data, size_t length)
{
   // Local node ID is read into buffer of MAX_LLDP_ID_LEN bytes, so remote ID has to be truncated
   // to the same length for successful match. It also guarantees that resulting text form fits
   // into varchar(255) database column.
   length = MIN(length, MAX_LLDP_ID_LEN);

   StringBuffer sb;
   sb.append(type);
   sb.append(_T('@'));
   if (type == 4)
   {
      // Some D-Link switches returns MAC address for ID type 4 as formatted text instead of raw bytes
      BYTE macAddr[64];
      size_t macLength;
      if ((length >= MAC_ADDR_LENGTH * 2) && (length <= MAC_ADDR_LENGTH * 3) && ParseMACAddress(reinterpret_cast<const char*>(data), length, macAddr, &macLength))
      {
         sb.appendAsHexString(macAddr, macLength);
      }
      else
      {
         // Some devices return MAC address followed by lot of zero bytes
         bool allZeroes = true;
         for(size_t i = 6; i < length; i++)
            if (data[i] != 0)
            {
               allZeroes = false;
               break;
            }
         if (allZeroes)
            sb.appendAsHexString(data, MIN(length, 6));
         else
            sb.appendAsHexString(data, length);
      }
   }
   else
   {
      sb.appendAsHexString(data, length);
   }
   return sb;
}

/**
 * Convert textual agent column value to byte buffer suitable for FindRemoteLldpNode / FindRemoteInterface.
 * Returns number of bytes copied (may be 0 for empty input).
 */
static size_t LldpTextToBytes(const TCHAR *text, BYTE *buffer, size_t bufferSize)
{
   if ((text == nullptr) || (text[0] == 0))
      return 0;
   char utf8[512];
   size_t n = wchar_to_utf8(text, -1, utf8, sizeof(utf8) - 1);
   if (n > 0)
      n--;  // drop terminator written by wchar_to_utf8
   if (n > bufferSize)
      n = bufferSize;
   memcpy(buffer, utf8, n);
   return n;
}

/**
 * Add LLDP-discovered neighbors from agent-side LLDP.Neighbors table (provided by lldpd subagent)
 */
void AddLLDPNeighborsFromAgent(Node *node, LinkLayerNeighbors *nbs)
{
   if ((node->getCapabilities() & NC_HAS_AGENT_LLDP) == 0)
      return;

   nxlog_debug_tag(DEBUG_TAG_TOPO_LLDP, 5, L"Collecting LLDP topology information from agent for node %s [%u]", node->getName(), node->getId());

   shared_ptr<Table> table;
   if (node->getTableFromAgent(L"LLDP.Neighbors", &table) != DCE_SUCCESS)
   {
      nxlog_debug_tag(DEBUG_TAG_TOPO_LLDP, 5, L"AddLLDPNeighborsFromAgent(%s [%u]): cannot read LLDP.Neighbors table from agent", node->getName(), node->getId());
      return;
   }

   int cLocalIfIndex = table->getColumnIndex(L"LOCAL_IF_INDEX");
   int cLocalIfName = table->getColumnIndex(L"LOCAL_IF_NAME");
   int cChassisIdSubtype = table->getColumnIndex(L"CHASSIS_ID_SUBTYPE");
   int cChassisId = table->getColumnIndex(L"CHASSIS_ID");
   int cSysName = table->getColumnIndex(L"SYS_NAME");
   int cPortIdSubtype = table->getColumnIndex(L"PORT_ID_SUBTYPE");
   int cPortId = table->getColumnIndex(L"PORT_ID");
   int cPortDescr = table->getColumnIndex(L"PORT_DESCRIPTION");
   int cSysDescr = table->getColumnIndex(L"SYS_DESCRIPTION");
   int cManagementAddresses = table->getColumnIndex(L"MANAGEMENT_ADDRESSES");   // Not provided by older agents

   if ((cLocalIfIndex < 0) || (cLocalIfName < 0) || (cChassisIdSubtype < 0) || (cChassisId < 0) ||
       (cSysName < 0) || (cPortIdSubtype < 0) || (cPortId < 0))
   {
      nxlog_debug_tag(DEBUG_TAG_TOPO_LLDP, 5, L"AddLLDPNeighborsFromAgent(%s [%u]): LLDP.Neighbors is missing required columns", node->getName(), node->getId());
      return;
   }

   for(int r = 0; r < table->getNumRows(); r++)
   {
      auto observation = new LinkLayerObservation(LinkLayerDataSource::LLDP_AGENT, LL_PROTO_LLDP);
      observation->localPort = table->getAsUInt(r, cLocalIfIndex);
      observation->localPortName = table->getAsString(r, cLocalIfName, L"");

      BYTE id[256];
      size_t idLength = LldpTextToBytes(table->getAsString(r, cChassisId), id, sizeof(id));
      observation->setRemoteChassisId(table->getAsUInt(r, cChassisIdSubtype), id, idLength);
      idLength = LldpTextToBytes(table->getAsString(r, cPortId), id, sizeof(id));
      observation->setRemotePortId(table->getAsUInt(r, cPortIdSubtype), id, idLength);

      observation->remoteSystemName = table->getAsString(r, cSysName, L"");
      if (cPortDescr >= 0)
         observation->remotePortName = table->getAsString(r, cPortDescr, L"");
      if (cSysDescr >= 0)
         observation->remoteSystemDescription = table->getAsString(r, cSysDescr, L"");
      if (cManagementAddresses >= 0)
      {
         String::split(table->getAsString(r, cManagementAddresses, L""), L",", true,
            [observation] (const String& text) -> void
            {
               InetAddress addr = InetAddress::parse(text);
               if (addr.isValid())
                  observation->remoteManagementAddresses.add(addr);
            });
      }

      nbs->addObservation(observation);
   }

   nxlog_debug_tag(DEBUG_TAG_TOPO_LLDP, 5, L"Finished collecting agent LLDP topology information for node %s [%u]", node->getName(), node->getId());
}
