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
** File: kpi_catalog.cpp
**
** Unit tests for KPI slot catalog: internal consistency and binding rules of first-class slots.
**
**/

#include <nms_common.h>
#include <nms_util.h>
#include <nxcpapi.h>
#include <nms_core.h>
#include <testtools.h>

/**
 * Test slot catalog
 */
void TestSlotCatalog()
{
   StartTest(_T("KPI slot catalog consistency"));

   size_t count;
   const SlotDefinition *catalog = GetSlotCatalog(&count);
   AssertTrue(count > 0);

   bool componentSeen[ENERGY_COMPONENT_COUNT];
   memset(componentSeen, 0, sizeof(componentSeen));
   for(size_t i = 0; i < count; i++)
   {
      const SlotDefinition *slot = &catalog[i];
      AssertTrue(wcslen(slot->tag) < MAX_DCI_TAG_LENGTH - 16);   // room for "/" and feed qualifier
      AssertTrue(wcschr(slot->tag, L'/') == nullptr);
      AssertTrue(FindSlotDefinition(slot->tag) == slot);   // tags are unique
      AssertTrue((slot->qualifierRequiredAt & ~slot->bindableClasses) == 0);
      AssertTrue((slot->domainTypeMask == 0) || ((slot->bindableClasses & SLOT_BIND_POWERDOMAIN) != 0));
      AssertTrue((slot->sourceKindMask == 0) || (slot->domainTypeMask == (1 << POWER_DOMAIN_GENERATOR)));

      if (slot->tier == SlotTier::FIRST_CLASS)
      {
         AssertTrue(slot->bindableClasses != 0);
      }
      else if (slot->tier == SlotTier::CONTEXT)
      {
         AssertTrue(slot->bindableClasses != 0);
         AssertEquals(static_cast<int>(slot->component), -1);
         AssertTrue(slot->parentTag == nullptr);
      }
      else
      {
         AssertEquals(slot->bindableClasses, static_cast<uint32_t>(0));
         AssertEquals(static_cast<int>(slot->component), -1);
      }

      if (slot->parentTag != nullptr)
      {
         const SlotDefinition *parent = FindSlotDefinition(slot->parentTag);
         AssertNotNull(parent);
         AssertTrue(parent != slot);
         AssertTrue(parent->parentTag == nullptr);
         AssertTrue(parent->kind == slot->kind);
         AssertTrue(parent->tier == SlotTier::FIRST_CLASS);
      }

      if (slot->component != -1)
      {
         AssertTrue((slot->component >= 0) && (slot->component < ENERGY_COMPONENT_COUNT));
         AssertFalse(componentSeen[slot->component]);
         componentSeen[slot->component] = true;
      }
   }
   for(int i = 0; i < ENERGY_COMPONENT_COUNT; i++)
      AssertTrue(componentSeen[i]);

   EndTest();

   StartTest(_T("KPI slot catalog lookup"));

   AssertNull(FindSlotDefinition(L""));
   AssertNull(FindSlotDefinition(L"eed.eit/A"));
   AssertNull(FindSlotDefinition(L"EED.EIT"));
   AssertNull(FindSlotDefinition(L"iface.speed"));

   const SlotDefinition *slot = FindSlotDefinition(L"eed.eit");
   AssertNotNull(slot);
   AssertTrue(slot->kind == QuantityKind::ENERGY);
   AssertTrue(!wcscmp(slot->canonicalUnit, L"kWh"));
   AssertEquals(slot->bindableClasses, static_cast<uint32_t>(SLOT_BIND_FACILITY | SLOT_BIND_POWERDOMAIN | SLOT_BIND_RACK));
   AssertEquals(slot->qualifierRequiredAt, static_cast<uint32_t>(SLOT_BIND_RACK));
   AssertEquals(slot->domainTypeMask, static_cast<uint32_t>(0));
   AssertEquals(static_cast<int>(slot->component), static_cast<int>(EnergyComponent::EIT));

   slot = FindSlotDefinition(L"eed.edc_bg");
   AssertNotNull(slot);
   AssertEquals(slot->bindableClasses, static_cast<uint32_t>(SLOT_BIND_POWERDOMAIN));
   AssertEquals(slot->domainTypeMask, static_cast<uint32_t>(1 << POWER_DOMAIN_GENERATOR));
   AssertEquals(slot->sourceKindMask, static_cast<uint32_t>(1 << POWER_SOURCE_NON_LOW_EMISSION));
   AssertTrue(!wcscmp(slot->parentTag, L"eed.edc"));

   slot = FindSlotDefinition(L"eed.res_os");
   AssertNotNull(slot);
   AssertEquals(slot->sourceKindMask, static_cast<uint32_t>(1 << POWER_SOURCE_RENEWABLE));

   slot = FindSlotDefinition(L"power.feed");
   AssertNotNull(slot);
   AssertTrue(slot->tier == SlotTier::CONTEXT);
   AssertTrue(slot->kind == QuantityKind::POWER);
   AssertTrue(!wcscmp(slot->canonicalUnit, L"kW"));
   AssertEquals(static_cast<int>(slot->component), -1);

   slot = FindSlotDefinition(L"eed.ren");
   AssertNotNull(slot);
   AssertTrue(slot->tier == SlotTier::RETIRED);

   slot = FindSlotDefinition(L"eed.nuc_os");
   AssertNotNull(slot);
   AssertTrue(slot->tier == SlotTier::DEFERRED);

   EndTest();
}
