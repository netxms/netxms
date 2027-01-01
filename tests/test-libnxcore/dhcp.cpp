/*
** NetXMS - Network Management System
** Copyright (C) 2003-2027 Raden Solutions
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
** File: dhcp.cpp
**
** Unit tests for DHCP lease snapshot and address resolution using DHCP leases
**
**/

#include <nms_common.h>
#include <nms_util.h>
#include <nxcpapi.h>
#include <nms_core.h>
#include <testtools.h>

/**
 * Fixed point in time used by tests
 */
#define NOW static_cast<time_t>(1800000000)

/**
 * Add lease to the list
 */
static DhcpLeaseInfo *AddLease(ObjectArray<DhcpLeaseInfo> *leases, const wchar_t *ipAddr, const wchar_t *macAddr, const wchar_t *hostname,
      time_t lastTransaction, time_t expiration, int16_t state = DHCP_LEASE_STATE_ACTIVE)
{
   auto lease = new DhcpLeaseInfo();
   lease->ipAddress = InetAddress::parse(ipAddr);
   if (macAddr != nullptr)
      lease->macAddress = MacAddress::parse(macAddr);
   lease->hostname = hostname;
   lease->lastTransaction = lastTransaction;
   lease->expiration = expiration;
   lease->state = state;
   leases->add(lease);
   return lease;
}

/**
 * Get host name from lease found by IP address
 */
static std::string HostByIP(const DhcpLeaseSnapshot& s, const wchar_t *ipAddr, time_t now = NOW)
{
   const DhcpLeaseRecord *r = s.findByIP(InetAddress::parse(ipAddr), now);
   return (r != nullptr) ? r->hostname : std::string("(none)");
}

/**
 * Get host name from lease found by MAC address
 */
static std::string HostByMAC(const DhcpLeaseSnapshot& s, const wchar_t *macAddr, time_t now = NOW)
{
   const DhcpLeaseRecord *r = s.findByMAC(MacAddress::parse(macAddr), now);
   return (r != nullptr) ? r->hostname : std::string("(none)");
}

/**
 * Tests for DHCP lease snapshot
 */
