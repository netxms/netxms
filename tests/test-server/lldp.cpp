/*
** NetXMS - Network Management System
** Copyright (C) 2026 Raden Solutions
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
** Tests for resolution of LLDP neighbors by management address. LLDP tables are read from simulated
** SNMP device listening on loopback address.
**
**/

#include <nms_common.h>
#include <nms_util.h>
#include <nms_core.h>
#include <testtools.h>

#define TEST_ZONE_UIN   7702

/**
 * Simulated SNMP device (supports GET and GETNEXT requests)
 */
class SimulatedDevice
{
private:
   ObjectArray<SNMP_Variable> m_mib;   // Ordered by OID
   SOCKET m_socket;
   uint16_t m_port;
   THREAD m_thread;
   bool m_stop;

   const SNMP_Variable *find(const SNMP_ObjectId& oid, bool next) const
   {
      for(int i = 0; i < m_mib.size(); i++)
      {
         int rc = m_mib.get(i)->getName().compare(oid);
         if (next ? ((rc == OID_FOLLOWING) || (rc == OID_LONGER)) : (rc == OID_EQUAL))
            return m_mib.get(i);
      }
      return nullptr;
   }

   void add(SNMP_Variable *v)
   {
      int pos = 0;
      while(pos < m_mib.size())
      {
         int rc = m_mib.get(pos)->getName().compare(v->getName());
         if ((rc == OID_FOLLOWING) || (rc == OID_LONGER))
            break;
         pos++;
      }
      if (pos < m_mib.size())
         m_mib.insert(pos, v);
      else
         m_mib.add(v);
   }

   void run()
   {
      while(!m_stop)
      {
         if (!SocketCanRead(m_socket, 50))
            continue;

         BYTE buffer[4096];
         SockAddrBuffer peer;
         socklen_t peerLen = sizeof(peer);
         int bytes = recvfrom(m_socket, reinterpret_cast<char*>(buffer), sizeof(buffer), 0, &peer.sa, &peerLen);
         if (bytes <= 0)
            continue;

         SNMP_SecurityContext securityContext("public");
         SNMP_PDU request;
         if (!request.parse(buffer, bytes, &securityContext, false))
            continue;

         SNMP_PDU response(SNMP_RESPONSE, request.getRequestId(), request.getVersion());
         for(int i = 0; i < request.getNumVariables(); i++)
         {
            const SNMP_ObjectId& oid = request.getVariable(i)->getName();
            bool next = (request.getCommand() == SNMP_GET_NEXT_REQUEST);
            const SNMP_Variable *v = find(oid, next);
            response.bindVariable((v != nullptr) ? new SNMP_Variable(*v) : new SNMP_Variable(oid, next ? ASN_END_OF_MIBVIEW : ASN_NO_SUCH_OBJECT));
         }

         SNMP_PDUBuffer encodedResponse;
         size_t size = response.encode(&encodedResponse, &securityContext);
         sendto(m_socket, reinterpret_cast<const char*>(static_cast<BYTE*>(encodedResponse)), static_cast<int>(size), 0, &peer.sa, peerLen);
      }
   }

public:
   SimulatedDevice() : m_mib(64, 64, Ownership::True)
   {
      m_stop = false;
      m_thread = INVALID_THREAD_HANDLE;
      m_socket = CreateSocket(AF_INET, SOCK_DGRAM, 0);
      AssertTrue(m_socket != INVALID_SOCKET);
      SockAddrBuffer sa;
      memset(&sa, 0, sizeof(sa));
      sa.sa4.sin_family = AF_INET;
      sa.sa4.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
      AssertTrue(bind(m_socket, &sa.sa, sizeof(struct sockaddr_in)) == 0);
      socklen_t len = sizeof(sa);
      AssertTrue(getsockname(m_socket, &sa.sa, &len) == 0);
      m_port = ntohs(sa.sa4.sin_port);
   }

   ~SimulatedDevice()
   {
      m_stop = true;
      ThreadJoin(m_thread);
      closesocket(m_socket);
   }

   void start()
   {
      m_thread = ThreadCreateEx([this] () -> void { run(); });
   }

   uint16_t getPort() const { return m_port; }

   void setInteger(const wchar_t *oid, uint32_t value)
   {
      auto v = new SNMP_Variable(oid);
      v->setValueFromUInt32(ASN_INTEGER, value);
      add(v);
   }

   void setBytes(const wchar_t *oid, const void *value, size_t size)
   {
      auto v = new SNMP_Variable(oid);
      v->setValueFromByteArray(ASN_OCTET_STRING, static_cast<const BYTE*>(value), size);
      add(v);
   }

