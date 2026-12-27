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
#include <algorithm>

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

/**
 * Number of components carbon derivation reads: EIT, EDC_GROSS, EDC_BG, RES_OS, and HU (numeric values 0 to 4)
 */
#define CARBON_COMPONENT_COUNT 5

/**
 * Components of one day as read by carbon derivation (index = EnergyComponent). Component without a value on that
 * day is a missing input.
 */
struct CarbonDay
{
   KpiValue components[CARBON_COMPONENT_COUNT];
};

/**
 * Check if energy is not zero, or can be not zero within its bounds
 */
static inline bool IsEnergyPresent(const KpiValue& energy)
{
   return (energy.value != 0) || (energy.bounded && ((energy.lower != 0) || (energy.upper != 0)));
}

/**
 * Emissions (kgCO2eq) for given energy (kWh) with given emission factor (gCO2eq/kWh). Factor is taken as exact.
 */
static KpiValue Emissions(const KpiValue& energy, double factor)
{
   KpiValue v = energy;
   v.value *= factor / 1000;
   v.lower *= factor / 1000;
   v.upper *= factor / 1000;
   return v;
}

/**
 * Emission factors declared under one key, stepped through days of a window in ascending order
 */
class EmissionFactorCursor
{
private:
   std::vector<std::pair<int32_t, double>> m_factors;   // day the declaration is effective from, factor (NaN if value cannot be read)
   size_t m_next;
   double m_current;
   std::vector<EmissionFactorPeriod> *m_periods;

public:
   EmissionFactorCursor(const std::vector<FacilityDeclaration>& declarations, const wchar_t *key, std::vector<EmissionFactorPeriod> *periods)
   {
      for(const FacilityDeclaration& d : declarations)
      {
         if (wcscmp(d.key, key))
            continue;
         double factor;
         m_factors.push_back(std::pair<int32_t, double>(d.effectiveFrom, ParseEmissionFactor(d.value, &factor) ? factor : NAN));
      }
      std::sort(m_factors.begin(), m_factors.end(),
         [] (const std::pair<int32_t, double>& a, const std::pair<int32_t, double>& b) { return a.first < b.first; });
      m_next = 0;
      m_current = NAN;
      m_periods = periods;
      m_periods->clear();
   }

   /**
    * Get factor in force on given day (NaN if there is none) and record the day in periods of applied factors
    */
   double advance(int32_t day)
   {
      bool changed = false;
      while((m_next < m_factors.size()) && (m_factors[m_next].first <= day))
      {
         m_current = m_factors[m_next++].second;
         changed = true;
      }
      if (!std::isnan(m_current))
      {
         if (changed)
         {
            EmissionFactorPeriod period;
            period.dayFrom = day;
            period.dayTo = day;
            period.factor = m_current;
            m_periods->push_back(period);
         }
         else
         {
            m_periods->back().dayTo = day;
         }
      }
      return m_current;
   }
};

/**
 * Derive carbon emissions and carbon usage effectiveness (ISO/IEC 30134-8, location-based) for window of days
 * (YYYYMMDD, inclusive) from daily records, which should be given for that window, and declarations of the facility:
 *
 *    grid energy of a day = max(EDC_GROSS - EDC_BG - RES_OS - HU, 0)
 *    emissions = sum over days of (grid energy * grid emission factor + EDC_BG * generator emission factor)
 *    CUE = emissions / EIT
 *
 * Factor applied to a day is the one declared to be in force on that day (gridEmissionFactor, generatorEmissionFactor,
 * in gCO2eq/kWh), so window with a change of factor inside is weighted by energy of each day. Energy generated on site
 * from renewable sources has no emissions. Energy for upgrade of reused heat is outside the boundary, as in total energy
 * consumption of the data centre, so with grid as the only source CUE is grid emission factor multiplied by PUE; reused
 * energy itself gives no credit. Day on which generation on site and heat upgrade exceed gross energy supply (energy
 * exported to the grid, or a metering fault) has no grid energy, so export gives no credit either. Factors are taken
 * as exact and bounds of daily records are propagated by interval
 * arithmetic with bounds of all days taken as fully correlated; grid energy is a difference of components that can
 * share meters, so its bounds are wider than the meters alone would give.
 *
 * Values are undefined for a window with a day that has no value in a component they need, and emissions also for
 * a window with a day that has energy from a source and no factor declared for it.
 */
