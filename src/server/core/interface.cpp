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
** File: interface.cpp
**
**/

#include "nxcore.h"
#include <ieee8021x.h>

/**
 * Convert interface admin state to text
 */
static const char *InterfaceAdminStateToText(InterfaceAdminState state)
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
static const char *InterfaceOperStateToText(InterfaceOperState state)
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
 * Default constructor for Interface object
 */
Interface::Interface() : super(), m_macAddress(MacAddress::ZERO), m_beforeMaintenaceData(Ownership::True)
{
   m_parentInterfaceId = 0;
   m_aggregateInterfaceId = 0;
   m_index = 0;
   m_type = IFTYPE_OTHER;
   m_mtu = 0;
   m_speed = 0;
   m_maxSpeed = 0;
   m_lastKnownSpeed = 0;
   m_inboundUtilization = -1;
   m_outboundUtilization = -1;
	m_bridgePortNumber = 0;
	m_peerNodeId = 0;
	m_peerInterfaceId = 0;
   m_peerDiscoveryProtocol = LL_PROTO_UNKNOWN;
   m_peerLastUpdated = 0;
   m_adminState = IF_ADMIN_STATE_UNKNOWN;
   m_operState = IF_OPER_STATE_UNKNOWN;
   m_pendingOperState = IF_OPER_STATE_UNKNOWN;
   m_confirmedOperState = IF_OPER_STATE_UNKNOWN;
	m_dot1xPaeAuthState = PAE_STATE_UNKNOWN;
	m_dot1xBackendAuthState = BACKEND_STATE_UNKNOWN;
   m_lastDownEventId = 0;
	m_pendingStatus = -1;
	m_statusPollCount = 0;
   m_operStatePollCount = 0;
	m_requiredPollCount = 0;	// Use system default
	m_zoneUIN = 0;
   m_ifTableSuffixLen = 0;
   m_ifTableSuffix = nullptr;
   m_vlans = nullptr;
   m_lastKnownOperState = IF_OPER_STATE_UNKNOWN;
   m_lastKnownAdminState = IF_ADMIN_STATE_UNKNOWN;
   m_ospfArea = 0;
   m_ospfType = OSPFInterfaceType::UNKNOWN;
   m_ospfState = OSPFInterfaceState::UNKNOWN;
   m_stpPortState = SpanningTreePortState::UNKNOWN;
}

/**
 * Constructor for "fake" interface object
 */
Interface::Interface(const InetAddressList& addrList, int32_t zoneUIN, bool bSyntheticMask)
          : super(), m_macAddress(MacAddress::ZERO), m_description(_T("unknown")), m_ifName(_T("unknown")), m_beforeMaintenaceData(Ownership::True)
{
   m_parentInterfaceId = 0;
   m_aggregateInterfaceId = 0;
   m_flags = IF_PSEUDO | (bSyntheticMask ? IF_SYNTHETIC_MASK : 0);
   if (addrList.isLoopbackOnly())
		m_flags |= IF_LOOPBACK;

	_tcscpy(m_name, _T("unknown"));
   m_ipAddressList.add(addrList);
   m_index = 1;
   m_type = IFTYPE_OTHER;
   m_mtu = 0;
   m_speed = 0;
   m_maxSpeed = 0;
   m_lastKnownSpeed = 0;
   m_inboundUtilization = -1;
   m_outboundUtilization = -1;
	m_bridgePortNumber = 0;
	m_peerNodeId = 0;
	m_peerInterfaceId = 0;
   m_peerDiscoveryProtocol = LL_PROTO_UNKNOWN;
   m_peerLastUpdated = 0;
   m_adminState = IF_ADMIN_STATE_UNKNOWN;
   m_operState = IF_OPER_STATE_UNKNOWN;
   m_pendingOperState = IF_OPER_STATE_UNKNOWN;
   m_confirmedOperState = IF_OPER_STATE_UNKNOWN;
	m_dot1xPaeAuthState = PAE_STATE_UNKNOWN;
	m_dot1xBackendAuthState = BACKEND_STATE_UNKNOWN;
   m_lastDownEventId = 0;
	m_pendingStatus = -1;
   m_statusPollCount = 0;
   m_operStatePollCount = 0;
	m_requiredPollCount = 0;	// Use system default
	m_zoneUIN = zoneUIN;
   m_isUnpublished = true;
   m_ifTableSuffixLen = 0;
   m_ifTableSuffix = nullptr;
   m_vlans = nullptr;
   m_lastKnownOperState = IF_OPER_STATE_UNKNOWN;
   m_lastKnownAdminState = IF_ADMIN_STATE_UNKNOWN;
   m_ospfArea = 0;
   m_ospfType = OSPFInterfaceType::UNKNOWN;
   m_ospfState = OSPFInterfaceState::UNKNOWN;
   m_stpPortState = SpanningTreePortState::UNKNOWN;
   setCreationTime();
}

/**
 * Constructor for normal interface object
 */
Interface::Interface(const TCHAR *objectName, const TCHAR *ifName, const TCHAR *description, uint32_t index, const InetAddressList& addrList, uint32_t ifType, int32_t zoneUIN)
          : super(), m_macAddress(MacAddress::ZERO), m_description(description), m_ifName(ifName), m_beforeMaintenaceData(Ownership::True)
{
   if ((ifType == IFTYPE_SOFTWARE_LOOPBACK) || addrList.isLoopbackOnly())
      m_flags = IF_LOOPBACK;
   else
      m_flags = 0;

   m_parentInterfaceId = 0;
   m_aggregateInterfaceId = 0;
   _tcslcpy(m_name, objectName, MAX_OBJECT_NAME);
   m_index = index;
   m_type = ifType;
   m_mtu = 0;
   m_speed = 0;
   m_maxSpeed = 0;
   m_lastKnownSpeed = 0;
   m_inboundUtilization = -1;
   m_outboundUtilization = -1;
   m_ipAddressList.add(addrList);
	m_bridgePortNumber = 0;
	m_peerNodeId = 0;
	m_peerInterfaceId = 0;
   m_adminState = IF_ADMIN_STATE_UNKNOWN;
   m_operState = IF_OPER_STATE_UNKNOWN;
   m_pendingOperState = IF_OPER_STATE_UNKNOWN;
   m_confirmedOperState = IF_OPER_STATE_UNKNOWN;
   m_peerDiscoveryProtocol = LL_PROTO_UNKNOWN;
   m_peerLastUpdated = 0;
	m_dot1xPaeAuthState = PAE_STATE_UNKNOWN;
	m_dot1xBackendAuthState = BACKEND_STATE_UNKNOWN;
   m_lastDownEventId = 0;
	m_pendingStatus = -1;
   m_statusPollCount = 0;
   m_operStatePollCount = 0;
	m_requiredPollCount = 0;	// Use system default
	m_zoneUIN = zoneUIN;
   m_isUnpublished = true;
   m_ifTableSuffixLen = 0;
   m_ifTableSuffix = nullptr;
   m_vlans = nullptr;
   m_lastKnownOperState = IF_OPER_STATE_UNKNOWN;
   m_lastKnownAdminState = IF_ADMIN_STATE_UNKNOWN;
   m_ospfArea = 0;
   m_ospfType = OSPFInterfaceType::UNKNOWN;
   m_ospfState = OSPFInterfaceState::UNKNOWN;
   m_stpPortState = SpanningTreePortState::UNKNOWN;
   setCreationTime();
}

/**
 * Interface class destructor
 */
Interface::~Interface()
{
   MemFree(m_ifTableSuffix);
   delete m_vlans;
}

/**
 * Create object from database record
 */
bool Interface::loadFromDatabase(DB_HANDLE hdb, uint32_t id, DB_STATEMENT *preparedStatements)
{
   bool success = false;

   m_id = id;

   if (!loadCommonProperties(hdb, preparedStatements))
      return false;

	DB_STATEMENT hStmt = PrepareObjectLoadStatement(hdb, preparedStatements, LSI_INTERFACE,
		L"SELECT if_type,if_index,node_id,mac_addr,required_polls,bridge_port,phy_chassis,phy_module,"
		L"phy_pic,phy_port,peer_node_id,peer_if_id,description,if_name,if_alias,dot1x_pae_state,dot1x_backend_state,"
		L"admin_state,oper_state,peer_proto,mtu,speed,parent_iface,last_known_oper_state,last_known_admin_state,"
      L"ospf_area,ospf_if_type,ospf_if_state,stp_port_state,peer_last_updated,max_speed,iftable_suffix,"
      L"state_before_maintenance,last_known_speed,phy_lane,phy_location_valid,aggregate_iface FROM interfaces WHERE id=?");
	if (hStmt == nullptr)
		return false;
	DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, m_id);

	DB_RESULT hResult = DBSelectPrepared(hStmt);
   if (hResult == nullptr)
      return false;     // Query failed

   if (DBGetNumRows(hResult) != 0)
   {
      m_type = DBGetFieldULong(hResult, 0, 0);
      m_index = DBGetFieldULong(hResult, 0, 1);
      uint32_t nodeId = DBGetFieldULong(hResult, 0, 2);
      m_macAddress = DBGetFieldMacAddr(hResult, 0, 3);
      m_requiredPollCount = DBGetFieldLong(hResult, 0, 4);
		m_bridgePortNumber = DBGetFieldULong(hResult, 0, 5);
		m_physicalLocation.chassis = DBGetFieldULong(hResult, 0, 6);
		m_physicalLocation.module = DBGetFieldULong(hResult, 0, 7);
		m_physicalLocation.pic = DBGetFieldULong(hResult, 0, 8);
		m_physicalLocation.port = DBGetFieldULong(hResult, 0, 9);
      m_physicalLocation.lane = static_cast<int8_t>(DBGetFieldLong(hResult, 0, 34));
      m_physicalLocation.valid = (DBGetFieldLong(hResult, 0, 35) != 0);
		m_peerNodeId = DBGetFieldULong(hResult, 0, 10);
		m_peerInterfaceId = DBGetFieldULong(hResult, 0, 11);
		m_description = DBGetFieldAsSharedString(hResult, 0, 12);
      m_ifName = DBGetFieldAsSharedString(hResult, 0, 13);
      m_ifAlias = DBGetFieldAsSharedString(hResult, 0, 14);
		m_dot1xPaeAuthState = static_cast<int16_t>(DBGetFieldLong(hResult, 0, 15));
		m_dot1xBackendAuthState = static_cast<int16_t>(DBGetFieldLong(hResult, 0, 16));
		m_adminState = static_cast<int16_t>(DBGetFieldLong(hResult, 0, 17));
		m_operState = static_cast<int16_t>(DBGetFieldLong(hResult, 0, 18));
		m_confirmedOperState = m_operState;
		m_peerDiscoveryProtocol = static_cast<LinkLayerProtocol>(DBGetFieldLong(hResult, 0, 19));
		m_mtu = DBGetFieldULong(hResult, 0, 20);
      m_speed = DBGetFieldUInt64(hResult, 0, 21);
      m_parentInterfaceId = DBGetFieldULong(hResult, 0, 22);
      m_aggregateInterfaceId = DBGetFieldULong(hResult, 0, 36);
      m_lastKnownOperState = static_cast<int16_t>(DBGetFieldLong(hResult, 0, 23));
      m_lastKnownAdminState = static_cast<int16_t>(DBGetFieldLong(hResult, 0, 24));
      m_ospfArea = DBGetFieldIPAddr(hResult, 0, 25);
      m_ospfType = static_cast<OSPFInterfaceType>(DBGetFieldLong(hResult, 0, 26));
      m_ospfState = static_cast<OSPFInterfaceState>(DBGetFieldLong(hResult, 0, 27));
      m_stpPortState = static_cast<SpanningTreePortState>(DBGetFieldLong(hResult, 0, 28));
      m_peerLastUpdated = static_cast<time_t>(DBGetFieldInt64(hResult, 0, 29));
      m_maxSpeed = DBGetFieldUInt64(hResult, 0, 30);
      m_lastKnownSpeed = DBGetFieldUInt64(hResult, 0, 33);

      wchar_t suffixText[128];
      DBGetField(hResult, 0, 31, suffixText, 128);
      Trim(suffixText);
      if (suffixText[0] != 0)
      {
         uint32_t suffix[16];
         size_t l = SnmpParseOID(suffixText, suffix, 16);
         if (l > 0)
         {
            m_ifTableSuffixLen = (int)l;
            m_ifTableSuffix = MemCopyArray(suffix, l);
         }
      }

      // Parse data in format: nodeId:status:operState:adminState:dot1xPaeAuthState:dot1xBackendAuthState:stpPortState;...
      String beforeMaintenaceData = DBGetFieldAsString(hResult, 0, 32);
      if (!beforeMaintenaceData.isEmpty())
      {
         StringList nodes = beforeMaintenaceData.split(L";");
         for (int i = 0; i < nodes.size(); i++)
         {
            StringList fields = String(nodes.get(i)).split(L":");
            if (fields.size() >= 7)
            {
               uint32_t nodeId = wcstoul(fields.get(0), nullptr, 0);
               if (nodeId == 0)
                  continue; // skip empty nodeId

               InterfaceState *state = new InterfaceState();
               state->status = wcstoul(fields.get(1), nullptr, 0);
               state->operState = wcstoul(fields.get(2), nullptr, 0);
               state->adminState = wcstoul(fields.get(3), nullptr, 0);
               state->dot1xPaeAuthState = wcstoul(fields.get(4), nullptr, 0);
               state->dot1xBackendAuthState = wcstoul(fields.get(5), nullptr, 0);
               state->stpPortState = static_cast<SpanningTreePortState>(wcstoul(fields.get(6), nullptr, 0));

               m_beforeMaintenaceData.set(nodeId, state);
            }
         }
      }

      // Link interface to node
      if (!m_isDeleted)
      {
         shared_ptr<NetObj> object = FindObjectById(nodeId, OBJECT_NODE);
         if (object != nullptr)
         {
            linkObjects(object, self());
            m_zoneUIN = static_cast<Node*>(object.get())->getZoneUIN();
            success = true;
         }
         else
         {
            nxlog_write(NXLOG_ERROR, L"Inconsistent database: interface %s [%u] linked to non-existent node [%u]", m_name, m_id, nodeId);
         }
      }
      else
      {
         success = true;
      }
   }

   DBFreeResult(hResult);

	// Read VLANs
   hStmt = PrepareObjectLoadStatement(hdb, preparedStatements, LSI_IF_VLANS, L"SELECT vlan_id FROM interface_vlan_list WHERE iface_id=? ORDER BY vlan_id");
   if (hStmt != nullptr)
   {
      DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, m_id);
      hResult = DBSelectPrepared(hStmt);
      if (hResult != nullptr)
      {
         int count = DBGetNumRows(hResult);
         if (count > 0)
         {
            m_vlans = new IntegerArray<uint32_t>(count);
            for (int i = 0; i < count; i++)
            {
               m_vlans->add(DBGetFieldULong(hResult, i, 0));
            }
         }
         DBFreeResult(hResult);
      }
   }

   // Read IP addresses
   hStmt = PrepareObjectLoadStatement(hdb, preparedStatements, LSI_IF_ADDRESSES, _T("SELECT ip_addr,ip_netmask FROM interface_address_list WHERE iface_id=?"));
   if (hStmt != nullptr)
   {
      DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, m_id);
      hResult = DBSelectPrepared(hStmt);
      if (hResult != nullptr)
      {
         int count = DBGetNumRows(hResult);
         for(int i = 0; i < count; i++)
         {
            InetAddress addr = DBGetFieldInetAddr(hResult, i, 0);
            addr.setMaskBits(DBGetFieldLong(hResult, i, 1));
            if (addr.isValid())
               m_ipAddressList.add(addr);
         }
         DBFreeResult(hResult);
      }
   }

   // Load access list
   loadACLFromDB(hdb, preparedStatements);

	// Validate loopback flag
	if (m_type == IFTYPE_SOFTWARE_LOOPBACK)
   {
		m_flags |= IF_LOOPBACK;
   }
   else
   {
      int count = 0;
      for(int i = 0; i < m_ipAddressList.size(); i++)
      {
         if (m_ipAddressList.get(i).isLoopback())
            count++;
      }
      if ((count > 0) && (count == m_ipAddressList.size())) // all loopback addresses
   		m_flags |= IF_LOOPBACK;
      else
         m_flags &= ~IF_LOOPBACK;
   }

   return success;
}

