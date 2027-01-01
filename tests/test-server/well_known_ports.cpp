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
** File: well_known_ports.cpp
**
** Tests for selection of well-known ports by zone
**
**/

#include <nms_common.h>
#include <nms_util.h>
#include <nms_core.h>
#include <testtools.h>

/**
 * Zones used by the test. Port lists are not bound to zone objects, so zones do not have to exist.
 */
#define TEST_ZONE    4351
#define OTHER_ZONE   4352

/**
 * Replace port list for given zone
 */
static void SetPorts(const wchar_t *tag, int32_t zoneUIN, std::initializer_list<uint16_t> ports)
{
   NXCPMessage request(CMD_UPDATE_WELL_KNOWN_PORT_LIST, 1);
   request.setField(VID_ZONE_PORT_COUNT, static_cast<uint32_t>(ports.size()));
   uint32_t fieldId = VID_ZONE_PORT_LIST_BASE;
   for(uint16_t p : ports)
      request.setField(fieldId++, p);
   AssertEquals(UpdateWellKnownPortList(request, tag, zoneUIN), static_cast<uint32_t>(RCC_SUCCESS));
}

/**
 * Check port list returned for given zone
 */
static void CheckPorts(const wchar_t *tag, int32_t zoneUIN, std::initializer_list<uint16_t> expected)
{
   IntegerArray<uint16_t> ports = GetWellKnownPorts(tag, zoneUIN);
   AssertEquals(ports.size(), static_cast<int>(expected.size()));
   int index = 0;
   for(uint16_t p : expected)
      AssertEquals(ports.get(index++), p);
}

/**
 * Test selection of well-known ports
 */
void TestWellKnownPorts()
{
   StartTest(L"Well-known ports: default ports");
   CheckPorts(L"agent", TEST_ZONE, { 4700 });
   CheckPorts(L"snmp", TEST_ZONE, { 161 });
   CheckPorts(L"ssh", TEST_ZONE, { 22 });
   CheckPorts(L"vnc", TEST_ZONE, { 5900 });
   EndTest();

   StartTest(L"Well-known ports: list for all zones");
   SetPorts(L"snmp", ALL_ZONES, { 1161, 161 });
   CheckPorts(L"snmp", TEST_ZONE, { 1161, 161 });
   CheckPorts(L"snmp", 0, { 1161, 161 });
   CheckPorts(L"ssh", TEST_ZONE, { 22 });
   EndTest();

   StartTest(L"Well-known ports: zone list combined with list for all zones");
   SetPorts(L"snmp", TEST_ZONE, { 2161 });
   SetPorts(L"snmp", OTHER_ZONE, { 3161 });
   CheckPorts(L"snmp", TEST_ZONE, { 2161, 1161, 161 });
   CheckPorts(L"snmp", OTHER_ZONE, { 3161, 1161, 161 });
   EndTest();

   StartTest(L"Well-known ports: list for all zones changed after zone list");
   SetPorts(L"snmp", ALL_ZONES, { 161, 1161 });
   CheckPorts(L"snmp", TEST_ZONE, { 2161, 161, 1161 });
   CheckPorts(L"snmp", OTHER_ZONE, { 3161, 161, 1161 });
   EndTest();

   StartTest(L"Well-known ports: same port in zone list and in list for all zones");
   SetPorts(L"snmp", TEST_ZONE, { 1161, 2161, 161 });
   CheckPorts(L"snmp", TEST_ZONE, { 1161, 2161, 161 });
   CheckPorts(L"snmp", OTHER_ZONE, { 3161, 161, 1161 });
   EndTest();

   StartTest(L"Well-known ports: order of ports after reload from database");
   LoadWellKnownPortList();
   CheckPorts(L"snmp", TEST_ZONE, { 1161, 2161, 161 });
   CheckPorts(L"snmp", OTHER_ZONE, { 3161, 161, 1161 });
   SetPorts(L"snmp", TEST_ZONE, { 2161 });
   EndTest();

   StartTest(L"Well-known ports: list for all zones removed");
   SetPorts(L"snmp", ALL_ZONES, {});
   CheckPorts(L"snmp", TEST_ZONE, { 2161 });
   SetPorts(L"snmp", TEST_ZONE, {});
   SetPorts(L"snmp", OTHER_ZONE, {});
   CheckPorts(L"snmp", TEST_ZONE, { 161 });
   EndTest();
}