void DeriveCarbonWindow(const std::vector<KpiDailyRecord>& records, int32_t dayFrom, int32_t dayTo,
      const std::vector<FacilityDeclaration>& declarations, CarbonWindow *out)
{
   *out = CarbonWindow();

   int32_t firstDay, lastDay;
   if (!GetKpiDayNumber(dayFrom, &firstDay) || !GetKpiDayNumber(dayTo, &lastDay) || (firstDay > lastDay))
      return;

   std::vector<CarbonDay> days(lastDay - firstDay + 1);
   for(CarbonDay& d : days)
      for(int i = 0; i < CARBON_COMPONENT_COUNT; i++)
         d.components[i] = UndefinedValue(Undefined::MISSING_INPUT);

   for(const KpiDailyRecord& r : records)
   {
      int index = static_cast<int>(r.component);
      int32_t number;
      if ((r.day < dayFrom) || (r.day > dayTo) || (index < 0) || (index >= CARBON_COMPONENT_COUNT) || (r.attributes.quality == SampleQuality::MISSING) ||
          !GetKpiDayNumber(r.day, &number))
         continue;

      KpiValue *v = &days[number - firstDay].components[index];
      v->undefined = Undefined::NONE;
      v->value = r.value;
      v->bounded = r.attributes.bounded;
      v->lower = r.attributes.bounded ? r.attributes.lower : 0;
      v->upper = r.attributes.bounded ? r.attributes.upper : 0;
   }

   EmissionFactorCursor gridFactors(declarations, L"gridEmissionFactor", &out->gridFactors);
   EmissionFactorCursor generatorFactors(declarations, L"generatorEmissionFactor", &out->generatorFactors);

   KpiValue eit = ExactValue(0);
   out->gridEnergy = ExactValue(0);
   out->generatorEnergy = ExactValue(0);
   out->gridEmissions = ExactValue(0);
   out->generatorEmissions = ExactValue(0);
   for(size_t i = 0; i < days.size(); i++)
   {
      #define DAY(n) days[i].components[static_cast<int>(EnergyComponent::n)]

      int32_t day = AddDaysToKpiDay(dayFrom, static_cast<int32_t>(i));
      double gridFactor = gridFactors.advance(day);
      double generatorFactor = generatorFactors.advance(day);

      eit = Add(eit, DAY(EIT));

      KpiValue gridEnergy = Subtract(Subtract(Subtract(DAY(EDC_GROSS), DAY(EDC_BG)), DAY(RES_OS)), DAY(HU));
      if (gridEnergy.undefined == Undefined::NONE)
      {
         // Difference of exactly equal energy can give small negative number because of rounding, so difference below 1 Wh is not reported
         if (gridEnergy.value < -0.001)
            out->negativeGridEnergy = true;
         gridEnergy.value = std::max(gridEnergy.value, 0.0);
         gridEnergy.lower = std::max(gridEnergy.lower, 0.0);
         gridEnergy.upper = std::max(gridEnergy.upper, 0.0);
      }

      // Undefined operand makes the sum undefined for the rest of the window
      out->gridEnergy = Add(out->gridEnergy, gridEnergy);
      out->generatorEnergy = Add(out->generatorEnergy, DAY(EDC_BG));

      if ((gridEnergy.undefined == Undefined::NONE) && IsEnergyPresent(gridEnergy))
      {
         if (!std::isnan(gridFactor))
            out->gridEmissions = Add(out->gridEmissions, Emissions(gridEnergy, gridFactor));
         else
            out->gridFactorMissing = true;
      }
      if ((DAY(EDC_BG).undefined == Undefined::NONE) && IsEnergyPresent(DAY(EDC_BG)))
      {
         if (!std::isnan(generatorFactor))
            out->generatorEmissions = Add(out->generatorEmissions, Emissions(DAY(EDC_BG), generatorFactor));
         else
            out->generatorFactorMissing = true;
      }

      #undef DAY
   }

   // Missing input takes precedence over missing factor
   if (out->gridEnergy.undefined != Undefined::NONE)
      out->gridEmissions = UndefinedValue(out->gridEnergy.undefined);
   else if (out->gridFactorMissing)
      out->gridEmissions = UndefinedValue(Undefined::FACTOR_NOT_DECLARED);
   if (out->generatorEnergy.undefined != Undefined::NONE)
      out->generatorEmissions = UndefinedValue(out->generatorEnergy.undefined);
   else if (out->generatorFactorMissing)
      out->generatorEmissions = UndefinedValue(Undefined::FACTOR_NOT_DECLARED);

   // Grid energy needs generator energy, so undefined generator energy is already the reason for grid emissions
   out->emissions = Add(out->gridEmissions, out->generatorEmissions);
   out->cue = (eit.undefined != Undefined::NONE) ? UndefinedValue(eit.undefined) : Divide(out->emissions, eit, 1);

   // Declarations are not required to be in any order
   int32_t basisDay = 0;
   for(const FacilityDeclaration& d : declarations)
      if (!wcscmp(d.key, L"emissionFactorBasis") && (d.effectiveFrom <= dayTo) && (d.effectiveFrom >= basisDay))
      {
         basisDay = d.effectiveFrom;
         wcslcpy(out->factorBasis, d.value, 256);
      }
}
