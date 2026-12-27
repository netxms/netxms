/**
 * NetXMS - open source network management system
 * Copyright (C) 2003-2026 Raden Solutions
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the Free Software
 * Foundation, Inc., 675 Mass Ave, Cambridge, MA 02139, USA.
 */
package org.netxms.client.kpi;

import java.util.List;

/**
 * Carbon emissions and carbon usage effectiveness (CUE) derived for a window with emission factors declared for the
 * facility. Energy is in kWh, emissions in kgCO2eq, CUE in kgCO2eq/kWh.
 */
public class KpiCarbon
{
   private String methodId;
   private String methodVersion;
   private KpiValue cue;
   private KpiValue emissions;
   private KpiValue gridEmissions;
   private KpiValue generatorEmissions;
   private KpiValue gridEnergy;
   private KpiValue generatorEnergy;
   private List<KpiEmissionFactorPeriod> gridFactors;
   private List<KpiEmissionFactorPeriod> generatorFactors;
   private String factorBasis;
   private boolean negativeGridEnergy;

   /**
    * @return ID of carbon derivation method
    */
   public String getMethodId()
   {
      return methodId;
   }

   /**
    * @return version of carbon derivation method
    */
   public String getMethodVersion()
   {
      return methodVersion;
   }

   /**
    * @return carbon usage effectiveness
    */
   public KpiValue getCue()
   {
      return cue;
   }

   /**
    * @return total emissions for energy consumption of the data center
    */
   public KpiValue getEmissions()
   {
      return emissions;
   }

   /**
    * @return emissions for energy supplied from the grid
    */
   public KpiValue getGridEmissions()
   {
      return gridEmissions;
   }

   /**
    * @return emissions for energy from back-up generators
    */
   public KpiValue getGeneratorEmissions()
   {
      return generatorEmissions;
   }

   /**
    * @return energy supplied from the grid
    */
   public KpiValue getGridEnergy()
   {
      return gridEnergy;
   }

   /**
    * @return energy from back-up generators
    */
   public KpiValue getGeneratorEnergy()
   {
      return generatorEnergy;
   }

   /**
    * @return grid emission factors applied within the window, ordered by day
    */
   public List<KpiEmissionFactorPeriod> getGridFactors()
   {
      return gridFactors;
   }

   /**
    * @return generator emission factors applied within the window, ordered by day
    */
   public List<KpiEmissionFactorPeriod> getGeneratorFactors()
   {
      return generatorFactors;
   }

   /**
    * @return declared source and basis of emission factors or null
    */
   public String getFactorBasis()
   {
      return factorBasis;
   }

   /**
    * @return true if generation on site and heat upgrade exceed gross energy supply on at least one day of the window (grid
    *         energy of such day is taken as zero)
    */
   public boolean isNegativeGridEnergy()
   {
      return negativeGridEnergy;
   }
}
