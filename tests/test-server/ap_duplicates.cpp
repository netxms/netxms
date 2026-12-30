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
** File: ap_duplicates.cpp
**
** Tests for conflicts between access points managed by wireless domain and node
** objects: address index, blocking of node creation, wireless domain zone and
** handling of nodes that duplicate access points.
**
**/

#include <nms_common.h>
#include <nms_util.h>
#include <nms_core.h>
#include <testtools.h>

/**
 * Create node object that is not picked up by poll manager, with single interface
 */
static shared_ptr<Node> CreateNodeWithInterface(const wchar_t *ipAddr, int32_t zoneUIN, const char *macAddr)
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
 * Create access point in given domain
 */
static shared_ptr<AccessPoint> CreateAccessPoint(const wchar_t *name, const WirelessDomain& domain, const char *macAddr, const wchar_t *ipAddr)
{
   shared_ptr<AccessPoint> ap = make_shared<AccessPoint>(name, 1, MacAddress::parse(macAddr));
   NetObjInsert(ap, true, false);
   ap->attachToDomain(domain.getId(), 0);
   ap->setIpAddress(InetAddress::parse(ipAddr));
   return ap;
}

/**
 * Get number of events with given code logged for given object
 */
static int GetEventCount(uint32_t eventCode, uint32_t objectId)
{
   wchar_t query[256];
   nx_swprintf(query, 256, L"SELECT count(*) FROM event_log WHERE event_code=%u AND event_source=%u", eventCode, objectId);
   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
   DB_RESULT hResult = DBSelect(hdb, query);
   AssertNotNull(hResult);
   int count = DBGetFieldLong(hResult, 0, 0);
   DBFreeResult(hResult);
   DBConnectionPoolReleaseConnection(hdb);
   return count;
}

/**
 * Wait until given number of events is logged for given object
 */
static void WaitForEvents(uint32_t eventCode, uint32_t objectId, int expectedCount)
{
   for(int i = 0; (i < 100) && (GetEventCount(eventCode, objectId) < expectedCount); i++)
      ThreadSleepMs(100);
   AssertEquals(GetEventCount(eventCode, objectId), expectedCount);
}

/**
 * Save object to database and read single field of its record
 */
static String SaveAndReadField(NetObj *object, const wchar_t *table, const wchar_t *column)
{
   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
   AssertTrue(DBBegin(hdb));
   object->beginSave();
   bool success = object->saveToDatabase(hdb);
   if (success)
      DBCommit(hdb);
   else
      DBRollback(hdb);
   AssertTrue(success);

   wchar_t query[256];
   nx_swprintf(query, 256, L"SELECT %s FROM %s WHERE id=%u", column, table, object->getId());
   DB_RESULT hResult = DBSelect(hdb, query);
   AssertNotNull(hResult);
   AssertEquals(DBGetNumRows(hResult), 1);
   wchar_t buffer[256];
   String value(DBGetField(hResult, 0, 0, buffer, 256));
   DBFreeResult(hResult);
   DBConnectionPoolReleaseConnection(hdb);
   return value;
}

/**
 * Set zone of wireless domain
 */
static uint32_t SetDomainZone(WirelessDomain *domain, int32_t zoneUIN)
{
   json_t *json = json_object();
   json_object_set_new(json, "zoneUIN", json_integer(zoneUIN));
   uint32_t rcc = domain->modifyFromJSON(json, nullptr);
   json_decref(json);
   return rcc;
}

/**
 * Test conflicts between access points and nodes
 */
