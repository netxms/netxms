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
** File: fdb.cpp
**
** Unit tests for ResolveFdbVlans: finding VLAN ID of switch forwarding database
** entries for which device driver provided only filtering database ID.
**
**/

#include <nms_common.h>
#include <nms_util.h>
#include <nxcpapi.h>
#include <nms_core.h>
#include <testtools.h>

/**
 * Add forwarding database entry as device driver does
 */
static void AddEntry(StructArray<ForwardingDatabaseEntry> *entries, uint32_t fdbId, uint16_t vlanId)
{
   ForwardingDatabaseEntry *e = new(entries->addPlaceholder()) ForwardingDatabaseEntry();
   e->bridgePort = 1;
   e->fdbId = fdbId;
   e->vlanId = vlanId;
   e->type = 3;
}

/**
 * Add element to VLAN to filtering database mapping
 */
static void AddMapping(StructArray<VlanFdbId> *mapping, uint32_t vlanId, uint32_t fdbId)
{
   VlanFdbId *m = mapping->addPlaceholder();
   m->vlanId = vlanId;
   m->fdbId = fdbId;
}

/**
 * Get VLAN ID of entry at given position
 */
static inline uint32_t VlanAt(const StructArray<ForwardingDatabaseEntry>& entries, int index)
{
   return entries.get(index)->vlanId;
}

/**
 * VLAN ID is taken from mapping provided by device
 */
static void TestMapping()
{
   StartTest(_T("ResolveFdbVlans - mapping"));

   StructArray<VlanFdbId> mapping(0, 16);
   AddMapping(&mapping, 1, 131072);
   AddMapping(&mapping, 100, 131073);
   AddMapping(&mapping, 5, 0);
   AddMapping(&mapping, 5, 0);         // Same VLAN reported twice (different time marks)
   AddMapping(&mapping, 0, 131080);    // Not a valid VLAN ID
   AddMapping(&mapping, 70000, 131081);

   // Known VLANs must not be used when mapping is available
   VlanList vlans;
   vlans.add(new VlanInfo(7, VLAN_PRM_BPORT));

   StructArray<ForwardingDatabaseEntry> entries(0, 16);
   AddEntry(&entries, 131072, 0);
   AddEntry(&entries, 131073, 0);
   AddEntry(&entries, 0, 0);
   AddEntry(&entries, 131074, 0);   // Not in mapping
   AddEntry(&entries, 7, 0);        // Not in mapping, but ID of known VLAN
   AddEntry(&entries, 131080, 0);
   AddEntry(&entries, 131081, 0);
   AddEntry(&entries, 131072, 20);  // VLAN ID set by driver

   ResolveFdbVlans(&entries, &mapping, &vlans);

   AssertEquals(VlanAt(entries, 0), 1u);
   AssertEquals(VlanAt(entries, 1), 100u);
   AssertEquals(VlanAt(entries, 2), 5u);
   AssertEquals(VlanAt(entries, 3), 0u);
   AssertEquals(VlanAt(entries, 4), 0u);
   AssertEquals(VlanAt(entries, 5), 0u);
   AssertEquals(VlanAt(entries, 6), 0u);
   AssertEquals(VlanAt(entries, 7), 20u);

   // Filtering database ID itself is not changed
   AssertEquals(entries.get(0)->fdbId, 131072u);

   EndTest();
}

/**
 * VLAN is unknown for filtering database shared by several VLANs
 */
static void TestSharedFilteringDatabase()
{
   StartTest(_T("ResolveFdbVlans - shared filtering database"));

   StructArray<VlanFdbId> mapping(0, 16);
   AddMapping(&mapping, 10, 1);
   AddMapping(&mapping, 20, 1);
   AddMapping(&mapping, 30, 1);
   AddMapping(&mapping, 10, 1);
   AddMapping(&mapping, 40, 2);

   StructArray<ForwardingDatabaseEntry> entries(0, 16);
   AddEntry(&entries, 1, 0);
   AddEntry(&entries, 2, 0);

   ResolveFdbVlans(&entries, &mapping, nullptr);

   AssertEquals(VlanAt(entries, 0), 0u);
   AssertEquals(VlanAt(entries, 1), 40u);

   EndTest();
}

/**
 * Without mapping filtering database ID is taken as VLAN ID only for known VLANs
 */
static void TestKnownVlans()
{
   StartTest(_T("ResolveFdbVlans - no mapping"));

   VlanList vlans;
   vlans.add(new VlanInfo(1, VLAN_PRM_BPORT));
   vlans.add(new VlanInfo(100, VLAN_PRM_BPORT));
   vlans.add(new VlanInfo(131072, VLAN_PRM_BPORT));   // Does not fit into VLAN ID

   StructArray<VlanFdbId> emptyMapping(0, 16);

   StructArray<ForwardingDatabaseEntry> entries(0, 16);
   AddEntry(&entries, 1, 0);
   AddEntry(&entries, 100, 0);
   AddEntry(&entries, 7, 0);        // Not a known VLAN
   AddEntry(&entries, 131072, 0);
   AddEntry(&entries, 0, 0);
   AddEntry(&entries, 7, 1);        // VLAN ID set by driver

   ResolveFdbVlans(&entries, &emptyMapping, &vlans);

   AssertEquals(VlanAt(entries, 0), 1u);
   AssertEquals(VlanAt(entries, 1), 100u);
   AssertEquals(VlanAt(entries, 2), 0u);
   AssertEquals(VlanAt(entries, 3), 0u);
   AssertEquals(VlanAt(entries, 4), 0u);
   AssertEquals(VlanAt(entries, 5), 1u);

   // Mapping that could not be read is handled as empty one
   StructArray<ForwardingDatabaseEntry> entries2(0, 16);
   AddEntry(&entries2, 100, 0);
   AddEntry(&entries2, 7, 0);
   ResolveFdbVlans(&entries2, nullptr, &vlans);
   AssertEquals(VlanAt(entries2, 0), 100u);
   AssertEquals(VlanAt(entries2, 1), 0u);

   // Nothing is known without VLAN list
   StructArray<ForwardingDatabaseEntry> entries3(0, 16);
   AddEntry(&entries3, 1, 0);
   AddEntry(&entries3, 131072, 0);
   ResolveFdbVlans(&entries3, nullptr, nullptr);
   AssertEquals(VlanAt(entries3, 0), 0u);
   AssertEquals(VlanAt(entries3, 1), 0u);

   EndTest();
}

/**
 * Tests for VLAN ID resolution in switch forwarding database
 */
void TestForwardingDatabaseVlans()
{
   TestMapping();
   TestSharedFilteringDatabase();
   TestKnownVlans();
}