/**
 * Save interface object to database
 */
bool Interface::saveToDatabase(DB_HANDLE hdb)
{
   bool success = super::saveToDatabase(hdb);
   if (success && (m_modified & MODIFY_INTERFACE_PROPERTIES))
   {
      uint32_t nodeId = getParentNodeId();

      static const wchar_t *columns[] = {
         L"node_id", L"if_type", L"if_index", L"mac_addr", L"required_polls", L"bridge_port",
         L"phy_chassis", L"phy_module", L"phy_pic", L"phy_port", L"peer_node_id", L"peer_if_id",
         L"description", L"admin_state", L"oper_state", L"dot1x_pae_state", L"dot1x_backend_state",
         L"peer_proto", L"mtu", L"speed", L"parent_iface", L"iftable_suffix", L"last_known_oper_state",
         L"last_known_admin_state", L"if_alias", L"ospf_area", L"ospf_if_type", L"ospf_if_state",
         L"stp_port_state", L"if_name", L"peer_last_updated", L"max_speed", L"state_before_maintenance",
         L"last_known_speed", L"phy_lane", L"phy_location_valid", L"aggregate_iface",
         nullptr
      };

      DB_STATEMENT hStmt = DBPrepareMerge(hdb, L"interfaces", L"id", m_id, columns);
      if (hStmt != nullptr)
      {
         TCHAR ospfArea[16];

         lockProperties();

         DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, nodeId);
         DBBind(hStmt, 2, DB_SQLTYPE_INTEGER, m_type);
         DBBind(hStmt, 3, DB_SQLTYPE_INTEGER, m_index);
         DBBind(hStmt, 4, DB_SQLTYPE_VARCHAR, m_macAddress);
         DBBind(hStmt, 5, DB_SQLTYPE_INTEGER, m_requiredPollCount);
         DBBind(hStmt, 6, DB_SQLTYPE_INTEGER, m_bridgePortNumber);
         DBBind(hStmt, 7, DB_SQLTYPE_INTEGER, m_physicalLocation.chassis);
         DBBind(hStmt, 8, DB_SQLTYPE_INTEGER, m_physicalLocation.module);
         DBBind(hStmt, 9, DB_SQLTYPE_INTEGER, m_physicalLocation.pic);
         DBBind(hStmt, 10, DB_SQLTYPE_INTEGER, m_physicalLocation.port);
         DBBind(hStmt, 11, DB_SQLTYPE_INTEGER, m_peerNodeId);
         DBBind(hStmt, 12, DB_SQLTYPE_INTEGER, m_peerInterfaceId);
         DBBind(hStmt, 13, DB_SQLTYPE_VARCHAR, m_description, DB_BIND_STATIC, MAX_DB_STRING - 1);
         DBBind(hStmt, 14, DB_SQLTYPE_INTEGER, static_cast<uint32_t>(m_adminState));
         DBBind(hStmt, 15, DB_SQLTYPE_INTEGER, static_cast<uint32_t>(m_operState));
         DBBind(hStmt, 16, DB_SQLTYPE_INTEGER, static_cast<uint32_t>(m_dot1xPaeAuthState));
         DBBind(hStmt, 17, DB_SQLTYPE_INTEGER, static_cast<uint32_t>(m_dot1xBackendAuthState));
         DBBind(hStmt, 18, DB_SQLTYPE_INTEGER, static_cast<int32_t>(m_peerDiscoveryProtocol));
         DBBind(hStmt, 19, DB_SQLTYPE_INTEGER, m_mtu);
         DBBind(hStmt, 20, DB_SQLTYPE_BIGINT, m_speed);
         DBBind(hStmt, 21, DB_SQLTYPE_INTEGER, m_parentInterfaceId);
         if (m_ifTableSuffixLen > 0)
         {
            TCHAR buffer[128];
            DBBind(hStmt, 22, DB_SQLTYPE_VARCHAR, SnmpConvertOIDToText(m_ifTableSuffixLen, m_ifTableSuffix, buffer, 128), DB_BIND_TRANSIENT);
         }
         else
         {
            DBBind(hStmt, 22, DB_SQLTYPE_VARCHAR, L"", DB_BIND_STATIC);
         }
         DBBind(hStmt, 23, DB_SQLTYPE_INTEGER, static_cast<uint32_t>(m_lastKnownOperState));
         DBBind(hStmt, 24, DB_SQLTYPE_INTEGER, static_cast<uint32_t>(m_lastKnownAdminState));
         DBBind(hStmt, 25, DB_SQLTYPE_VARCHAR, m_ifAlias, DB_BIND_STATIC, MAX_DB_STRING - 1);
         if (m_flags & IF_OSPF_INTERFACE)
            DBBind(hStmt, 26, DB_SQLTYPE_VARCHAR, IpToStr(m_ospfArea, ospfArea), DB_BIND_STATIC);
         else
            DBBind(hStmt, 26, DB_SQLTYPE_VARCHAR, L"", DB_BIND_STATIC);
         DBBind(hStmt, 27, DB_SQLTYPE_INTEGER, static_cast<uint32_t>(m_ospfType));
         DBBind(hStmt, 28, DB_SQLTYPE_INTEGER, static_cast<uint32_t>(m_ospfState));
         DBBind(hStmt, 29, DB_SQLTYPE_INTEGER, static_cast<uint32_t>(m_stpPortState));
         DBBind(hStmt, 30, DB_SQLTYPE_VARCHAR, m_ifName, DB_BIND_STATIC, MAX_DB_STRING - 1);
         DBBind(hStmt, 31, DB_SQLTYPE_INTEGER, static_cast<uint32_t>(m_peerLastUpdated));
         DBBind(hStmt, 32, DB_SQLTYPE_BIGINT, m_maxSpeed);

         //Serialize data in format: nodeId:status:operState:adminState:dot1xPaeAuthState:dot1xBackendAuthState:stpPortState;...
         StringBuffer dataBeforeMaintenance;
         m_beforeMaintenaceData.forEach([&dataBeforeMaintenance](const uint32_t& nodeId, InterfaceState *state) {
            dataBeforeMaintenance.appendFormattedString(_T("%u:%u:%u:%u:%u:%u:%u;"),
               nodeId, state->status, state->operState, state->adminState,
               state->dot1xPaeAuthState, state->dot1xBackendAuthState, state->stpPortState);
            return EnumerationCallbackResult::_CONTINUE;
         });
         DBBind(hStmt, 33, DB_SQLTYPE_VARCHAR, dataBeforeMaintenance.cstr(), DB_BIND_STATIC, MAX_DB_STRING - 1);
         DBBind(hStmt, 34, DB_SQLTYPE_BIGINT, m_lastKnownSpeed);
         DBBind(hStmt, 35, DB_SQLTYPE_INTEGER, static_cast<int32_t>(m_physicalLocation.lane));
         DBBind(hStmt, 36, DB_SQLTYPE_VARCHAR, m_physicalLocation.valid ? L"1" : L"0", DB_BIND_STATIC);
         DBBind(hStmt, 37, DB_SQLTYPE_INTEGER, m_aggregateInterfaceId);

         DBBind(hStmt, 38, DB_SQLTYPE_INTEGER, m_id);

         success = DBExecute(hStmt);
         DBFreeStatement(hStmt);

         unlockProperties();
      }
      else
      {
         success = false;
      }

      // Save VLAN list
      if (success)
      {
         success = executeQueryOnObject(hdb, L"DELETE FROM interface_vlan_list WHERE iface_id=?");
         lockProperties();
         if (success && (m_vlans != nullptr) && !m_vlans->isEmpty())
         {
            hStmt = DBPrepare(hdb, L"INSERT INTO interface_vlan_list (iface_id,vlan_id) VALUES (?,?)", m_vlans->size() > 1);
            if (hStmt != nullptr)
            {
               DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, m_id);
               for(int i = 0; (i < m_vlans->size()) && success; i++)
               {
                  DBBind(hStmt, 2, DB_SQLTYPE_INTEGER, m_vlans->get(i));
                  success = DBExecute(hStmt);
               }
               DBFreeStatement(hStmt);
            }
            else
            {
               success = false;
            }
         }
         unlockProperties();
      }

      // Save IP addresses
      if (success)
      {
         success = executeQueryOnObject(hdb, _T("DELETE FROM interface_address_list WHERE iface_id = ?"));
         lockProperties();
         if (success && (m_ipAddressList.size() > 0))
         {
            hStmt = DBPrepare(hdb, _T("INSERT INTO interface_address_list (iface_id,ip_addr,ip_netmask) VALUES (?,?,?)"), m_ipAddressList.size() > 1);
            if (hStmt != nullptr)
            {
               DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, m_id);
               const ObjectArray<InetAddress>& list = m_ipAddressList.getList();
               for(int i = 0; (i < m_ipAddressList.size()) && success; i++)
               {
                  InetAddress *a = list.get(i);
                  TCHAR buffer[64];
                  DBBind(hStmt, 2, DB_SQLTYPE_VARCHAR, a->toString(buffer), DB_BIND_STATIC);
                  DBBind(hStmt, 3, DB_SQLTYPE_INTEGER, a->getMaskBits());
                  success = DBExecute(hStmt);
               }
               DBFreeStatement(hStmt);
            }
            else
            {
               success = false;
            }
         }
         unlockProperties();
      }
   }
   else
   {
      success = true;
   }
   return success;
}