   /**
    * Add entry to lldpRemTable or lldpV2RemTable. Chassis ID has subtype "local" unless MAC address is given.
    */
   void addNeighbor(uint32_t localPort, const char *chassisId, bool v2 = false, const MacAddress& chassisMacAddr = MacAddress::ZERO)
   {
      const wchar_t *table = v2 ? L".1.3.111.2.802.1.1.13.1.4.1.1" : L".1.0.8802.1.1.2.1.4.1.1";
      int column = v2 ? 5 : 4;
      wchar_t index[64], oid[128];
      nx_swprintf(index, 64, v2 ? L"100.%u.1.1" : L"100.%u.1", localPort);

      nx_swprintf(oid, 128, L"%s.%d.%s", table, column, index);   // chassis ID subtype
      setInteger(oid, chassisMacAddr.isValid() ? 4 : 7);
      nx_swprintf(oid, 128, L"%s.%d.%s", table, column + 1, index);   // chassis ID
      if (chassisMacAddr.isValid())
         setBytes(oid, chassisMacAddr.value(), chassisMacAddr.length());
      else
         setBytes(oid, chassisId, strlen(chassisId));
      nx_swprintf(oid, 128, L"%s.%d.%s", table, column + 2, index);   // port ID subtype
      setInteger(oid, 7);
      nx_swprintf(oid, 128, L"%s.%d.%s", table, column + 3, index);   // port ID
      setBytes(oid, "1", 1);
      nx_swprintf(oid, 128, L"%s.%d.%s", table, column + 5, index);   // system name
      setBytes(oid, "", 0);
   }

   /**
    * Add entry to lldpRemManAddrTable or lldpV2RemManAddrTable. Address is given as part of table index (subtype, length, value).
    */
   void addManagementAddress(uint32_t localPort, const wchar_t *address, bool v2 = false)
   {
      wchar_t oid[256];
      nx_swprintf(oid, 256, v2 ? L".1.3.111.2.802.1.1.13.1.4.2.1.3.100.%u.1.1.%s" : L".1.0.8802.1.1.2.1.4.2.1.3.100.%u.1.%s", localPort, address);
      setInteger(oid, 2);
   }
};

/**
 * Create node that is not picked up by poll manager, with single interface
 */
static shared_ptr<Node> CreateTestNode(const wchar_t *ipAddr, int32_t zoneUIN, const char *macAddr = nullptr)
{
   NewNodeData data(InetAddress::parse(ipAddr));
   data.zoneUIN = zoneUIN;
   shared_ptr<Node> node = make_shared<Node>(&data, 0);
   node->unpublish();
   NetObjInsert(node, true, false);

   InterfaceInfo info(1);
   info.ipAddrList.add(InetAddress::parse(ipAddr));
   if (macAddr != nullptr)
      memcpy(info.macAddr, MacAddress::parse(macAddr).value(), MAC_ADDR_LENGTH);
   AssertNotNull(node->createNewInterface(&info, false, true));
   return node;
}

/**
 * Get ID of object to which neighbor on given local port was resolved
 */
static uint32_t GetNeighborId(const LinkLayerNeighbors& nbs, LinkLayerDataSource source, uint32_t localPort)
{
   for(int i = 0; i < nbs.getObservationCount(); i++)
   {
      LinkLayerObservation *o = nbs.getObservation(i);
      if ((o->source == source) && (o->localPort == localPort))
         return o->remoteObjectId;
   }
   AssertTrueEx(false, L"Neighbor record not found");
   return 0;
}

/**
 * Test resolution of LLDP neighbors by management address
 */
