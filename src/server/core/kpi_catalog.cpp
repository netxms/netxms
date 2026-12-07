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
** File: kpi_catalog.cpp
**
**/

#include "nxcore.h"

#define FACILITY     SLOT_BIND_FACILITY
#define DOMAIN       SLOT_BIND_POWERDOMAIN
#define ZONE         SLOT_BIND_COOLINGZONE
#define RACK         SLOT_BIND_RACK

#define DT(t)        (1 << POWER_DOMAIN_##t)
#define SK(k)        (1 << POWER_SOURCE_##k)
#define COMPONENT(c) static_cast<int16_t>(EnergyComponent::c)

#define ENERGY       QuantityKind::ENERGY, L"kWh"
#define POWER        QuantityKind::POWER, L"kW"
#define VOLUME       QuantityKind::VOLUME, L"m3"
#define FLOW         QuantityKind::FLOW, L"m3/h"
#define TEMPERATURE  QuantityKind::TEMPERATURE, L"\x00B0" L"C"
#define HUMIDITY     QuantityKind::HUMIDITY, L"%"

#define SUMMING      SlotCardinality::SUMMING
#define FIRST_CLASS  SlotTier::FIRST_CLASS
#define DEFERRED(tag, quantity)  { tag, quantity, 0, 0, 0, 0, SUMMING, nullptr, SlotTier::DEFERRED, -1 }

/**
 * Slot catalog. Tags are part of the regulatory vocabulary and of collected data: a tag is never renamed or reused,
 * a slot that goes out of use becomes RETIRED.
 */
static const SlotDefinition s_catalog[] =
{
   // tag, kind and canonical unit, bindable at, domain types, source kinds, qualifier required at, cardinality, subset of, tier, component
   { L"eed.edc", ENERGY, FACILITY | DOMAIN, DT(GRID_ENTRY), 0, 0, SUMMING, nullptr, FIRST_CLASS, COMPONENT(EDC_GROSS) },
   { L"eed.edc_bg", ENERGY, DOMAIN, DT(GENERATOR), SK(NON_LOW_EMISSION), 0, SUMMING, L"eed.edc", FIRST_CLASS, COMPONENT(EDC_BG) },
   { L"eed.res_os", ENERGY, FACILITY | DOMAIN, DT(GENERATOR), SK(RENEWABLE), 0, SUMMING, L"eed.edc", FIRST_CLASS, COMPONENT(RES_OS) },
   { L"eed.eit", ENERGY, FACILITY | DOMAIN | RACK, 0, 0, RACK, SUMMING, nullptr, FIRST_CLASS, COMPONENT(EIT) },
   { L"eed.win", VOLUME, FACILITY, 0, 0, 0, SUMMING, nullptr, FIRST_CLASS, COMPONENT(WIN) },
   { L"eed.win_fre", VOLUME, FACILITY, 0, 0, 0, SUMMING, L"eed.win", FIRST_CLASS, COMPONENT(WIN_FRE) },
   { L"eed.reuse", ENERGY, FACILITY | ZONE, 0, 0, 0, SUMMING, nullptr, FIRST_CLASS, COMPONENT(REUSE) },
   { L"eed.reuse_upgrade", ENERGY, FACILITY | ZONE, 0, 0, 0, SUMMING, nullptr, FIRST_CLASS, COMPONENT(HU) },
   { L"power.feed", POWER, DOMAIN | RACK, 0, 0, RACK, SUMMING, nullptr, FIRST_CLASS, -1 },
   { L"cooling.energy", ENERGY, FACILITY | ZONE, 0, 0, 0, SUMMING, nullptr, FIRST_CLASS, -1 },

   DEFERRED(L"eed.nuc_os", ENERGY),
   DEFERRED(L"power.in", POWER),
   DEFERRED(L"power.out", POWER),
   DEFERRED(L"power.gen", POWER),
   DEFERRED(L"cooling.power", POWER),
   DEFERRED(L"cooling.load", POWER),
   DEFERRED(L"cooling.temp.supply", TEMPERATURE),
   DEFERRED(L"cooling.temp.return", TEMPERATURE),
   DEFERRED(L"cooling.flow", FLOW),
   DEFERRED(L"env.temp.outdoor", TEMPERATURE),
   DEFERRED(L"env.temp.ambient", TEMPERATURE),
   DEFERRED(L"env.temp.supply", TEMPERATURE),
   DEFERRED(L"env.temp.return", TEMPERATURE),
   DEFERRED(L"env.temp.inlet", TEMPERATURE),
   DEFERRED(L"env.temp.outlet", TEMPERATURE),
   DEFERRED(L"env.humidity.outdoor", HUMIDITY),
   DEFERRED(L"env.humidity.ambient", HUMIDITY),
   DEFERRED(L"water.flow", FLOW),
   DEFERRED(L"heat.export", POWER),

   { L"eed.ren", ENERGY, 0, 0, 0, 0, SUMMING, nullptr, SlotTier::RETIRED, -1 }
};

/**
 * Get slot catalog
 */
const SlotDefinition *GetSlotCatalog(size_t *count)
{
   *count = sizeof(s_catalog) / sizeof(SlotDefinition);
   return s_catalog;
}

/**
 * Find slot definition by system tag (without qualifier). Returns nullptr if tag is not a catalog tag.
 */
const SlotDefinition *FindSlotDefinition(const wchar_t *tag)
{
   for(size_t i = 0; i < sizeof(s_catalog) / sizeof(SlotDefinition); i++)
      if (!wcscmp(s_catalog[i].tag, tag))
         return &s_catalog[i];
   return nullptr;
}