/**
 * Save runtime data to database. Called only on server shutdown to save
 * less important but frequently changing runtime data when it is not feasible
 * to mark object as modified on each change of such data.
 */
bool Interface::saveRuntimeData(DB_HANDLE hdb)
{
   if (!super::saveRuntimeData(hdb))
      return false;

   bool success = true;
   if ((m_peerNodeId != 0) && (m_peerLastUpdated != 0))
   {
      DB_STATEMENT hStmt = DBPrepare(hdb, _T("UPDATE interfaces SET peer_last_updated=? WHERE id=?"));
      if (hStmt == nullptr)
         return false;

      DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, static_cast<uint32_t>(m_peerLastUpdated));
      DBBind(hStmt, 2, DB_SQLTYPE_INTEGER, m_id);
      success = DBExecute(hStmt);
      DBFreeStatement(hStmt);
   }
   return success;
}

/**
 * Delete interface object from database
 */
bool Interface::deleteFromDatabase(DB_HANDLE hdb)
{
   bool success = super::deleteFromDatabase(hdb);
   if (success)
      success = executeQueryOnObject(hdb, L"DELETE FROM interfaces WHERE id=?");
   if (success)
      success = executeQueryOnObject(hdb, L"DELETE FROM interface_address_list WHERE iface_id=?");
   if (success)
      success = executeQueryOnObject(hdb, L"DELETE FROM interface_vlan_list WHERE iface_id=?");
   return success;
}

/**
 * Save interface status before maintenance to regenerate events on maintenance end.
 */
void Interface::saveStateBeforeMaintenance(uint32_t nodeId)
{
   lockProperties();
   InterfaceState *state = new InterfaceState();
   state->status = m_status;
   state->operState = m_lastKnownOperState;
   state->adminState = m_lastKnownAdminState;
   state->dot1xPaeAuthState = m_dot1xPaeAuthState;
   state->dot1xBackendAuthState = m_dot1xBackendAuthState;
   state->stpPortState = m_stpPortState;

   m_beforeMaintenaceData.set(nodeId, state);
   setModified(MODIFY_INTERFACE_PROPERTIES);
   unlockProperties();
}

/**
 * Convert interface status to event
 */
static uint32_t statusToEvent[] =
{
   EVENT_INTERFACE_UP,       // Normal
   EVENT_INTERFACE_UP,       // Warning
   EVENT_INTERFACE_UP,       // Minor
   EVENT_INTERFACE_DOWN,     // Major
   EVENT_INTERFACE_DOWN,     // Critical
   EVENT_INTERFACE_UNKNOWN,  // Unknown
   EVENT_INTERFACE_UNMANAGED,// Unmanaged
   EVENT_INTERFACE_DISABLED, // Disabled
   EVENT_INTERFACE_TESTING   // Testing
};
static uint32_t statusToEventInverted[] =
{
   EVENT_INTERFACE_EXPECTED_DOWN, // Normal
   EVENT_INTERFACE_EXPECTED_DOWN, // Warning
   EVENT_INTERFACE_EXPECTED_DOWN, // Minor
   EVENT_INTERFACE_UNEXPECTED_UP, // Major
   EVENT_INTERFACE_UNEXPECTED_UP, // Critical
   EVENT_INTERFACE_UNKNOWN,       // Unknown
   EVENT_INTERFACE_UNMANAGED,     // Unmanaged
   EVENT_INTERFACE_DISABLED,      // Disabled
   EVENT_INTERFACE_TESTING        // Testing
};

/**
 * Expected interface state text
 */
static const TCHAR *s_expectedStateText[] =
{
   _T("UP"),
   _T("DOWN"),
   _T("IGNORE"),
   _T("AUTO")
};

/**
 * Interface flags as named booleans in JSON. Flags from IF_USER_FLAGS_MASK can be changed by user,
 * other flags are maintained by server.
 */
static const FlagNameMapping s_flags[] =
{
   { IF_EXCLUDE_FROM_TOPOLOGY, "excludeFromTopology" },
   { IF_INCLUDE_IN_ICMP_POLL, "includeInIcmpPoll" },
   { IF_DISABLE_SNMP_STATUS_POLL, "disableSnmpStatusPoll" },
   { IF_DISABLE_ICMP_STATUS_POLL, "disableIcmpStatusPoll" },
   { IF_DISABLE_AGENT_STATUS_POLL, "disableAgentStatusPoll" },
   { IF_SYNTHETIC_MASK, "syntheticMask" },
   { IF_PHYSICAL_PORT, "physicalPort" },
   { IF_LOOPBACK, "loopback" },
   { IF_CREATED_MANUALLY, "manuallyCreated" },
   { IF_PEER_REFLECTION, "peerReflection" },
   { IF_OSPF_INTERFACE, "ospf" },
   { IF_PSEUDO, "pseudo" },
   { 0, nullptr }
};

/**
 * PAE state text
 */
static const TCHAR *paeStateText[] =
{
   _T("UNKNOWN"),
   _T("INITIALIZE"),
   _T("DISCONNECTED"),
   _T("CONNECTING"),
   _T("AUTHENTICATING"),
   _T("AUTHENTICATED"),
   _T("ABORTING"),
   _T("HELD"),
   _T("FORCE AUTH"),
   _T("FORCE UNAUTH"),
   _T("RESTART")
};
static const TCHAR *backendStateText[] =
{
   _T("UNKNOWN"),
   _T("REQUEST"),
   _T("RESPONSE"),
   _T("SUCCESS"),
   _T("FAIL"),
   _T("TIMEOUT"),
   _T("IDLE"),
   _T("INITIALIZE"),
   _T("IGNORE")
};
#define PAE_STATE_TEXT(x) ((((int)(x) <= PAE_STATE_RESTART) && ((int)(x) >= 0)) ? paeStateText[(int)(x)] : paeStateText[0])
#define BACKEND_STATE_TEXT(x) ((((int)(x) <= BACKEND_STATE_IGNORE) && ((int)(x) >= 0)) ? backendStateText[(int)(x)] : backendStateText[0])

/**
 * Generate events for interface after maintenance end.
 */
void Interface::generateEventsAfterMaintenace(uint32_t parentId)
{
   lockProperties();
   InterfaceState *state = m_beforeMaintenaceData.get(parentId);
   if (state == nullptr)
   {
      unlockProperties();
      return;
   }

   shared_ptr<Node> node = getParentNode();
   if (node == nullptr)
   {
      unlockProperties();
      m_beforeMaintenaceData.remove(parentId);
      return;
   }

   int expectedState = (m_flags & IF_EXPECTED_STATE_MASK) >> 28;
   int requiredPolls = (m_requiredPollCount > 0) ? m_requiredPollCount :
                       ((node->getRequiredPollCount() > 0) ? node->getRequiredPollCount() : g_requiredPolls);
   if ((state->status != m_status) && (m_statusPollCount >= requiredPolls) && (expectedState != IF_EXPECTED_STATE_IGNORE))
   {
      if ((m_lastKnownOperState == IF_OPER_STATE_UNKNOWN || m_lastKnownOperState != static_cast<int16_t>(state->operState)) ||
         (m_lastKnownAdminState == IF_ADMIN_STATE_UNKNOWN || m_lastKnownAdminState != static_cast<int16_t>(state->adminState)))
      {
         const InetAddress& addr = m_ipAddressList.getFirstUnicastAddress();
         // Report current speed when interface is up, last known speed otherwise (current speed is unavailable while down)
         uint64_t eventSpeed = (m_lastKnownOperState == IF_OPER_STATE_UP) ? m_speed : m_lastKnownSpeed;
         EventBuilder((expectedState == IF_EXPECTED_STATE_DOWN) ? statusToEventInverted[m_status] : statusToEvent[m_status], parentId)
           .param(_T("interfaceObjectId"), m_id)
           .param(_T("interfaceName"), m_name)
           .param(_T("interfaceIpAddress"), addr)
           .param(_T("interfaceNetMask"), addr.getMaskBits())
           .param(_T("interfaceIndex"), m_index)
           .param(_T("interfaceSpeed"), eventSpeed)
           .param(_T("interfaceSpeedText"), FormatNumber(static_cast<double>(eventSpeed), false, 0, -3, _T("bps")))
           .post();
      }
   }

   if (state->dot1xPaeAuthState != m_dot1xPaeAuthState)
   {
      EventBuilder(EVENT_8021X_PAE_STATE_CHANGED, parentId)
         .param(_T("newPaeStateCode"), m_dot1xPaeAuthState)
         .param(_T("newPaeStateText"), PAE_STATE_TEXT(m_dot1xPaeAuthState))
         .param(_T("oldPaeStateCode"), static_cast<uint32_t>(state->dot1xPaeAuthState))
         .param(_T("oldPaeStateText"), PAE_STATE_TEXT(state->dot1xPaeAuthState))
         .param(_T("interfaceIndex"), m_index)
         .param(_T("interfaceName"), m_name)
         .post();

      if (m_dot1xPaeAuthState == PAE_STATE_FORCE_UNAUTH)
      {
         EventBuilder(EVENT_8021X_PAE_FORCE_UNAUTH, parentId)
            .param(L"interfaceIndex", m_index)
            .param(L"interfaceName", m_name)
            .post();
      }
   }

   if (state->dot1xBackendAuthState != m_dot1xBackendAuthState)
   {
      EventBuilder(EVENT_8021X_BACKEND_STATE_CHANGED, parentId)
         .param(_T("newBackendStateCode"), m_dot1xBackendAuthState)
         .param(_T("newBackendStateText"), BACKEND_STATE_TEXT(m_dot1xBackendAuthState))
         .param(_T("oldBackendStateCode"), (UINT32)state->dot1xBackendAuthState)
         .param(_T("oldBackendStateText"), BACKEND_STATE_TEXT(state->dot1xBackendAuthState))
         .param(_T("interfaceIndex"), m_index)
         .param(_T("interfaceName"), m_name)
         .post();
      if (m_dot1xBackendAuthState == BACKEND_STATE_FAIL)
      {
         EventBuilder(EVENT_8021X_AUTH_FAILED, parentId)
            .param(_T("interfaceIndex"), m_index)
            .param(_T("interfaceName"), m_name)
            .post();
      }
      else if (m_dot1xBackendAuthState == BACKEND_STATE_TIMEOUT)
      {
         EventBuilder(EVENT_8021X_AUTH_TIMEOUT, parentId)
            .param(_T("interfaceIndex"), m_index)
            .param(_T("interfaceName"), m_name)
            .post();
      }
   }

   if (state->stpPortState != m_stpPortState)
   {
      EventBuilder(EVENT_IF_STP_STATE_CHANGED, parentId)
         .param(_T("ifIndex"), m_index)
         .param(_T("ifName"), m_name)
         .param(_T("oldState"), static_cast<int>(state->stpPortState))
         .param(_T("oldStateText"), STPPortStateToText(state->stpPortState))
         .param(_T("newState"), static_cast<int>(m_stpPortState))
         .param(_T("newStateText"), STPPortStateToText(m_stpPortState))
         .post();
   }

   m_beforeMaintenaceData.remove(parentId);
   setModified(MODIFY_INTERFACE_PROPERTIES);
   unlockProperties();
}


/**
 * Perform status poll on interface
 */
