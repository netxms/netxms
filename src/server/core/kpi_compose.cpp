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
** File: kpi_compose.cpp
**
**/

#include "nxcore.h"
#include <cmath>

/**
 * Create undefined value
 */
static KpiValue UndefinedValue(Undefined reason)
{
   KpiValue v;
   v.undefined = reason;
   v.value = NAN;
   v.bounded = false;
   v.lower = 0;
   v.upper = 0;
   return v;
}

/**
 * Create exact value (interval of zero width)
 */
static KpiValue ExactValue(double value)
{
   KpiValue v;
   v.undefined = Undefined::NONE;
   v.value = value;
   v.bounded = true;
   v.lower = value;
   v.upper = value;
   return v;
}

/**
 * Create value from component total. Total with a day without value is a missing input.
 */
static KpiValue FromTotal(const ComponentTotal& total)
{
   if ((total.daysMissing > 0) || (total.quality == SampleQuality::MISSING))
      return UndefinedValue(Undefined::MISSING_INPUT);

   KpiValue v;
   v.undefined = Undefined::NONE;
   v.value = total.value;
   v.bounded = total.bounded;
   v.lower = total.bounded ? total.lower : 0;
   v.upper = total.bounded ? total.upper : 0;
   return v;
}

/**
 * Interval sum. Result has bounds only if both operands have them.
 */
static KpiValue Add(const KpiValue& a, const KpiValue& b)
{
   if (a.undefined != Undefined::NONE)
      return UndefinedValue(a.undefined);
   if (b.undefined != Undefined::NONE)
      return UndefinedValue(b.undefined);

   KpiValue v;
   v.undefined = Undefined::NONE;
   v.value = a.value + b.value;
   v.bounded = a.bounded && b.bounded;
   v.lower = v.bounded ? a.lower + b.lower : 0;
   v.upper = v.bounded ? a.upper + b.upper : 0;
   return v;
}

/**
 * Interval difference: [l1 - u2, u1 - l2]
 */
static KpiValue Subtract(const KpiValue& a, const KpiValue& b)
{
   if (a.undefined != Undefined::NONE)
      return UndefinedValue(a.undefined);
   if (b.undefined != Undefined::NONE)
      return UndefinedValue(b.undefined);

   KpiValue v;
   v.undefined = Undefined::NONE;
   v.value = a.value - b.value;
   v.bounded = a.bounded && b.bounded;
   v.lower = v.bounded ? a.lower - b.upper : 0;
   v.upper = v.bounded ? a.upper - b.lower : 0;
   return v;
}

/**
 * Interval quotient multiplied by given scale (which must be positive). Quotient is undefined if denominator is zero
 * or its interval contains zero.
 */
static KpiValue Divide(const KpiValue& a, const KpiValue& b, double scale)
{
   if (a.undefined != Undefined::NONE)
      return UndefinedValue(a.undefined);
   if (b.undefined != Undefined::NONE)
      return UndefinedValue(b.undefined);
   if ((b.value == 0) || (b.bounded && (b.lower <= 0) && (b.upper >= 0)))
      return UndefinedValue(Undefined::ZERO_DENOMINATOR);

   KpiValue v;
   v.undefined = Undefined::NONE;
   v.value = a.value / b.value * scale;
   v.bounded = a.bounded && b.bounded;
   if (v.bounded)
   {
      double q[4] = { a.lower / b.lower, a.lower / b.upper, a.upper / b.lower, a.upper / b.upper };
      v.lower = q[0];
      v.upper = q[0];
      for(int i = 1; i < 4; i++)
      {
         if (q[i] < v.lower)
            v.lower = q[i];
         if (q[i] > v.upper)
            v.upper = q[i];
      }
      v.lower *= scale;
      v.upper *= scale;
   }
   else
   {
      v.lower = 0;
      v.upper = 0;
   }
   return v;
}

/**
 * Limit value and its bounds to given maximum
 */
static KpiValue Cap(KpiValue v, double limit)
{
   if (v.undefined == Undefined::NONE)
   {
      if (v.value > limit)
         v.value = limit;
      if (v.bounded)
      {
         if (v.lower > limit)
            v.lower = limit;
         if (v.upper > limit)
            v.upper = limit;
      }
   }
   return v;
}

/**
 * Composition of regulatory quantities and KPI according to Delegated Regulation (EU) 2024/1364:
 *
 *    EDC = EDC_GROSS - HU
 *    ERES_OS = RES_OS + on-site adjustments from ledger
 *    ERES_TOT = ERES_OS + ERES_PPA + ERES_GOO
 *    ELE_TOT = ERES_TOT + ENUC_OS + ENUC_PPA + ENUC_GOO
 *    PUE = EDC / EIT
 *    WUE = WIN_FRE / EIT * unit scale
 *    ERF = REUSE / EDC
 *    REF = min(ERES_TOT / EDC, 1)
 *    LEEF = ELE_TOT / EDC
 *
 * Volumes from ledger are exact; bounds of component totals are propagated by interval arithmetic.
 */
void ComposeEed2026(const DefinitionSetParameters& parameters, const ComponentTotal *raw, const LedgerTotals& ledger, KpiWindow *out)
{
   KpiValue *q = out->quantities;
   #define Q(n) q[static_cast<int>(RegQuantity::n)]
   #define RAW(n) FromTotal(raw[static_cast<int>(EnergyComponent::n)])

   Q(EDC) = Subtract(RAW(EDC_GROSS), RAW(HU));
   Q(EIT) = RAW(EIT);
   Q(WIN) = RAW(WIN);
   Q(WIN_FRE) = RAW(WIN_FRE);
   Q(REUSE) = RAW(REUSE);

   Q(ERES_OS) = Add(RAW(RES_OS), ExactValue(ledger.osAdjRes));
   Q(ERES_PPA) = ExactValue(ledger.eresPpa);
   Q(ERES_GOO) = ExactValue(ledger.eresGoo);
   Q(ERES_TOT) = Add(Add(Q(ERES_OS), Q(ERES_PPA)), Q(ERES_GOO));
   Q(ENUC_OS) = ExactValue(ledger.osAdjNuc);
   Q(ENUC_PPA) = ExactValue(ledger.enucPpa);
   Q(ENUC_GOO) = ExactValue(ledger.enucGoo);
   Q(ELE_TOT) = Add(Add(Add(Q(ERES_TOT), Q(ENUC_OS)), Q(ENUC_PPA)), Q(ENUC_GOO));
   Q(ERES_PPA_NC) = ExactValue(ledger.eresPpaNc);
   Q(ERES_GOO_NC) = ExactValue(ledger.eresGooNc);
   Q(ENUC_PPA_NC) = ExactValue(ledger.enucPpaNc);
   Q(ENUC_GOO_NC) = ExactValue(ledger.enucGooNc);

   KpiValue *k = out->kpis;
   k[static_cast<int>(KpiId::PUE)] = Divide(Q(EDC), Q(EIT), 1);
   k[static_cast<int>(KpiId::WUE)] = Divide(Q(WIN_FRE), Q(EIT), parameters.wueUnitScale);
   k[static_cast<int>(KpiId::ERF)] = Divide(Q(REUSE), Q(EDC), 1);
   k[static_cast<int>(KpiId::REF)] = Cap(Divide(Q(ERES_TOT), Q(EDC), 1), 1);
   KpiValue leef = Divide(Q(ELE_TOT), Q(EDC), 1);
   k[static_cast<int>(KpiId::LEEF)] = parameters.capLeef ? Cap(leef, 1) : leef;

   #undef Q
   #undef RAW
}