void TestAccessPointDuplicates()
{
   shared_ptr<WirelessDomain> domain = make_shared<WirelessDomain>(L"AP Duplicates Test Domain");
   NetObjInsert(domain, true, false);

   shared_ptr<Zone> zone = make_shared<Zone>(7701, L"AP Duplicates Test Zone");
   NetObjInsert(zone, true, false);

   StartTest(L"Access point address index");
   AssertTrue(IsZoningEnabled());
   shared_ptr<AccessPoint> ap = CreateAccessPoint(L"AP Duplicates Test AP 1", *domain, "02:00:5E:10:00:01", L"10.255.253.1");
   InetAddress apAddr = InetAddress::parse(L"10.255.253.1");
   AssertEquals(ap->getZoneUIN(), 0);
   AssertTrue(FindAccessPointByIP(0, apAddr) == ap);
   AssertTrue(FindAccessPointByIP(ALL_ZONES, apAddr) == ap);
   AssertNull(FindAccessPointByIP(7701, apAddr));
   AssertNull(FindAccessPointByIP(0, InetAddress::parse(L"10.255.253.2")));

   ap->setIpAddress(InetAddress::parse(L"10.255.253.2"));
   AssertNull(FindAccessPointByIP(0, apAddr));
   AssertTrue(FindAccessPointByIP(0, InetAddress::parse(L"10.255.253.2")) == ap);
   ap->setIpAddress(apAddr);
   AssertEquals(static_cast<const wchar_t*>(SaveAndReadField(ap.get(), L"access_points", L"ip_address")), L"10.255.253.1");
   EndTest();

   StartTest(L"Wireless domain zone");
   AssertEquals(domain->getZoneUIN(), -1);
   AssertEquals(domain->getEffectiveZoneUIN(), -1);
   AssertEquals(static_cast<const wchar_t*>(SaveAndReadField(domain.get(), L"wireless_domains", L"zone_uin")), L"-1");
   AssertEquals(SetDomainZone(domain.get(), 7799), RCC_INVALID_ZONE_ID);
   AssertEquals(domain->getZoneUIN(), -1);
   AssertEquals(SetDomainZone(domain.get(), 7701), RCC_SUCCESS);
   AssertEquals(domain->getEffectiveZoneUIN(), 7701);
   AssertEquals(ap->getZoneUIN(), 7701);
   AssertNull(FindAccessPointByIP(0, apAddr));
   AssertTrue(FindAccessPointByIP(7701, apAddr) == ap);
   AssertEquals(static_cast<const wchar_t*>(SaveAndReadField(domain.get(), L"wireless_domains", L"zone_uin")), L"7701");
   EndTest();

   StartTest(L"Node creation on address of access point");
   NewNodeData conflictData(apAddr);
   conflictData.zoneUIN = 7701;
   uint32_t rcc = RCC_SUCCESS;
   AssertNull(PollNewNode(&conflictData, &rcc));
   AssertEquals(rcc, RCC_IP_ADDRESS_CONFLICT);
   EndTest();

   StartTest(L"Duplicate node matched by MAC address");
   // Node is in another zone and has another IP address: only MAC address matches
   shared_ptr<Node> node = CreateNodeWithInterface(L"10.255.253.10", 0, "02:00:5E:10:00:01");
   AssertTrue(FindNodeByMAC(MacAddress::parse("02:00:5E:10:00:01")) == node);
   AssertTrue(FindAccessPointByMAC(MacAddress::parse("02:00:5E:10:00:01")) == ap);

   AssertTrue(ap->resolveDuplicateNode(false) == node);
   AssertFalse(node->isDeleted());
   WaitForEvents(EVENT_AP_DUPLICATE_NODE, ap->getId(), 1);
   AssertNull(ap->resolveDuplicateNode(false));   // Same node is reported only once
   ThreadSleepMs(500);
   AssertEquals(GetEventCount(EVENT_AP_DUPLICATE_NODE, ap->getId()), 1);

   AssertTrue(ap->resolveDuplicateNode(true) == node);
   AssertTrue(node->isDeleted());
   WaitForEvents(EVENT_AP_DUPLICATE_NODE_DELETED, ap->getId(), 1);
   AssertNull(ap->resolveDuplicateNode(true));
   EndTest();

   StartTest(L"Duplicate node matched by IP address");
   AssertEquals(SetDomainZone(domain.get(), -1), RCC_SUCCESS);
   shared_ptr<AccessPoint> ap2 = CreateAccessPoint(L"AP Duplicates Test AP 2", *domain, "02:00:5E:10:00:02", L"10.255.253.20");

   // MAC address of node is known and differs, access point is down: address could be reused by another device
   shared_ptr<Node> otherDevice = CreateNodeWithInterface(L"10.255.253.20", 0, "02:00:5E:10:00:99");
   ap2->updateState(AP_DOWN);
   AssertNull(ap2->resolveDuplicateNode(true));
   AssertFalse(otherDevice->isDeleted());

   // Same node while access point is up
   ap2->updateState(AP_UP);
   AssertTrue(ap2->resolveDuplicateNode(true) == otherDevice);
   AssertTrue(otherDevice->isDeleted());

   // MAC address of node is not known, access point is down
   shared_ptr<Node> nodeWithoutMac = CreateNodeWithInterface(L"10.255.253.20", 0, nullptr);
   ap2->updateState(AP_DOWN);
   AssertTrue(ap2->resolveDuplicateNode(true) == nodeWithoutMac);
   AssertTrue(nodeWithoutMac->isDeleted());

   // Node with same address in another zone is not a duplicate
   shared_ptr<Node> nodeInOtherZone = CreateNodeWithInterface(L"10.255.253.20", 7701, nullptr);
   ap2->updateState(AP_UP);
   AssertNull(ap2->resolveDuplicateNode(true));
   AssertFalse(nodeInOtherZone->isDeleted());
   nodeInOtherZone->deleteObject();
   EndTest();

   StartTest(L"Access point removal from address index");
   ap->deleteObject();
   ap2->deleteObject();
   AssertNull(FindAccessPointByIP(ALL_ZONES, apAddr));
   AssertNull(FindAccessPointByIP(ALL_ZONES, InetAddress::parse(L"10.255.253.20")));
   AssertNull(FindAccessPointByMAC(MacAddress::parse("02:00:5E:10:00:01")));
   domain->deleteObject();
   zone->deleteObject();
   EndTest();
}