void Interface::statusPoll(PollOutputWriter *output, ObjectQueue<Event> *eventQueue, Cluster *cluster, SNMP_Transport *snmpTransport, bool agentReachable)
{
   if (IsShutdownInProgress())
      return;

   shared_ptr<Node> node = getParentNode();
   if (node == nullptr)
   {
      m_status = STATUS_UNKNOWN;
      return;     // Cannot find parent node, which is VERY strange
   }

   // Interface is polled within parent node status poll, so writer is set and cleared under node's poller lock
   m_pollOutputWriter = output;
   sendPollerMsg(_T("   Starting status poll on interface %s"), m_name);
   sendPollerMsg(_T("      Current interface status is %s"), GetStatusAsText(m_status, true));

	InterfaceAdminState adminState = IF_ADMIN_STATE_UNKNOWN;
	InterfaceOperState operState = IF_OPER_STATE_UNKNOWN;
	uint64_t speed = m_speed;
   bool needPoll = true;

   // Poll interface using different methods
   if (!(m_flags & IF_DISABLE_AGENT_STATUS_POLL) && node->isNativeAgent() &&
       (!(node->getFlags() & NF_DISABLE_NXCP)) && (!(node->getState() & NSF_AGENT_UNREACHABLE)) && agentReachable)
   {
      sendPollerMsg(_T("      Retrieving interface status from NetXMS agent"));
      node->getInterfaceStateFromAgent(m_index, &adminState, &operState, &speed);
		nxlog_debug_tag(DEBUG_TAG_STATUS_POLL, 7, _T("Interface::StatusPoll(%d,%s): new state from NetXMS agent: adminState=%d operState=%d speed=") UINT64_FMT, m_id, m_name, adminState, operState, speed);
		if ((adminState != IF_ADMIN_STATE_UNKNOWN) && (operState != IF_OPER_STATE_UNKNOWN))
		{
			sendPollerMsg(PollOutputLevel::INFO, _T("      Interface status retrieved from NetXMS agent"));
         needPoll = false;
		}
		else
		{
			sendPollerMsg(PollOutputLevel::WARNING, _T("      Unable to retrieve interface status from NetXMS agent"));
		}
   }

   if (needPoll && !(m_flags & IF_DISABLE_SNMP_STATUS_POLL) && node->isSNMPSupported() &&
       (!(node->getFlags() & NF_DISABLE_SNMP)) && (!(node->getState() & NSF_SNMP_UNREACHABLE)) &&
		 (snmpTransport != nullptr))
   {
      sendPollerMsg(_T("      Retrieving interface status from SNMP agent"));
      node->getInterfaceStateFromSNMP(snmpTransport, *this, &adminState, &operState, &speed);
      nxlog_debug_tag(DEBUG_TAG_STATUS_POLL, 7, _T("Interface::StatusPoll(%d,%s): new state from SNMP: adminState=%d operState=%d speed=") UINT64_FMT, m_id, m_name, adminState, operState, speed);
		if ((adminState != IF_ADMIN_STATE_UNKNOWN) && (operState != IF_OPER_STATE_UNKNOWN))
		{
			sendPollerMsg(PollOutputLevel::INFO, _T("      Interface status retrieved from SNMP agent"));
         needPoll = false;
		}
		else
		{
			sendPollerMsg(PollOutputLevel::WARNING, _T("      Unable to retrieve interface status from SNMP agent"));
		}
   }

   if (needPoll && node->getInterfaceStateFromDriver(*this, &adminState, &operState, &speed))
   {
      nxlog_debug_tag(DEBUG_TAG_STATUS_POLL, 7, L"Interface::StatusPoll(%d,%s): new state from network device driver: adminState=%d operState=%d speed=" UINT64_FMT, m_id, m_name, adminState, operState, speed);
      if ((adminState != IF_ADMIN_STATE_UNKNOWN) && (operState != IF_OPER_STATE_UNKNOWN))
      {
         sendPollerMsg(PollOutputLevel::INFO, L"      Interface status retrieved from network device driver");
         needPoll = false;
      }
      else
      {
         sendPollerMsg(PollOutputLevel::WARNING, L"      Unable to retrieve interface status from network device driver");
      }
   }

   if (needPoll)
   {
      // ICMP is used only for interfaces whose addresses are known to belong to this node: pseudo-interface
      // (configuration poll keeps its address in sync with node's primary IP) and manually created interfaces.
      // Addresses of other interfaces may not be routable from the server and ping can reach a different host.
      if ((isPseudoInterface() || isManuallyCreated()) && !(m_flags & IF_DISABLE_ICMP_STATUS_POLL) &&
          !(node->getFlags() & NF_DISABLE_ICMP) && !isLoopback() && m_ipAddressList.hasValidUnicastAddress())
      {
         icmpStatusPoll(node.get(), cluster, &adminState, &operState);
      }
      else
      {
         sendPollerMsg(PollOutputLevel::WARNING, L"      Interface status cannot be determined");
         nxlog_debug_tag(DEBUG_TAG_STATUS_POLL, 7, L"Interface::StatusPoll(%d,%s): ICMP cannot be used for status check", m_id, m_name);
      }
   }

	// Calculate interface object status based on admin state, oper state, and expected state
   int oldStatus = m_status;
	int newStatus;
	int expectedState = (m_flags & IF_EXPECTED_STATE_MASK) >> 28;
	switch(adminState)
	{
		case IF_ADMIN_STATE_UP:
		case IF_ADMIN_STATE_UNKNOWN:
			switch(operState)
			{
				case IF_OPER_STATE_UP:
		         if (expectedState == IF_EXPECTED_STATE_AUTO)
		         {
		            nxlog_debug_tag(DEBUG_TAG_STATUS_POLL, 5, _T("Interface::StatusPoll(%d,%s): auto expected state changed to UP"), m_id, m_name);
		            expectedState = IF_EXPECTED_STATE_UP;
		            setExpectedState(expectedState);
		         }
					newStatus = ((expectedState == IF_EXPECTED_STATE_DOWN) ? STATUS_CRITICAL : STATUS_NORMAL);
					break;
				case IF_OPER_STATE_DOWN:
               if (expectedState == IF_EXPECTED_STATE_AUTO)
               {
                  nxlog_debug_tag(DEBUG_TAG_STATUS_POLL, 5, _T("Interface::StatusPoll(%d,%s): auto expected state changed to DOWN"), m_id, m_name);
                  expectedState = IF_EXPECTED_STATE_DOWN;
                  setExpectedState(expectedState);
               }
					newStatus = (expectedState == IF_EXPECTED_STATE_UP) ? STATUS_CRITICAL : STATUS_NORMAL;
					break;
				case IF_OPER_STATE_TESTING:
				case IF_OPER_STATE_DORMANT:
               newStatus = (expectedState == IF_EXPECTED_STATE_UP) ? STATUS_MINOR : STATUS_NORMAL;
               break;
            case IF_OPER_STATE_NOT_PRESENT:
               newStatus = STATUS_DISABLED;
               break;
				default:
					newStatus = STATUS_UNKNOWN;
					break;
			}
			break;
		case IF_ADMIN_STATE_DOWN:
         if (expectedState == IF_EXPECTED_STATE_AUTO)
         {
            nxlog_debug_tag(DEBUG_TAG_STATUS_POLL, 5, _T("Interface::StatusPoll(%d,%s): auto expected state changed to DOWN"), m_id, m_name);
            expectedState = IF_EXPECTED_STATE_DOWN;
            setExpectedState(expectedState);
         }
			newStatus = STATUS_DISABLED;
			break;
		case IF_ADMIN_STATE_TESTING:
			newStatus = STATUS_DISABLED;
			break;
		default:
			newStatus = STATUS_UNKNOWN;
			break;
	}

	// Check STP state. Port state known from previous polls is checked once more if node no longer
	// supports STP, so it gets reset to unknown.
	if ((is_bit_set(node->getCapabilities(), NC_IS_STP) || (m_stpPortState != SpanningTreePortState::UNKNOWN)) &&
	    isPhysicalPort() && (snmpTransport != nullptr))
	{
		nxlog_debug_tag(DEBUG_TAG_STATUS_POLL, 5, _T("StatusPoll(%s [%u]): Checking Spanning Tree state for interface %s"), node->getName(), node->getId(), m_name);
		stpStatusPoll(snmpTransport, *node);
	}

   // Check 802.1x state
   if ((node->getCapabilities() & NC_IS_8021X) && isPhysicalPort() && (snmpTransport != nullptr) && node->is8021xPollingEnabled())
   {
      nxlog_debug_tag(DEBUG_TAG_STATUS_POLL, 5, _T("StatusPoll(%s [%u]): Checking 802.1x state for interface %s"), node->getName(), node->getId(), m_name);
      paeStatusPoll(snmpTransport, node.get());
      if ((m_dot1xPaeAuthState == PAE_STATE_FORCE_UNAUTH) && (newStatus < STATUS_MAJOR))
         newStatus = STATUS_MAJOR;
   }

	// Reset status to unknown if node has known network connectivity problems
	if ((newStatus == STATUS_CRITICAL) && (node->getState() & DCSF_NETWORK_PATH_PROBLEM))
	{
		newStatus = STATUS_UNKNOWN;
		nxlog_debug_tag(DEBUG_TAG_STATUS_POLL, 6, _T("StatusPoll(%s [%u]): Status for interface %s reset to UNKNOWN"), node->getName(), node->getId(), m_name, m_id);
	}

	if (newStatus == m_pendingStatus)
	{
		m_statusPollCount++;
	}
	else if (newStatus > STATUS_NORMAL && m_pendingStatus > STATUS_NORMAL)
	{
		// Transitioning between non-NORMAL statuses (e.g. CRITICAL <-> UNKNOWN)
		// should not reset the counter
		m_pendingStatus = newStatus;
		m_statusPollCount++;
	}
	else
	{
		m_pendingStatus = newStatus;
		m_statusPollCount = 1;
	}

	if (operState == m_pendingOperState)
	{
	   m_operStatePollCount++;
	}
	else if (operState != IF_OPER_STATE_UP && m_pendingOperState != IF_OPER_STATE_UP)
	{
	   // Transitioning between non-UP states (e.g. DOWN <-> UNKNOWN) should not
	   // reset the counter - both indicate the interface is not reachable
	   m_pendingOperState = operState;
	   m_operStatePollCount++;
	}
	else
	{
	   m_pendingOperState = operState;
	   m_operStatePollCount = 1;
	}

	int requiredPolls = (m_requiredPollCount > 0) ? m_requiredPollCount :
	                    ((node->getRequiredPollCount() > 0) ? node->getRequiredPollCount() : g_requiredPolls);
	sendPollerMsg(_T("      Interface is %s for %d poll%s (%d poll%s required for status change)"),
	      GetStatusAsText(newStatus, true), m_statusPollCount, (m_statusPollCount == 1) ? _T("") : _T("s"),
	      requiredPolls, (requiredPolls == 1) ? _T("") : _T("s"));
	nxlog_debug_tag(DEBUG_TAG_STATUS_POLL, 7, _T("Interface::StatusPoll(%d,%s): newStatus=%d oldStatus=%d pollCount=%d requiredPolls=%d"),
	      m_id, m_name, newStatus, oldStatus, m_statusPollCount, requiredPolls);

   if ((operState != m_confirmedOperState) && (m_operStatePollCount >= requiredPolls))
   {
      nxlog_debug_tag(DEBUG_TAG_STATUS_POLL, 6, _T("Interface::StatusPoll(%s [%u]): confirmedOperState=%d pollCount=%d requiredPolls=%d"),
                m_name, m_id, static_cast<int>(operState), m_operStatePollCount, requiredPolls);
      m_confirmedOperState = operState;
   }

   if ((newStatus != oldStatus) && (m_statusPollCount >= requiredPolls) && (expectedState != IF_EXPECTED_STATE_IGNORE))
   {
		nxlog_debug_tag(DEBUG_TAG_STATUS_POLL, 7, _T("Interface::StatusPoll(%d,%s): status changed from %d to %d"), m_id, m_name, m_status, newStatus);
		m_status = newStatus;
		m_pendingStatus = -1;	// Invalidate pending status

		sendPollerMsg(_T("      Interface status changed to %s"), GetStatusAsText(m_status, true));

      // Post system event if it was not already sent before unknown state
      if ((m_lastKnownOperState == IF_OPER_STATE_UNKNOWN || m_lastKnownOperState != static_cast<int16_t>(operState)) ||
          (m_lastKnownAdminState == IF_ADMIN_STATE_UNKNOWN || m_lastKnownAdminState != static_cast<int16_t>(adminState)))
      {
         const InetAddress& addr = m_ipAddressList.getFirstUnicastAddress();
         // Report current speed when interface is up, last known speed otherwise (current speed is unavailable while down)
         uint64_t eventSpeed = (operState == IF_OPER_STATE_UP) ? speed : m_lastKnownSpeed;
         readLockParentList();
         for(const std::shared_ptr<NetObj>& parent : getParentList())
         {
            EventBuilder((expectedState == IF_EXPECTED_STATE_DOWN) ? statusToEventInverted[m_status] : statusToEvent[m_status], parent->getId())
               .param(_T("interfaceObjectId"), m_id)
               .param(_T("interfaceName"), m_name)
               .param(_T("interfaceIpAddress"), addr)
               .param(_T("interfaceNetMask"), addr.getMaskBits())
               .param(_T("interfaceIndex"), m_index)
               .param(_T("interfaceSpeed"), eventSpeed)
               .param(_T("interfaceSpeedText"), FormatNumber(static_cast<double>(eventSpeed), false, 0, -3, _T("bps")))
               .post(eventQueue);
         }
         unlockParentList();
      }
      if (static_cast<int16_t>(operState) != IF_OPER_STATE_UNKNOWN)
         m_lastKnownOperState = static_cast<int16_t>(operState);
      if (static_cast<int16_t>(adminState) != IF_ADMIN_STATE_UNKNOWN)
         m_lastKnownAdminState = static_cast<int16_t>(adminState);
   }
	else if (expectedState == IF_EXPECTED_STATE_IGNORE)
	{
		m_status = (newStatus <= STATUS_CRITICAL) ? STATUS_NORMAL : newStatus;
		if (m_status != oldStatus)
			m_pendingStatus = -1;	// Invalidate pending status
	}

	lockProperties();
	if ((m_status != oldStatus) || (adminState != static_cast<InterfaceAdminState>(m_adminState)) || (operState != static_cast<InterfaceOperState>(m_operState)))
	{
		m_adminState = static_cast<int16_t>(adminState);
		m_operState = static_cast<int16_t>(operState);
		setModified(MODIFY_INTERFACE_PROPERTIES);
	}
	uint64_t oldSpeed = m_speed;
	if (m_speed != speed)
   {
	   m_speed = speed;
      setModified(MODIFY_INTERFACE_PROPERTIES);
	}
	if ((operState == IF_OPER_STATE_UP) && (speed != 0) && (m_lastKnownSpeed != speed))
	{
	   m_lastKnownSpeed = speed;
	   setModified(MODIFY_INTERFACE_PROPERTIES);
	}
	unlockProperties();

   if (oldSpeed != speed)
   {
      readLockParentList();
      for(const std::shared_ptr<NetObj>& parent : getParentList())
      {
         EventBuilder(EVENT_IF_SPEED_CHANGED, parent->getId())
            .param(_T("ifIndex"), m_index)
            .param(_T("ifName"), m_name)
            .param(_T("oldSpeed"), oldSpeed)
            .param(_T("oldSpeedText"), FormatNumber(static_cast<double>(oldSpeed), false, 0, -3, _T("bps")))
            .param(_T("newSpeed"), speed)
            .param(_T("newSpeedText"), FormatNumber(static_cast<double>(speed), false, 0, -3, _T("bps")))
            .param(_T("maxSpeed"), m_maxSpeed)
            .param(_T("maxSpeedText"), FormatNumber(static_cast<double>(m_maxSpeed), false, 0, -3, _T("bps")))
            .post();

         if ((speed != 0) && (m_maxSpeed != 0) && (speed < m_maxSpeed))
         {
            EventBuilder(EVENT_IF_SPEED_BELOW_MAXIMUM, parent->getId())
               .param(_T("ifIndex"), m_index)
               .param(_T("ifName"), m_name)
               .param(_T("speed"), speed)
               .param(_T("speedText"), FormatNumber(static_cast<double>(speed), false, 0, -3, _T("bps")))
               .param(_T("maxSpeed"), m_maxSpeed)
               .param(_T("maxSpeedText"), FormatNumber(static_cast<double>(m_maxSpeed), false, 0, -3, _T("bps")))
               .post();
         }
      }
      unlockParentList();
   }

   if (m_status != oldStatus)
   {
      readLockParentList();
      for(int i = 0; i < getParentList().size(); i++)
      {
         NetObj *p = getParentList().get(i);
         if (p->getObjectClass() != OBJECT_NODE)
            p->calculateCompoundStatus();
      }
      unlockParentList();
   }

	sendPollerMsg(_T("      Interface status after poll is %s"), GetStatusAsText(m_status, true));
	sendPollerMsg(_T("   Finished status poll on interface %s"), m_name);
   m_pollOutputWriter = nullptr;
}

