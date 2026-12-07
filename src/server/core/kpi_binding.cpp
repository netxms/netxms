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
** File: kpi_binding.cpp
**
**/

#include "nxcore.h"

/**
 * Binding reason names (index = BindingReason value)
 */
static const char *s_reasonNames[] =
{
   "NONE", "COMPUTED_ORIGIN", "NO_UNIT", "APPARENT_POWER", "REACTIVE_POWER", "NOT_A_FLOW_QUANTITY",
   "UNKNOWN_UNIT", "UNIT_SLOT_MISMATCH", "RATE_WITH_DELTA", "AVERAGE_DELTA_ON_QUANTITY"
};

/**
 * Get symbolic name of binding reason
 */
const char *BindingReasonName(BindingReason reason)
{
   size_t index = static_cast<size_t>(reason);
   return (index < sizeof(s_reasonNames) / sizeof(s_reasonNames[0])) ? s_reasonNames[index] : "UNKNOWN";
}

/**
 * Unit accepted for bound series. Factor converts stored value to canonical unit of the quantity (kWh, kW, m3, m3/h).
 */
struct AcceptedUnit
{
   const wchar_t *name;
   QuantityKind quantity;
   double factor;
};

static const AcceptedUnit s_acceptedUnits[] =
{
   { L"Wh", QuantityKind::ENERGY, 0.001 },
   { L"kWh", QuantityKind::ENERGY, 1 },
   { L"MWh", QuantityKind::ENERGY, 1000 },
   { L"GWh", QuantityKind::ENERGY, 1000000 },
   { L"W", QuantityKind::POWER, 0.001 },
   { L"kW", QuantityKind::POWER, 1 },
   { L"MW", QuantityKind::POWER, 1000 },
   { L"m3", QuantityKind::VOLUME, 1 },
   { L"m\x00B3", QuantityKind::VOLUME, 1 },
   { L"L", QuantityKind::VOLUME, 0.001 },
   { L"l", QuantityKind::VOLUME, 0.001 },
   { L"m3/h", QuantityKind::FLOW, 1 },
   { L"m\x00B3/h", QuantityKind::FLOW, 1 },
   { L"L/h", QuantityKind::FLOW, 0.001 },
   { L"l/h", QuantityKind::FLOW, 0.001 },
   { L"L/min", QuantityKind::FLOW, 0.06 },
   { L"l/min", QuantityKind::FLOW, 0.06 },
   { L"L/s", QuantityKind::FLOW, 3.6 },
   { L"l/s", QuantityKind::FLOW, 3.6 }
};

/**
 * Unit that is recognized and never accepted
 */
struct RejectedUnit
{
   const wchar_t *name;
   BindingReason reason;
};

static const RejectedUnit s_rejectedUnits[] =
{
   { L"VA", BindingReason::APPARENT_POWER },
   { L"kVA", BindingReason::APPARENT_POWER },
   { L"MVA", BindingReason::APPARENT_POWER },
   { L"var", BindingReason::REACTIVE_POWER },
   { L"kvar", BindingReason::REACTIVE_POWER },
   { L"A", BindingReason::NOT_A_FLOW_QUANTITY },
   { L"%", BindingReason::NOT_A_FLOW_QUANTITY }
};

/**
 * Compare unit name of given length with name from unit table (exact, case-sensitive)
 */
static inline bool MatchUnitName(const wchar_t *unit, size_t length, const wchar_t *name)
{
   return (wcslen(name) == length) && !wcsncmp(unit, name, length);
}

/**
 * Classify series bound to given slot by unit name (as configured on the DCI, multiplier setting is not considered),
 * delta calculation method (DCM_*) and origin (DS_*). Returns BindingReason::NONE and fills series kind and
 * unit factor if series is usable, otherwise first matching reason for rejection.
 */
BindingReason ClassifySeries(const SlotDefinition& slot, const wchar_t *unit, int deltaCalculation, int origin, SeriesKind *kind, double *unitFactor)
{
   if (origin == DS_COMPUTED)
      return BindingReason::COMPUTED_ORIGIN;

   if (unit == nullptr)
      return BindingReason::NO_UNIT;
   while(iswspace(*unit))
      unit++;
   size_t length = wcslen(unit);
   while((length > 0) && iswspace(unit[length - 1]))
      length--;
   if (length == 0)
      return BindingReason::NO_UNIT;

   for(size_t i = 0; i < sizeof(s_rejectedUnits) / sizeof(RejectedUnit); i++)
      if (MatchUnitName(unit, length, s_rejectedUnits[i].name))
         return s_rejectedUnits[i].reason;

   const AcceptedUnit *accepted = nullptr;
   for(size_t i = 0; i < sizeof(s_acceptedUnits) / sizeof(AcceptedUnit); i++)
   {
      if (MatchUnitName(unit, length, s_acceptedUnits[i].name))
      {
         accepted = &s_acceptedUnits[i];
         break;
      }
   }
   if (accepted == nullptr)
      return BindingReason::UNKNOWN_UNIT;

   // Slot takes its own quantity; energy and volume slots also take the corresponding rate, integrated over time
   bool rate = (accepted->quantity == QuantityKind::POWER) || (accepted->quantity == QuantityKind::FLOW);
   if ((accepted->quantity != slot.kind) &&
       !((slot.kind == QuantityKind::ENERGY) && (accepted->quantity == QuantityKind::POWER)) &&
       !((slot.kind == QuantityKind::VOLUME) && (accepted->quantity == QuantityKind::FLOW)))
      return BindingReason::UNIT_SLOT_MISMATCH;

   if (rate)
   {
      if (deltaCalculation != DCM_ORIGINAL_VALUE)
         return BindingReason::RATE_WITH_DELTA;
      *kind = SeriesKind::RATE;
   }
   else if (deltaCalculation == DCM_ORIGINAL_VALUE)
   {
      *kind = SeriesKind::COUNTER;
   }
   else if (deltaCalculation == DCM_SIMPLE)
   {
      *kind = SeriesKind::INTERVAL;
   }
   else
   {
      return BindingReason::AVERAGE_DELTA_ON_QUANTITY;
   }
   *unitFactor = accepted->factor;
   return BindingReason::NONE;
}
