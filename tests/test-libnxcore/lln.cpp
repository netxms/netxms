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
** File: lln.cpp
**
** Unit tests for link layer neighbor records: text form of remote chassis and port IDs and record comparison.
**
**/

#include <nms_common.h>
#include <nms_util.h>
#include <nxcpapi.h>
#include <nms_core.h>
#include <testtools.h>

/**
 * Create LLDP record with given chassis ID
 */
static LinkLayerObservation CreateLldpRecord(uint32_t chassisIdSubtype, const void *chassisId, size_t chassisIdLength)
{
   LinkLayerObservation o(LinkLayerDataSource::LLDP, LL_PROTO_LLDP);
   o.setRemoteChassisId(chassisIdSubtype, static_cast<const BYTE*>(chassisId), chassisIdLength);
   return o;
}

/**
 * Tests for link layer neighbor records
 */
void TestLinkLayerNeighborRecords()
{
   StartTest(_T("Link layer neighbor record: MAC address chassis ID"));
   static const BYTE mac[] = { 0x00, 0x07, 0xAF, 0xEB, 0x6D, 0x81 };
   AssertEquals(CreateLldpRecord(4, mac, sizeof(mac)).getRemoteChassisIdAsText().cstr(), _T("00:07:AF:EB:6D:81"));
   static const BYTE macWithZeroes[] = { 0x00, 0x07, 0xAF, 0xEB, 0x6D, 0x81, 0x00, 0x00, 0x00, 0x00 };
   AssertEquals(CreateLldpRecord(4, macWithZeroes, sizeof(macWithZeroes)).getRemoteChassisIdAsText().cstr(), _T("00:07:AF:EB:6D:81"));
   AssertEquals(CreateLldpRecord(4, "00-07-AF-EB-6D-81", 17).getRemoteChassisIdAsText().cstr(), _T("00-07-AF-EB-6D-81"));
   EndTest();

   StartTest(_T("Link layer neighbor record: network address chassis ID"));
   static const BYTE ipv4[] = { 0x01, 10, 5, 4, 210 };
   AssertEquals(CreateLldpRecord(5, ipv4, sizeof(ipv4)).getRemoteChassisIdAsText().cstr(), _T("10.5.4.210"));
   static const BYTE ipv6[] = { 0x02, 0xFE, 0x80, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0x01 };
   AssertEquals(CreateLldpRecord(5, ipv6, sizeof(ipv6)).getRemoteChassisIdAsText().cstr(), _T("fe80::1"));
   EndTest();

   StartTest(_T("Link layer neighbor record: text and binary IDs"));
   AssertEquals(CreateLldpRecord(7, "sw-core\0\0", 9).getRemoteChassisIdAsText().cstr(), _T("sw-core"));
   static const BYTE binary[] = { 0x01, 0x02, 0xAB };
   AssertEquals(CreateLldpRecord(7, binary, sizeof(binary)).getRemoteChassisIdAsText().cstr(), _T("0102AB"));
   AssertEquals(CreateLldpRecord(7, nullptr, 0).getRemoteChassisIdAsText().cstr(), _T(""));
   LinkLayerObservation o(LinkLayerDataSource::LLDP, LL_PROTO_LLDP);
   o.setRemotePortId(5, reinterpret_cast<const BYTE*>("gi1/0/8"), 7);
   AssertEquals(o.getRemotePortIdAsText().cstr(), _T("gi1/0/8"));
   o.setRemotePortId(3, mac, sizeof(mac));
   AssertEquals(o.getRemotePortIdAsText().cstr(), _T("00:07:AF:EB:6D:81"));
   EndTest();

   StartTest(_T("Link layer neighbor record: STP bridge ID"));
   LinkLayerObservation stp(LinkLayerDataSource::STP, LL_PROTO_STP);
   static const BYTE bridgeId[] = { 0x80, 0x01, 0x00, 0x07, 0xAF, 0xEB, 0x6D, 0x81 };
   stp.setRemoteChassisId(0, bridgeId, sizeof(bridgeId));
   AssertEquals(stp.getRemoteChassisIdAsText().cstr(), _T("32769/00:07:AF:EB:6D:81"));
   EndTest();

   StartTest(_T("Link layer neighbor record: comparison"));
   LinkLayerObservation a = CreateLldpRecord(4, mac, sizeof(mac));
   a.remoteSystemName = _T("sw-core");
   LinkLayerObservation b(a);
   AssertTrue(a.equals(b));
   b.remoteIfIndex = 8;
   AssertFalse(a.equals(b));
   b = a;
   b.remoteMacAddress = MacAddress::ZERO;   // invalid MAC address is equal to empty one
   AssertTrue(a.equals(b));
   b.remoteSystemName = _T("sw-san");
   AssertFalse(a.equals(b));
   EndTest();
}