/**
 * Do ICMP part of status poll. Each valid unicast address (except cluster sync addresses) is pinged until one responds.
 * Interface state is left unknown if ping cannot be performed.
 */
void Interface::icmpStatusPoll(Node *node, Cluster *cluster, InterfaceAdminState *adminState, InterfaceOperState *operState)
{
   sendPollerMsg(L"      Starting ICMP ping");
   uint32_t status = ICMP_SEND_FAILED;
   bool noResponse = false;
   const ObjectArray<InetAddress>& list = m_ipAddressList.getList();
   for(int i = 0; i < list.size(); i++)
   {
      const InetAddress *a = list.get(i);
      if (!a->isValidUnicast() || ((cluster != nullptr) && cluster->isSyncAddr(*a)))
         continue;

      status = node->pingAddress(*a, L"      ");
      nxlog_debug_tag(DEBUG_TAG_STATUS_POLL, 7, L"Interface::StatusPoll(%d,%s): ping %s status %u", m_id, m_name, a->toString().cstr(), status);
      if ((status == ICMP_SUCCESS) || (status == ICMP_SEND_FAILED))
         break;   // Address responded, or ping cannot be performed at all (proxy unavailable); other errors are per-address
      if ((status == ICMP_TIMEOUT) || (status == ICMP_UNREACHABLE))
         noResponse = true;
   }

   // Address that did not respond outweighs per-address errors on other addresses
   if ((status == ICMP_API_ERROR) && noResponse)
      status = ICMP_TIMEOUT;

   if (status == ICMP_SUCCESS)
   {
      *adminState = IF_ADMIN_STATE_UP;
      *operState = IF_OPER_STATE_UP;
   }
   else if ((status == ICMP_TIMEOUT) || (status == ICMP_UNREACHABLE))
   {
      *adminState = IF_ADMIN_STATE_UNKNOWN;
      *operState = IF_OPER_STATE_DOWN;
   }
   nxlog_debug_tag(DEBUG_TAG_STATUS_POLL, 7, L"Interface::StatusPoll(%d,%s): ping result %u, adminState=%d, operState=%d", m_id, m_name, status, *adminState, *operState);
}

/**
 * Spanning tree status poll
 */
void Interface::stpStatusPoll(SNMP_Transport *transport, const Node& node)
{
   sendPollerMsg(_T("      Checking port STP state..."));

   int32_t v = static_cast<int32_t>(SpanningTreePortState::UNKNOWN);
   uint32_t oid[12] = { 1, 3, 6, 1, 2, 1, 17, 2, 15, 1, 3, m_bridgePortNumber };
   SnmpGet(transport->getSnmpVersion(), transport, nullptr, oid, 12, &v, sizeof(int32_t), 0);
   SpanningTreePortState stpState = ((v > 0) && (v <= 6)) ? static_cast<SpanningTreePortState>(v) : SpanningTreePortState::UNKNOWN;

   if (m_stpPortState != stpState)
   {
      sendPollerMsg(_T("      Port Spanning Tree state changed to %s"), STPPortStateToText(stpState));
      nxlog_debug_tag(DEBUG_TAG_STATUS_POLL, 5, _T("Interface::stpStatusPoll(%s [%u]): Port STP state changed to %s"), m_name, m_id, STPPortStateToText(stpState));

      lockProperties();
      SpanningTreePortState oldState = m_stpPortState;
      m_stpPortState = stpState;
      setModified(MODIFY_INTERFACE_PROPERTIES);
      unlockProperties();

      readLockParentList();
      for(const std::shared_ptr<NetObj>& parent : getParentList())
      {
         EventBuilder(EVENT_IF_STP_STATE_CHANGED, parent->getId())
            .param(_T("ifIndex"), m_index)
            .param(_T("ifName"), m_name)
            .param(_T("oldState"), static_cast<int>(oldState))
            .param(_T("oldStateText"), STPPortStateToText(oldState))
            .param(_T("newState"), static_cast<int>(stpState))
            .param(_T("newStateText"), STPPortStateToText(stpState))
            .post();
      }
      unlockParentList();
   }
}

/**
 * PAE (802.1x) status poll
 */
void Interface::paeStatusPoll(SNMP_Transport *transport, Node *node)
{
   sendPollerMsg(_T("      Checking port 802.1x status..."));

	int32_t paeState = PAE_STATE_UNKNOWN, backendState = BACKEND_STATE_UNKNOWN;
	bool modified = false;

	NodeDeviceContext context(node->self(), transport);
	auto driver = node->getUsableDriverWithData(&context);
	if (driver.first == nullptr)
	{
	   sendPollerMsg(_T("      Device driver cannot be used with available transports, 802.1x status check skipped"));
	   return;
	}
	driver.first->get8021xPortState(&context, node, driver.second.get(), m_index, &paeState, &backendState);

	if (m_dot1xPaeAuthState != static_cast<int16_t>(paeState))
	{
	   sendPollerMsg(_T("      Port PAE state changed to %s"), PAE_STATE_TEXT(paeState));
      nxlog_debug_tag(DEBUG_TAG_STATUS_POLL, 5, _T("Interface::paeStatusPoll(%s [%u]): Port PAE state changed to %s"), m_name, m_id, PAE_STATE_TEXT(paeState));
		modified = true;

		readLockParentList();
      for(const std::shared_ptr<NetObj>& parent : getParentList())
      {
         EventBuilder(EVENT_8021X_PAE_STATE_CHANGED, parent->getId())
            .param(_T("newPaeStateCode"), paeState)
            .param(_T("newPaeStateText"), PAE_STATE_TEXT(paeState))
            .param(_T("oldPaeStateCode"), static_cast<uint32_t>(m_dot1xPaeAuthState))
            .param(_T("oldPaeStateText"), PAE_STATE_TEXT(m_dot1xPaeAuthState))
            .param(_T("interfaceIndex"), m_index)
            .param(_T("interfaceName"), m_name)
            .post();

         if (paeState == PAE_STATE_FORCE_UNAUTH)
         {
            EventBuilder(EVENT_8021X_PAE_FORCE_UNAUTH, parent->getId())
               .param(_T("interfaceIndex"), m_index)
               .param(_T("interfaceName"), m_name)
               .post();
         }
      }
      unlockParentList();
	}

	if (m_dot1xBackendAuthState != static_cast<int16_t>(backendState))
	{
	   sendPollerMsg(_T("      Port backend state changed to %s"), BACKEND_STATE_TEXT(backendState));
	   nxlog_debug_tag(DEBUG_TAG_STATUS_POLL, 5, _T("Interface::paeStatusPoll(%s [%u]): Port backend state changed to %s"),
	         m_name, m_id, BACKEND_STATE_TEXT(backendState));
		modified = true;

		readLockParentList();
      for(const std::shared_ptr<NetObj>& parent : getParentList())
      {
         EventBuilder(EVENT_8021X_BACKEND_STATE_CHANGED, parent->getId())
            .param(_T("newBackendStateCode"), backendState)
            .param(_T("newBackendStateText"), BACKEND_STATE_TEXT(backendState))
            .param(_T("oldBackendStateCode"), (UINT32)m_dot1xBackendAuthState)
            .param(_T("oldBackendStateText"), BACKEND_STATE_TEXT(m_dot1xBackendAuthState))
            .param(_T("interfaceIndex"), m_index)
            .param(_T("interfaceName"), m_name)
            .post();
         if (backendState == BACKEND_STATE_FAIL)
         {
            EventBuilder(EVENT_8021X_AUTH_FAILED, parent->getId())
               .param(_T("interfaceIndex"), m_index)
               .param(_T("interfaceName"), m_name)
               .post();
         }
         else if (backendState == BACKEND_STATE_TIMEOUT)
         {
            EventBuilder(EVENT_8021X_AUTH_TIMEOUT, parent->getId())
               .param(_T("interfaceIndex"), m_index)
               .param(_T("interfaceName"), m_name)
               .post();
         }
      }
      unlockParentList();
	}

	if (modified)
	{
		lockProperties();
		m_dot1xPaeAuthState = static_cast<int16_t>(paeState);
		m_dot1xBackendAuthState = static_cast<int16_t>(backendState);
		setModified(MODIFY_INTERFACE_PROPERTIES);
		unlockProperties();
	}
}

/**
 * Create NXCP message with object's data
 */