void TestLldpManagementAddress()
{
   AssertTrue(IsZoningEnabled());
   shared_ptr<Zone> zone = make_shared<Zone>(TEST_ZONE_UIN, L"LLDP Test Zone");
   NetObjInsert(zone, true, false);
   shared_ptr<WirelessDomain> domain = make_shared<WirelessDomain>(L"LLDP Test Domain");
   NetObjInsert(domain, true, false);
   json_t *json = json_object();
   json_object_set_new(json, "zoneUIN", json_integer(TEST_ZONE_UIN));
   AssertEquals(domain->modifyFromJSON(json, nullptr), RCC_SUCCESS);
   json_decref(json);

   shared_ptr<Node> nodeInOtherZone = CreateTestNode(L"10.255.252.1", 0);
   shared_ptr<Node> nodeV4 = CreateTestNode(L"10.255.252.1", TEST_ZONE_UIN);
   shared_ptr<Node> nodeV6 = CreateTestNode(L"2001:db8:3929::1", TEST_ZONE_UIN);
   shared_ptr<Node> nodeWithMac = CreateTestNode(L"10.255.252.2", TEST_ZONE_UIN, "02:00:5E:20:00:01");
   shared_ptr<AccessPoint> ap = make_shared<AccessPoint>(L"LLDP Test AP", 1, MacAddress::parse("02:00:5E:20:00:02"));
   NetObjInsert(ap, true, false);
   ap->attachToDomain(domain->getId(), 0);
   ap->setIpAddress(InetAddress::parse(L"10.255.252.3"));

   SimulatedDevice device;
   device.addNeighbor(1, "ipv4");
   device.addManagementAddress(1, L"1.4.10.255.252.1");
   device.addNeighbor(2, "ipv6");
   device.addManagementAddress(2, L"2.16.32.1.13.184.57.41.0.0.0.0.0.0.0.0.0.1");
   device.addNeighbor(3, "multiple");
   device.addManagementAddress(3, L"1.4.10.255.252.99");
   device.addManagementAddress(3, L"2.16.32.1.13.184.57.41.0.0.0.0.0.0.0.0.0.1");
   device.addNeighbor(4, "ap");
   device.addManagementAddress(4, L"1.4.10.255.252.3");
   device.addNeighbor(5, "mac", false, MacAddress::parse("02:00:5E:20:00:01"));
   device.addManagementAddress(5, L"1.4.10.255.252.1");
   device.addNeighbor(6, "no address");
   device.addNeighbor(7, "address of local node");
   device.addManagementAddress(7, L"1.4.10.255.252.10");
   device.addNeighbor(8, "malformed");
   device.addManagementAddress(8, L"6.6.2.0.94.32.0.1");        // MAC address
   device.addManagementAddress(8, L"1.5.10.255.252.1");         // length does not match number of elements
   device.addManagementAddress(8, L"1.4.10.255.252.257");       // not a byte
   device.addManagementAddress(8, L"1");
   device.addNeighbor(1, "ipv4", true);
   device.addManagementAddress(1, L"1.4.10.255.252.1", true);
   device.addNeighbor(2, "ipv6", true);
   device.addManagementAddress(2, L"2.16.32.1.13.184.57.41.0.0.0.0.0.0.0.0.0.1", true);
   device.start();

   NewNodeData data(InetAddress::parse(L"127.0.0.1"));
   data.zoneUIN = TEST_ZONE_UIN;
   data.snmpPort = device.getPort();
   shared_ptr<Node> node = make_shared<Node>(&data, 0);
   node->unpublish();
   NetObjInsert(node, true, false);
   InterfaceInfo info(1);
   info.ipAddrList.add(InetAddress::parse(L"10.255.252.10"));
   AssertNotNull(node->createNewInterface(&info, false, true));
   node->setCapability(NC_IS_SNMP | NC_IS_LLDP | NC_LLDP_V2_MIB);

   shared_ptr<LinkLayerNeighbors> nbs = BuildLinkLayerNeighborList(node.get());
   AssertEquals(nbs->getObservationCount(), 10);

   StartTest(L"LLDP neighbor lookup by management address - LLDP-MIB");
   AssertEquals(GetNeighborId(*nbs, LinkLayerDataSource::LLDP, 1), nodeV4->getId());
   AssertEquals(GetNeighborId(*nbs, LinkLayerDataSource::LLDP, 2), nodeV6->getId());
   AssertEquals(GetNeighborId(*nbs, LinkLayerDataSource::LLDP, 3), nodeV6->getId());
   EndTest();

   StartTest(L"LLDP neighbor lookup by management address - LLDP-V2-MIB");
   AssertEquals(GetNeighborId(*nbs, LinkLayerDataSource::LLDP_V2, 1), nodeV4->getId());
   AssertEquals(GetNeighborId(*nbs, LinkLayerDataSource::LLDP_V2, 2), nodeV6->getId());
   EndTest();

   StartTest(L"LLDP neighbor lookup by management address - access point");
   AssertEquals(GetNeighborId(*nbs, LinkLayerDataSource::LLDP, 4), ap->getId());
   EndTest();

   StartTest(L"LLDP neighbor lookup by management address - chassis ID has priority");
   AssertEquals(GetNeighborId(*nbs, LinkLayerDataSource::LLDP, 5), nodeWithMac->getId());
   EndTest();

   StartTest(L"LLDP neighbor lookup by management address - no usable address");
   AssertEquals(GetNeighborId(*nbs, LinkLayerDataSource::LLDP, 6), 0u);
   AssertEquals(GetNeighborId(*nbs, LinkLayerDataSource::LLDP, 7), 0u);
   AssertEquals(GetNeighborId(*nbs, LinkLayerDataSource::LLDP, 8), 0u);
   EndTest();

   node->deleteObject();
   nodeInOtherZone->deleteObject();
   nodeV4->deleteObject();
   nodeV6->deleteObject();
   nodeWithMac->deleteObject();
   ap->deleteObject();
   domain->deleteObject();
   zone->deleteObject();
}