void TestDhcpLeaseSnapshot()
{
   StartTest(L"DHCP lease snapshot: selection of leases");
   ObjectArray<DhcpLeaseInfo> leases(0, 16, Ownership::True);
   AddLease(&leases, L"10.0.0.20", L"00:11:22:33:44:20", L"host20", 0, NOW + 600);
   AddLease(&leases, L"10.0.0.3", L"00:11:22:33:44:03", L"host3", 0, NOW + 600);
   AddLease(&leases, L"10.0.0.100", L"00:11:22:33:44:01", L"host100", 0, 0);
   AddLease(&leases, L"10.0.0.4", L"00:11:22:33:44:04", L"expired", 0, NOW - 600, DHCP_LEASE_STATE_EXPIRED);
   AddLease(&leases, L"10.0.0.5", L"00:11:22:33:44:05", L"reservation", 0, 0, DHCP_LEASE_STATE_INACTIVE);
   AddLease(&leases, L"10.0.0.6", L"00:11:22:33:44:06", L"offered", 0, NOW + 60, DHCP_LEASE_STATE_OFFERED);
   AddLease(&leases, L"10.0.0.7", nullptr, L"nomac", 0, NOW + 600);
   AddLease(&leases, L"10.0.0.8", L"00:00:00:00:00:00", L"nullmac", 0, NOW + 600);
   AddLease(&leases, L"0.0.0.0", L"00:11:22:33:44:09", L"noaddr", 0, NOW + 600);
   AddLease(&leases, L"2001:db8:1::", L"00:11:22:33:44:0A", L"prefix", 0, NOW + 600)->ipAddress.setMaskBits(56);
   AddLease(&leases, L"2001:db8::10", L"00:11:22:33:44:0B", L"host6", 0, NOW + 600);
   DhcpLeaseSnapshot s(5, leases, NOW);
   AssertEquals(static_cast<int>(s.size()), 4);
   AssertEquals(s.getZoneUIN(), 5);
   AssertTrue(HostByIP(s, L"10.0.0.20") == "host20");
   AssertTrue(HostByIP(s, L"10.0.0.3") == "host3");
   AssertTrue(HostByIP(s, L"10.0.0.100") == "host100");
   AssertTrue(HostByIP(s, L"2001:db8::10") == "host6");
   AssertTrue(HostByIP(s, L"10.0.0.4") == "(none)");
   AssertTrue(HostByIP(s, L"10.0.0.5") == "(none)");
   AssertTrue(HostByIP(s, L"10.0.0.99") == "(none)");
   AssertTrue(HostByIP(s, L"2001:db8:1::") == "(none)");
   AssertTrue(HostByMAC(s, L"00:11:22:33:44:01") == "host100");
   AssertTrue(HostByMAC(s, L"00:11:22:33:44:20") == "host20");
   AssertTrue(HostByMAC(s, L"00:11:22:33:44:0B") == "host6");
   AssertTrue(HostByMAC(s, L"00:11:22:33:44:06") == "(none)");
   AssertTrue(HostByMAC(s, L"FF:FF:FF:FF:FF:FF") == "(none)");
   EndTest();

   StartTest(L"DHCP lease snapshot: address with network mask");
   InetAddress addr = InetAddress::parse(L"10.0.0.20");
   addr.setMaskBits(24);
   AssertNotNull(s.findByIP(addr, NOW));
   EndTest();

   StartTest(L"DHCP lease snapshot: lease expiration");
   AssertTrue(HostByIP(s, L"10.0.0.20", NOW + 599) == "host20");
   AssertTrue(HostByIP(s, L"10.0.0.20", NOW + 600) == "(none)");
   AssertTrue(HostByMAC(s, L"00:11:22:33:44:20", NOW + 600) == "(none)");
   AssertTrue(HostByIP(s, L"10.0.0.100", NOW + 86399) == "host100");
   AssertTrue(HostByIP(s, L"10.0.0.100", NOW + 86400) == "(none)");
   EndTest();

   StartTest(L"DHCP lease snapshot: multiple leases for same address");
   ObjectArray<DhcpLeaseInfo> leases2(0, 16, Ownership::True);
   AddLease(&leases2, L"10.1.0.1", L"00:11:22:33:55:01", L"old", NOW - 500, NOW + 3000);
   AddLease(&leases2, L"10.2.0.1", L"00:11:22:33:55:01", L"new", NOW - 100, NOW + 600);
   AddLease(&leases2, L"10.1.0.2", L"00:11:22:33:55:02", L"expires-first", 0, NOW + 100);
   AddLease(&leases2, L"10.2.0.2", L"00:11:22:33:55:02", L"expires-last", 0, NOW + 200);
   AddLease(&leases2, L"10.1.0.3", L"00:11:22:33:55:03", L"v4", NOW - 500, NOW + 600);
   AddLease(&leases2, L"2001:db8::3", L"00:11:22:33:55:03", L"v6", NOW - 100, NOW + 900);
   DhcpLeaseSnapshot s2(0, leases2, NOW);
   AssertTrue(HostByMAC(s2, L"00:11:22:33:55:01") == "new");
   AssertTrue(HostByMAC(s2, L"00:11:22:33:55:01", NOW + 700) == "old");
   AssertTrue(HostByMAC(s2, L"00:11:22:33:55:02") == "expires-last");
   AssertTrue(HostByMAC(s2, L"00:11:22:33:55:03") == "v4");
   AssertTrue(HostByMAC(s2, L"00:11:22:33:55:03", NOW + 700) == "v6");
   EndTest();

   StartTest(L"DHCP lease snapshot: search by MAC address pattern");
   static const BYTE pattern[] = { 0x33, 0x55 };
   HashSet<MacAddress> macs;
   s2.findMacAddressByPattern(pattern, sizeof(pattern), &macs, 100, NOW);
   AssertEquals(macs.size(), 3);
   HashSet<MacAddress> limited;
   s2.findMacAddressByPattern(pattern, sizeof(pattern), &limited, 2, NOW);
   AssertEquals(limited.size(), 2);
   EndTest();

   StartTest(L"DHCP lease lookup across servers");
   time_t now = time(nullptr);
   ObjectArray<DhcpLeaseInfo> l1(0, 16, Ownership::True), l2(0, 16, Ownership::True);
   AddLease(&l1, L"10.0.0.1", L"00:11:22:33:66:01", L"zone1", now - 50, now + 600);
   AddLease(&l1, L"10.0.0.2", L"00:11:22:33:66:02", L"stale", now - 500, now + 600);
   AddLease(&l2, L"10.0.0.1", L"00:11:22:33:66:03", L"zone2", now - 50, now + 600);
   AddLease(&l2, L"10.0.0.9", L"00:11:22:33:66:02", L"\x0445\x043E\x0441\x0442", now - 50, now + 600);
   SetDhcpLeaseSnapshot(1, make_shared<DhcpLeaseSnapshot>(1, l1, now));
   SetDhcpLeaseSnapshot(2, make_shared<DhcpLeaseSnapshot>(2, l2, now));
   DhcpLeaseRecord r;
   AssertTrue(FindDhcpLeaseByIP(1, InetAddress::parse(L"10.0.0.1"), &r));
   AssertTrue(r.hostname == "zone1");
   AssertTrue(FindDhcpLeaseByIP(2, InetAddress::parse(L"10.0.0.1"), &r));
   AssertTrue(r.hostname == "zone2");
   AssertFalse(FindDhcpLeaseByIP(3, InetAddress::parse(L"10.0.0.1"), &r));
   AssertFalse(FindDhcpLeaseByIP(1, InetAddress(), &r));
   AssertTrue(FindDhcpLeaseByMAC(MacAddress::parse(L"00:11:22:33:66:02"), &r));
   AssertTrue(r.hostname == "\xD1\x85\xD0\xBE\xD1\x81\xD1\x82");
   RemoveDhcpLeaseSnapshot(2);
   AssertTrue(FindDhcpLeaseByMAC(MacAddress::parse(L"00:11:22:33:66:02"), &r));
   AssertTrue(r.hostname == "stale");
   AssertTrue(GetDhcpLeaseSnapshot(2) == nullptr);
   RemoveDhcpLeaseSnapshot(1);
   AssertFalse(FindDhcpLeaseByMAC(MacAddress::parse(L"00:11:22:33:66:02"), &r));
   EndTest();
}