void Interface::fillMessageLocked(NXCPMessage *msg, uint32_t userId)
{
   super::fillMessageLocked(msg, userId);

   m_ipAddressList.fillMessage(msg, VID_IP_ADDRESS_LIST_BASE, VID_IP_ADDRESS_COUNT);
   msg->setField(VID_IF_INDEX, m_index);
   msg->setField(VID_IF_TYPE, m_type);
   msg->setField(VID_MTU, m_mtu);
   msg->setField(VID_SPEED, m_speed);
   msg->setField(VID_MAX_SPEED, m_maxSpeed);
   msg->setField(VID_INBOUND_UTILIZATION, m_inboundUtilization);
   msg->setField(VID_OUTBOUND_UTILIZATION, m_outboundUtilization);
   msg->setField(VID_PHY_CHASSIS, m_physicalLocation.chassis);
   msg->setField(VID_PHY_MODULE, m_physicalLocation.module);
   msg->setField(VID_PHY_PIC, m_physicalLocation.pic);
   msg->setField(VID_PHY_PORT, m_physicalLocation.port);
   msg->setField(VID_PHY_LANE, static_cast<int16_t>(m_physicalLocation.lane));
   msg->setField(VID_PHY_LOCATION_VALID, m_physicalLocation.valid);
   msg->setField(VID_MAC_ADDR, m_macAddress);
	msg->setField(VID_REQUIRED_POLLS, static_cast<int16_t>(m_requiredPollCount));
	msg->setField(VID_PEER_NODE_ID, m_peerNodeId);
	msg->setField(VID_PEER_INTERFACE_ID, m_peerInterfaceId);
	msg->setField(VID_PEER_PROTOCOL, static_cast<int16_t>(m_peerDiscoveryProtocol));
	msg->setFieldFromTime(VID_PEER_LAST_UPDATED, m_peerLastUpdated);
	msg->setField(VID_DESCRIPTION, m_description);
   msg->setField(VID_IF_ALIAS, m_ifAlias);
	msg->setField(VID_ADMIN_STATE, m_adminState);
	msg->setField(VID_OPER_STATE, m_operState);
   msg->setField(VID_STP_PORT_STATE, static_cast<uint16_t>(m_stpPortState));
	msg->setField(VID_DOT1X_PAE_STATE, m_dot1xPaeAuthState);
	msg->setField(VID_DOT1X_BACKEND_STATE, m_dot1xBackendAuthState);
	msg->setField(VID_ZONE_UIN, m_zoneUIN);
   msg->setFieldFromInt32Array(VID_IFTABLE_SUFFIX, m_ifTableSuffixLen, m_ifTableSuffix);
   msg->setField(VID_PARENT_INTERFACE, m_parentInterfaceId);
   msg->setField(VID_AGGREGATE_INTERFACE, m_aggregateInterfaceId);
   msg->setFieldFromInt32Array(VID_VLAN_LIST, m_vlans);
   msg->setField(VID_OSPF_AREA, InetAddress(m_ospfArea));
   msg->setField(VID_OSPF_INTERFACE_TYPE, static_cast<uint16_t>(m_ospfType));
   msg->setField(VID_OSPF_INTERFACE_STATE, static_cast<uint16_t>(m_ospfState));
}

/**
 * Modify object from message
 */
uint32_t Interface::modifyFromMessageInternal(const NXCPMessage& msg, ClientSession *session)
{
   if (msg.isFieldExist(VID_MAC_ADDR))
   {
      if (isManuallyCreated())
      {
         m_macAddress = msg.getFieldAsMacAddress(VID_MAC_ADDR);
         setModified(MODIFY_COMMON_PROPERTIES);
      }
      else
      {
         return RCC_INCOMPATIBLE_OPERATION;
      }
   }

   // Number of required polls
   if (msg.isFieldExist(VID_REQUIRED_POLLS))
      m_requiredPollCount = msg.getFieldAsInt16(VID_REQUIRED_POLLS);

	// Expected interface state
	if (msg.isFieldExist(VID_EXPECTED_STATE))
		setExpectedStateInternal(msg.getFieldAsInt16(VID_EXPECTED_STATE));

   return super::modifyFromMessageInternal(msg, session);
}

/**
 * Modify interface object from JSON document - stage 1 (called under property lock).
 * Mirrors modifyFromMessageInternal for the WebAPI JSON path.
 */
uint32_t Interface::modifyFromJSONInternal(json_t *json, GenericClientSession *session)
{
   // MAC address (only allowed for manually created interfaces)
   json_t *value = json_object_get(json, "macAddress");
   if (value != nullptr)
   {
      if (!isManuallyCreated())
         return RCC_INCOMPATIBLE_OPERATION;
      if (!json_is_string(value))
         return RCC_INVALID_ARGUMENT;
      m_macAddress = MacAddress::parse(json_string_value(value));
   }

   // Number of required polls
   if (!json_object_update_integer(json, "requiredPollCount", &m_requiredPollCount))
      return RCC_INVALID_ARGUMENT;

   // Flags as named booleans; only flags present in the document are changed. Flags maintained
   // by server are accepted, so that document returned by server can be sent back, and ignored
   // by updateFlags().
   value = json_object_get(json, "flags");
   if (value != nullptr)
   {
      if (!json_is_object(value))
         return RCC_INVALID_ARGUMENT;
      uint32_t setFlags = 0, mask = 0;
      for(int i = 0; s_flags[i].name != nullptr; i++)
      {
         if (!json_object_update_flag(value, s_flags[i].name, static_cast<uint32_t>(s_flags[i].bit), &setFlags, &mask))
            return RCC_INVALID_ARGUMENT;
      }
      if (mask != 0)
         updateFlags(setFlags, mask);
   }

   // Expected interface state
   value = json_object_get(json, "expectedState");
   if (value != nullptr)
   {
      if (!json_is_integer(value))
         return RCC_INVALID_ARGUMENT;
      int state = static_cast<int>(json_integer_value(value));
      if ((state < IF_EXPECTED_STATE_UP) || (state > IF_EXPECTED_STATE_AUTO))
         return RCC_INVALID_ARGUMENT;
      setExpectedStateInternal(state);
   }

   return super::modifyFromJSONInternal(json, session);
}

/**
 * Modify interface object from JSON document - stage 2 (called outside property lock).
 * Handles the "peer" field: an integer peer interface ID establishes a manual
 * bidirectional link; null or 0 clears any existing peer. Establishing a link
 * requires MODIFY access on the peer interface (the local interface was already
 * checked by the caller).
 */
uint32_t Interface::modifyFromJSONInternalStage2(json_t *json, GenericClientSession *session)
{
   json_t *value = json_object_get(json, "peer");
   if (value != nullptr)
   {
      if (json_is_null(value) || (json_is_integer(value) && (json_integer_value(value) == 0)))
      {
         // Clear existing peer on both sides
         if (m_peerInterfaceId != 0)
         {
            ClearPeer(m_peerInterfaceId);
            ClearPeer(m_id);
         }
      }
      else if (json_is_integer(value))
      {
         shared_ptr<Interface> peerInterface = static_pointer_cast<Interface>(FindObjectById(static_cast<uint32_t>(json_integer_value(value)), OBJECT_INTERFACE));
         if ((peerInterface == nullptr) || (peerInterface.get() == this))
            return RCC_INVALID_OBJECT_ID;
         if ((session != nullptr) && !peerInterface->checkAccessRights(session->getUserId(), OBJECT_ACCESS_MODIFY))
            return RCC_ACCESS_DENIED;
         if (!LinkInterfaces(this, peerInterface.get()))
            return RCC_INVALID_OBJECT_ID;
      }
      else
      {
         return RCC_INVALID_ARGUMENT;
      }
   }

   return super::modifyFromJSONInternalStage2(json, session);
}

/**
 * Update flags field. Only flags from IF_USER_FLAGS_MASK can be changed this way, other flags are maintained by server.
 */
void Interface::updateFlags(uint32_t flags, uint32_t mask)
{
   super::updateFlags(flags, mask & IF_USER_FLAGS_MASK);
}

/**
 * Establish a manual bidirectional peer link between two interfaces. Any
 * pre-existing conflicting peer on either side is cleared first. Both
 * interfaces must have parent nodes; access rights are the caller's
 * responsibility.
 */
bool LinkInterfaces(Interface *iface1, Interface *iface2)
{
   if (iface1 == iface2)
      return false;

   shared_ptr<Node> parent1 = iface1->getParentNode();
   shared_ptr<Node> parent2 = iface2->getParentNode();
   if ((parent1 == nullptr) || (parent2 == nullptr))
      return false;

   if ((iface1->getPeerInterfaceId() != 0) && (iface1->getPeerInterfaceId() != iface2->getId()))
      ClearPeer(iface1->getPeerInterfaceId());
   if ((iface2->getPeerInterfaceId() != 0) && (iface2->getPeerInterfaceId() != iface1->getId()))
      ClearPeer(iface2->getPeerInterfaceId());

   iface1->setPeer(parent2.get(), iface2, LL_PROTO_MANUAL, false);
   iface2->setPeer(parent1.get(), iface1, LL_PROTO_MANUAL, false);
   return true;
}

/**
 * Set expected state for interface
 */
void Interface::setExpectedStateInternal(int state)
{
   static const uint32_t eventCode[] = { EVENT_IF_EXPECTED_STATE_UP, EVENT_IF_EXPECTED_STATE_DOWN, EVENT_IF_EXPECTED_STATE_IGNORE };

	int curr = (m_flags & IF_EXPECTED_STATE_MASK) >> 28;
	if (curr != state)
	{
      m_flags &= ~IF_EXPECTED_STATE_MASK;
      m_flags |= (UINT32)state << 28;
      setModified(MODIFY_COMMON_PROPERTIES);
      if (state != IF_EXPECTED_STATE_AUTO)
      {
         // Node ID can be 0 when interface object is just created and not attached to node object yet
         // Expected state change event is meaningless in that case
         readLockParentList();
         for(const std::shared_ptr<NetObj>& parent : getParentList())
         {
            EventBuilder(eventCode[state], parent->getId())
               .param(_T("interfaceIndex"), m_index)
               .param(_T("intefaceName"), m_name)
               .post();
         }
         unlockParentList();
      }
	}
}

/**
 * Set "exclude from topology" flag
 */
void Interface::setExcludeFromTopology(bool excluded)
{
   lockProperties();
   if (excluded)
      m_flags |= IF_EXCLUDE_FROM_TOPOLOGY;
   else
      m_flags &= ~IF_EXCLUDE_FROM_TOPOLOGY;
   setModified(MODIFY_COMMON_PROPERTIES);
   unlockProperties();
}

/**
 * Set "include in ICMP poll" flag
 */
void Interface::setIncludeInIcmpPoll(bool included)
{
   lockProperties();
   if (included)
      m_flags |= IF_INCLUDE_IN_ICMP_POLL;
   else
      m_flags &= ~IF_INCLUDE_IN_ICMP_POLL;
   setModified(MODIFY_COMMON_PROPERTIES);
   unlockProperties();
}

/**
 * Wake up node bound to this interface by sending magic packet
 */
uint32_t Interface::wakeUp()
{
   uint32_t rcc = RCC_NO_MAC_ADDRESS;
   if (m_macAddress.isValid())
   {
      const InetAddress addr = m_ipAddressList.getFirstUnicastAddressV4();
      if (addr.isValid())
      {
         InetAddress destAddr(addr.getAddressV4() | ~(0xFFFFFFFF << (32 - addr.getMaskBits())));
         if (SendMagicPacket(destAddr, m_macAddress, 5))
            rcc = RCC_SUCCESS;
         else
            rcc = RCC_COMM_FAILURE;
      }
   }
   return rcc;
}

/**
 * Get interface's parent node
 */
shared_ptr<Node> Interface::getParentNode() const
{
   shared_ptr<Node> node;

   readLockParentList();
   for(int i = 0; i < getParentList().size(); i++)
      if (getParentList().get(i)->getObjectClass() == OBJECT_NODE)
      {
         node = static_pointer_cast<Node>(getParentList().getShared(i));
         break;
      }
   unlockParentList();
   return node;
}

/**
 * Get ID of parent node object
 */
uint32_t Interface::getParentNodeId() const
{
   shared_ptr<Node> node = getParentNode();
   return (node != nullptr) ? node->getId() : 0;
}

/**
 * Get name of parent node object
 */
String Interface::getParentNodeName() const
{
   shared_ptr<Node> node = getParentNode();
   return (node != nullptr) ? String(node->getName()) : String(_T("<none>"));
}

/**
 * Update zone UIN. New zone UIN taken from parent node.
 */
void Interface::updateZoneUIN()
{
   shared_ptr<Node> node = getParentNode();
   if (node == nullptr)
      return;

   if (isExcludedFromTopology())
   {
      lockProperties();
      m_zoneUIN = node->getZoneUIN();
      setModified(MODIFY_INTERFACE_PROPERTIES);
      unlockProperties();
      return;
   }

   // Unregister from old zone
   shared_ptr<Zone> zone = FindZoneByUIN(m_zoneUIN);
   if (zone != nullptr)
      zone->removeFromIndex(*this);

   int32_t newZoneUIN = node->getZoneUIN();
   lockProperties();
   m_zoneUIN = newZoneUIN;
   setModified(MODIFY_INTERFACE_PROPERTIES);
   unlockProperties();

   // Register in new zone
   zone = FindZoneByUIN(newZoneUIN);
   if (zone != nullptr)
      zone->addToIndex(self());
}

/**
 * Handler for object deletion notification
 */
void Interface::onObjectDelete(const NetObj& object)
{
   uint32_t objectId = object.getId();
   lockProperties();
	if ((m_peerNodeId == objectId) || (m_peerInterfaceId == objectId))
	{
		m_peerNodeId = 0;
		m_peerInterfaceId = 0;
		setModified(MODIFY_INTERFACE_PROPERTIES);
	}
   if (m_aggregateInterfaceId == objectId)
   {
      m_aggregateInterfaceId = 0;
      setModified(MODIFY_INTERFACE_PROPERTIES);
   }
   unlockProperties();
	super::onObjectDelete(object);
}

/**
 * Prepare object for deletion
 */
void Interface::prepareForDeletion()
{
   DeleteObjectFromPhysicalLinks(m_id);
}

/**
 * Set peer information
 */
void Interface::setPeer(Node *node, Interface *iface, LinkLayerProtocol protocol, bool reflection)
{
   if (iface == this)
   {
      nxlog_debug_tag(DEBUG_TAG_TOPOLOGY_POLL, 2, _T("Attempt to link interface %s [%u] on node %s [%u] to itself"), m_name, m_id, node->getName(), node->getId());
      return;
   }

   lockProperties();

   bool peerChanged;
   if ((m_peerNodeId == node->getId()) && (m_peerInterfaceId == iface->getId()) && (m_peerDiscoveryProtocol == protocol))
   {
      if ((m_flags & IF_PEER_REFLECTION) && !reflection)
      {
         // set peer information as confirmed
         m_flags &= ~IF_PEER_REFLECTION;
         setModified(MODIFY_COMMON_PROPERTIES);
      }
      peerChanged = false;
   }
   else
   {
      m_peerNodeId = node->getId();
      m_peerInterfaceId = iface->getId();
      m_peerDiscoveryProtocol = protocol;
      if (reflection)
         m_flags |= IF_PEER_REFLECTION;
      else
         m_flags &= ~IF_PEER_REFLECTION;
      setModified(MODIFY_INTERFACE_PROPERTIES | MODIFY_COMMON_PROPERTIES);
      peerChanged = true;
   }

   m_peerLastUpdated = time(nullptr);
   if (!peerChanged)
      setModified(MODIFY_RUNTIME);

   InetAddress localIP = m_ipAddressList.getFirstUnicastAddress();
   MacAddress localMAC = m_macAddress;
   unlockProperties();

   if (peerChanged)
   {
      unique_ptr<SharedObjectArray<NetObj>> parents = getParents();
      for(const shared_ptr<NetObj>& parent : *parents)
      {
         EventBuilder(EVENT_IF_PEER_CHANGED, parent->getId())
            .param(_T("localIfId"), m_id)
            .param(_T("localIfIndex"), m_index)
            .param(_T("localIfName"), getName())
            .param(_T("localIfIP"), localIP)
            .param(_T("localIfMAC"), localMAC)
            .param(_T("remoteNodeId"), node->getId())
            .param(_T("remoteNodeName"), node->getName())
            .param(_T("remoteIfId"), iface->getId())
            .param(_T("remoteIfIndex"), iface->getIfIndex())
            .param(_T("remoteIfName"), iface->getName())
            .param(_T("remoteIfIP"), iface->getFirstUnicastAddress())
            .param(_T("remoteIfMAC"), iface->getMacAddress())
            .param(_T("protocol"), protocol)
            .post();
      }
   }
}

/**
 * Set peer information
 */
void Interface::setPeer(AccessPoint *ap, LinkLayerProtocol protocol)
{
   lockProperties();

   bool peerChanged;
   if ((m_peerNodeId == ap->getId()) && (m_peerDiscoveryProtocol == protocol))
   {
      if (m_flags & IF_PEER_REFLECTION)
      {
         // set peer information as confirmed
         m_flags &= ~IF_PEER_REFLECTION;
         setModified(MODIFY_COMMON_PROPERTIES);
      }
      peerChanged = false;
   }
   else
   {
      m_peerNodeId = ap->getId();
      m_peerInterfaceId = ap->getId();
      m_peerDiscoveryProtocol = protocol;
      m_flags &= ~IF_PEER_REFLECTION;
      setModified(MODIFY_INTERFACE_PROPERTIES | MODIFY_COMMON_PROPERTIES);
      peerChanged = true;
   }

   m_peerLastUpdated = time(nullptr);
   if (!peerChanged)
      setModified(MODIFY_RUNTIME);

   InetAddress localIP = m_ipAddressList.getFirstUnicastAddress();
   MacAddress localMAC = m_macAddress;
   unlockProperties();

   if (peerChanged)
   {
      unique_ptr<SharedObjectArray<NetObj>> parents = getParents();
      for(const shared_ptr<NetObj>& parent : *parents)
      {
         EventBuilder(EVENT_IF_PEER_CHANGED, parent->getId())
            .param(_T("localIfId"), m_id)
            .param(_T("localIfIndex"), m_index)
            .param(_T("localIfName"), getName())
            .param(_T("localIfIP"), localIP)
            .param(_T("localIfMAC"), localMAC)
            .param(_T("remoteNodeId"), ap->getId())
            .param(_T("remoteNodeName"), ap->getName())
            .param(_T("remoteIfId"), ap->getId())
            .param(_T("remoteIfIndex"), 1)
            .param(_T("remoteIfName"), _T("eth0"))
            .param(_T("remoteIfIP"), ap->getPrimaryIpAddress())
            .param(_T("remoteIfMAC"), ap->getMacAddress())
            .param(_T("protocol"), protocol)
            .post();
      }
   }
}

/**
 * Clear peer information. Expects that property lock is already held.
 */
void Interface::clearPeerData()
{
   m_peerNodeId = 0;
   m_peerInterfaceId = 0;
   m_peerDiscoveryProtocol = LL_PROTO_UNKNOWN;
   m_peerLastUpdated = 0;
   m_flags &= ~IF_PEER_REFLECTION;
   setModified(MODIFY_INTERFACE_PROPERTIES | MODIFY_COMMON_PROPERTIES);
}

/**
 * Clear peer information and invalidate cached link layer neighbor entry on remote (peer) node
 */
void Interface::clearPeer()
{
   uint32_t oldPeerInterfaceId;

   lockProperties();
   oldPeerInterfaceId = m_peerInterfaceId;
   clearPeerData();
   unlockProperties();

   // Invalidate stale entry in remote (peer) node's cached link layer neighbor list
   // and trigger topology poll on the remote node to rebuild it with fresh data.
   // Local node's cache does not need invalidation because the caller
   // (topology poll) already rebuilds the neighbor list before clearing old peers.
   if (oldPeerInterfaceId != 0)
   {
      shared_ptr<Interface> peerIface = static_pointer_cast<Interface>(FindObjectById(oldPeerInterfaceId, OBJECT_INTERFACE));
      if (peerIface != nullptr)
      {
         shared_ptr<Node> peerNode = peerIface->getParentNode();
         if (peerNode != nullptr)
            peerNode->invalidateLinkLayerNeighbor(peerIface->getIfIndex());
      }
   }
}

/**
 * Clear expired peer information and invalidate cached link layer neighbor entries
 * on both local and remote (peer) nodes
 */
bool Interface::clearExpiredPeerData(uint32_t maxAgeSeconds)
{
   bool cleared = false;
   uint32_t oldPeerInterfaceId = 0;
   time_t cutoffTime = time(nullptr) - maxAgeSeconds;
   lockProperties();
   if ((m_peerLastUpdated > 0) && (m_peerLastUpdated < cutoffTime))
   {
      oldPeerInterfaceId = m_peerInterfaceId;
      clearPeerData();
      cleared = true;
   }
   unlockProperties();

   if (cleared)
   {
      // Invalidate local node's cache — the neighbor list was already rebuilt
      // earlier in this topology poll with the stale peer still set
      shared_ptr<Node> parentNode = getParentNode();
      if (parentNode != nullptr)
         parentNode->invalidateLinkLayerNeighbor(m_index);

      // Invalidate remote (peer) node's cache
      if (oldPeerInterfaceId != 0)
      {
         shared_ptr<Interface> peerIface = static_pointer_cast<Interface>(FindObjectById(oldPeerInterfaceId, OBJECT_INTERFACE));
         if (peerIface != nullptr)
         {
            shared_ptr<Node> peerNode = peerIface->getParentNode();
            if (peerNode != nullptr)
               peerNode->invalidateLinkLayerNeighbor(peerIface->getIfIndex());
         }
      }
   }
   return cleared;
}

/**
 * Set MAC address for interface
 */
void Interface::setMacAddress(const MacAddress& macAddr, bool updateMacDB)
{
   lockProperties();
   if (updateMacDB)
      MacDbRemoveObject(m_macAddress, m_id);
   m_macAddress = macAddr;
   if (updateMacDB)
      MacDbAddObject(m_macAddress, self());
   setModified(MODIFY_INTERFACE_PROPERTIES);
   unlockProperties();
}

/**
 * Set IP address (should be used only for fake interfaces with single IP)
 */
void Interface::setIpAddress(const InetAddress& addr)
{
   lockProperties();
   if (m_ipAddressList.size() == 1)
   {
      UpdateInterfaceIndex(m_ipAddressList.get(0), addr, self());
      m_ipAddressList.clear();
      m_ipAddressList.add(addr);
      setModified(MODIFY_INTERFACE_PROPERTIES);
   }
   unlockProperties();
}

/**
 * Get first usable IP address
 */
InetAddress Interface::getFirstIpAddress() const
{
   lockProperties();
   const InetAddress& t = m_ipAddressList.getFirstUnicastAddress();
   InetAddress a = t.isValid() ? t : m_ipAddressList.get(0);
   unlockProperties();
   return a;
}

/**
 * Check if interface has an address in given subnet (thread-safe)
 */
bool Interface::hasAddressInSubnet(const InetAddress& subnet) const
{
   lockProperties();
   bool result = false;
   for(int i = 0; i < m_ipAddressList.size(); i++)
   {
      if (subnet.contains(m_ipAddressList.get(i)))
      {
         result = true;
         break;
      }
   }
   unlockProperties();
   return result;
}

/**
 * Check if interface has an address in same subnet as given address (thread-safe)
 */
bool Interface::hasAddressInSameSubnet(const InetAddress& addr) const
{
   lockProperties();
   bool result = false;
   for(int i = 0; i < m_ipAddressList.size(); i++)
   {
      if (m_ipAddressList.get(i).sameSubnet(addr))
      {
         result = true;
         break;
      }
   }
   unlockProperties();
   return result;
}

/**
 * Add IP address
 */
void Interface::addIpAddress(const InetAddress& addr)
{
   lockProperties();
   m_ipAddressList.add(addr);
   setModified(MODIFY_INTERFACE_PROPERTIES);
   unlockProperties();
   if (!isExcludedFromTopology())
   {
		if (IsZoningEnabled())
		{
			shared_ptr<Zone> zone = FindZoneByUIN(m_zoneUIN);
			if (zone != nullptr)
			{
				zone->addToIndex(addr, self());
			}
			else
			{
				nxlog_write(NXLOG_WARNING, _T("Cannot find zone object with UIN %u for interface object %s [%u]"), m_zoneUIN, m_name, m_id);
			}
		}
		else
		{
         g_idxInterfaceByAddr.put(addr, self());
      }
   }
}

/**
 * Delete IP address
 */
void Interface::deleteIpAddress(InetAddress addr)
{
   lockProperties();
   m_ipAddressList.remove(addr);
   setModified(MODIFY_INTERFACE_PROPERTIES);
   unlockProperties();
   if (!isExcludedFromTopology())
   {
		if (IsZoningEnabled())
		{
			shared_ptr<Zone> zone = FindZoneByUIN(m_zoneUIN);
			if (zone != nullptr)
			{
            zone->removeFromInterfaceIndex(addr);
			}
			else
			{
			   nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 2, _T("Cannot find zone object with UIN=%d for interface object %s [%u]"), m_zoneUIN, m_name, m_id);
			}
		}
		else
		{
         g_idxInterfaceByAddr.remove(addr);
      }
   }
}

/**
 * Clear all IP addresses from interface
 */
void Interface::clearIpAddresses()
{
   lockProperties();
   InetAddressList addrList(m_ipAddressList);
   m_ipAddressList.clear();
   setModified(MODIFY_INTERFACE_PROPERTIES);
   unlockProperties();

   if (isExcludedFromTopology())
      return;

   shared_ptr<Zone> zone;
   if (IsZoningEnabled())
   {
      zone = FindZoneByUIN(m_zoneUIN);
      if (zone == nullptr)
         return;
   }

   const ObjectArray<InetAddress>& list = addrList.getList();
   for(int i = 0; i < list.size(); i++)
   {
      InetAddress *addr = list.get(i);
      if (!addr->isValidUnicast())
         continue;

      if (zone != nullptr)
      {
         shared_ptr<Interface> o = zone->getInterfaceByAddr(*addr);
         if ((o != nullptr) && (o->getId() == m_id))
            zone->removeFromInterfaceIndex(*addr);
      }
      else
      {
         shared_ptr<NetObj> o = g_idxInterfaceByAddr.get(*addr);
         if ((o != nullptr) && (o->getId() == m_id))
            g_idxInterfaceByAddr.remove(*addr);
      }
   }
}

/**
 * Change network mask for IP address
 */
void Interface::setNetMask(const InetAddress& addr)
{
   lockProperties();
   m_ipAddressList.replace(addr);
   setModified(MODIFY_INTERFACE_PROPERTIES);
   unlockProperties();
}

/**
 * Set interface physical location
 */
void Interface::setPhysicalLocation(const InterfacePhysicalLocation& location)
{
   lockProperties();
   m_physicalLocation = location;
   setModified(MODIFY_INTERFACE_PROPERTIES);
   unlockProperties();
}

/**
 * Update VLAN list. Interface object will take ownership of provided VLAN list.
 */
void Interface::updateVlans(IntegerArray<uint32_t> *vlans)
{
   lockProperties();
   if (((m_vlans == nullptr) && (vlans != nullptr)) ||
       ((m_vlans != nullptr) && (vlans == nullptr)) ||
       ((m_vlans != nullptr) && (vlans != nullptr) && !m_vlans->equals(*vlans)))
   {
      delete m_vlans;
      m_vlans = vlans;
      setModified(MODIFY_INTERFACE_PROPERTIES);
   }
   else
   {
      // No changes
      delete vlans;
   }
   unlockProperties();
}

/**
 * Create NXSL object for this object
 */
NXSL_Value *Interface::createNXSLObject(NXSL_VM *vm)
{
   return vm->createValue(vm->createObject(&g_nxslInterfaceClass, new shared_ptr<Interface>(self())));
}

/**
 * Get VLAN list as NXSL array
 */
NXSL_Value *Interface::getVlanListForNXSL(NXSL_VM *vm) const
{
   NXSL_Array *a = new NXSL_Array(vm);
   lockProperties();
   if (m_vlans != nullptr)
   {
      for (int i = 0; i < m_vlans->size(); i++)
      {
         a->append(vm->createValue(m_vlans->get(i)));
      }
   }
   unlockProperties();
   return vm->createValue(a);
}

/**
 * Check if this interface is a point-to-point link (from IP protocol point of view).
 */
bool Interface::isPointToPoint() const
{
   static uint32_t ptpTypes[] = {
            IFTYPE_LAPB, IFTYPE_E1, IFTYPE_PROP_PTP_SERIAL, IFTYPE_PPP, IFTYPE_SLIP,
            IFTYPE_RS232, IFTYPE_V35, IFTYPE_ADSL, IFTYPE_RADSL, IFTYPE_SDSL, IFTYPE_VDSL,
            IFTYPE_HDLC, IFTYPE_MSDSL, IFTYPE_IDSL, IFTYPE_HDSL2, IFTYPE_SHDSL, 0
   };
   for(int i = 0; ptpTypes[i] != 0; i++)
      if (m_type == ptpTypes[i])
         return true;

   if (m_ipAddressList.size() == 0)
      return false;

   for(int i = 0; i < m_ipAddressList.size(); i++)
   {
      InetAddress a = m_ipAddressList.get(i);
      if (a.isMulticast())
         return false;
      if ((a.getFamily() == AF_INET) && (a.getMaskBits() < 30))
         return false;
      if ((a.getFamily() == AF_INET6) && (a.getMaskBits() < 126))
         return false;
   }
   return true;
}

/**
 * Build expanded interface name from original name. Expanded name buffer must be at least MAX_OBJECT_NAME characters.
 */
void Interface::expandName(const TCHAR *originalName, TCHAR *expandedName)
{
   TCHAR namePattern[MAX_DB_STRING];
   ConfigReadStr(_T("Objects.Interfaces.NamePattern"), namePattern, MAX_DB_STRING, _T(""));
   Trim(namePattern);
   if (namePattern[0] == 0)
   {
      _tcslcpy(expandedName, originalName, MAX_OBJECT_NAME);
      return;
   }

   StringBuffer e = expandText(namePattern, nullptr, nullptr, shared_ptr<DCObjectInfo>(), nullptr, originalName, nullptr, nullptr, nullptr);
   _tcslcpy(expandedName, e.cstr(), MAX_OBJECT_NAME);
   Trim(expandedName);
   if (expandedName[0] == 0)
      _tcslcpy(expandedName, originalName, MAX_OBJECT_NAME);

   nxlog_debug_tag(DEBUG_TAG_CONF_POLL, 6, _T("Interface [%u] on node %s [%u] name expanded: \"%s\" -> \"%s\""),
            m_id, getParentNodeName().cstr(), getParentNodeId(), originalName, expandedName);
}

/**
 * Set OSPF information
 */
void Interface::setOSPFInformation(const OSPFInterface& ospfInterface)
{
   lockProperties();
   bool modified = ((m_flags & IF_OSPF_INTERFACE) == 0) || (m_ospfArea != ospfInterface.areaId) || (m_ospfType != ospfInterface.type) || (m_ospfState != ospfInterface.state);
   m_flags |= IF_OSPF_INTERFACE;
   m_ospfArea = ospfInterface.areaId;
   m_ospfType = ospfInterface.type;
   m_ospfState = ospfInterface.state;
   unlockProperties();
   if (modified)
      setModified(MODIFY_INTERFACE_PROPERTIES | MODIFY_COMMON_PROPERTIES);
}

/**
 * Clear OSPF information
 */
void Interface::clearOSPFInformation()
{
   lockProperties();
   if (m_flags & IF_OSPF_INTERFACE)
   {
      m_flags &= ~IF_OSPF_INTERFACE;
      m_ospfArea = 0;
      m_ospfType = OSPFInterfaceType::UNKNOWN;
      m_ospfState = OSPFInterfaceState::UNKNOWN;
      setModified(MODIFY_INTERFACE_PROPERTIES | MODIFY_COMMON_PROPERTIES);
   }
   unlockProperties();
}

/**
 * Set object's management status
 */
void Interface::onMgmtStatusChange(bool isManaged, int oldStatus)
{
   const InetAddress& addr = m_ipAddressList.getFirstUnicastAddress();
   unique_ptr<SharedObjectArray<NetObj>> parents = getParents();
   for(const shared_ptr<NetObj>& parent : *parents)
   {
      EventBuilder(isManaged ? EVENT_INTERFACE_UNKNOWN : EVENT_INTERFACE_UNMANAGED, parent->getId())
                    .param(_T("interfaceObjectId"), m_id)
                    .param(_T("interfaceName"), m_name)
                    .param(_T("interfaceIpAddress"), addr)
                    .param(_T("interfaceNetMask"), addr.getMaskBits())
                    .param(_T("interfaceIndex"), m_index)
                    .post();
   }

   if (!isManaged && ConfigReadBoolean(_T("Objects.Interfaces.ClearPeerOnUnmanage"), false))
   {
      ClearPeer(getPeerInterfaceId());
      ClearPeer(getId());
   }
}

/**
 * Serialize object to JSON
 */
json_t *Interface::toJson(uint32_t flags)
{
   json_t *root = super::toJson(flags);

   lockProperties();

   json_object_set_new(root, "index", json_integer(m_index));
   json_object_set_new(root, "macAddress", m_macAddress.toJson());
   json_object_set_new(root, "ipAddressList", m_ipAddressList.toJson());
   json_object_set_new(root, "flags", json_boolean_object(m_flags, s_flags));
   int expectedState = (m_flags & IF_EXPECTED_STATE_MASK) >> 28;
   json_object_set_new(root, "expectedState", json_integer(expectedState));
   json_object_set_new(root, "expectedStateText", json_string_t(s_expectedStateText[expectedState]));
   json_object_set_new(root, "description", json_string_t(m_description));
   json_object_set_new(root, "ifAlias", json_string_t(m_ifAlias));
   json_object_set_new(root, "type", json_integer(m_type));
   json_object_set_new(root, "mtu", json_integer(m_mtu));
   json_object_set_new(root, "speed", json_integer(m_speed));
   json_object_set_new(root, "maxSpeed", json_integer(m_maxSpeed));
   if (flags & OBJECT_JSON_RUNTIME_DATA)
   {
      json_object_set_new(root, "lastKnownSpeed", json_integer(m_lastKnownSpeed));
      json_object_set_new(root, "inboundUtilization", json_integer(m_inboundUtilization));
      json_object_set_new(root, "outboundUtilization", json_integer(m_outboundUtilization));
      json_object_set_new(root, "peerLastUpdated", json_time_string(m_peerLastUpdated));
      json_object_set_new(root, "adminState", json_integer(m_adminState));
      json_object_set_new(root, "adminStateText", json_string(InterfaceAdminStateToText(static_cast<InterfaceAdminState>(m_adminState))));
      json_object_set_new(root, "operState", json_integer(m_operState));
      json_object_set_new(root, "operStateText", json_string(InterfaceOperStateToText(static_cast<InterfaceOperState>(m_operState))));
      json_object_set_new(root, "stpPortState", json_integer(static_cast<json_int_t>(m_stpPortState)));
      json_object_set_new(root, "stpPortStateText", json_string_t(STPPortStateToText(m_stpPortState)));
      json_object_set_new(root, "lastKnownOperState", json_integer(m_lastKnownOperState));
      json_object_set_new(root, "lastKnownAdminState", json_integer(m_lastKnownAdminState));
      json_object_set_new(root, "pendingOperState", json_integer(m_pendingOperState));
      json_object_set_new(root, "confirmedOperState", json_integer(m_confirmedOperState));
      json_object_set_new(root, "dot1xPaeAuthState", json_integer(m_dot1xPaeAuthState));
      json_object_set_new(root, "dot1xBackendAuthState", json_integer(m_dot1xBackendAuthState));
      json_object_set_new(root, "lastDownEventId", json_integer(m_lastDownEventId));
      json_object_set_new(root, "pendingStatus", json_integer(m_pendingStatus));
      json_object_set_new(root, "statusPollCount", json_integer(m_statusPollCount));
      json_object_set_new(root, "operStatePollCount", json_integer(m_operStatePollCount));
   }
   json_object_set_new(root, "bridgePortNumber", json_integer(m_bridgePortNumber));
   json_object_set_new(root, "peerNodeId", json_integer(m_peerNodeId));
   json_object_set_new(root, "peerInterfaceId", json_integer(m_peerInterfaceId));
   json_object_set_new(root, "aggregateInterfaceId", json_integer(m_aggregateInterfaceId));
   json_object_set_new(root, "parentInterfaceId", json_integer(m_parentInterfaceId));
   json_object_set_new(root, "peerDiscoveryProtocol", json_integer(m_peerDiscoveryProtocol));
   json_object_set_new(root, "peerDiscoveryProtocolText", json_string_t(GetLinkLayerProtocolName(m_peerDiscoveryProtocol)));
   json_object_set_new(root, "requiredPollCount", json_integer(m_requiredPollCount));
   json_object_set_new(root, "zoneUIN", json_integer(m_zoneUIN));
   json_object_set_new(root, "ifTableSuffixLen", json_integer(m_ifTableSuffixLen));
   json_object_set_new(root, "ifTableSuffix", json_integer_array(m_ifTableSuffix, m_ifTableSuffixLen));
   json_object_set_new(root, "vlans", json_integer_array(m_vlans));
   if (m_physicalLocation.valid)
      json_object_set_new(root, "physicalLocation", m_physicalLocation.toJson());

   if (m_flags & IF_OSPF_INTERFACE)
   {
      char text[64];
      json_object_set_new(root, "ospfArea", json_string(IpToStrA(m_ospfArea, text)));
      json_object_set_new(root, "ospfType", json_integer(static_cast<json_int_t>(m_ospfType)));
      if (flags & OBJECT_JSON_RUNTIME_DATA)
         json_object_set_new(root, "ospfState", json_integer(static_cast<json_int_t>(m_ospfState)));
   }

   MacAddress macAddress = m_macAddress;
   uint32_t peerInterfaceId = m_peerInterfaceId;
   unlockProperties();

   const wchar_t *vendor = FindVendorByMac(macAddress);
   json_object_set_new(root, "vendor", (vendor != nullptr) ? json_string_t(vendor) : json_null());

   const wchar_t *peerVendor = nullptr;
   if (peerInterfaceId != 0)
   {
      shared_ptr<NetObj> peer = FindObjectById(peerInterfaceId, OBJECT_INTERFACE);
      if (peer != nullptr)
         peerVendor = FindVendorByMac(static_cast<Interface&>(*peer).getMacAddress());
   }
   json_object_set_new(root, "peerVendor", (peerVendor != nullptr) ? json_string_t(peerVendor) : json_null());

   return root;
}
