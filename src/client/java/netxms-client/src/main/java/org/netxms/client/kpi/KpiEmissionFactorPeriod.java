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

import java.time.LocalDate;

/**
 * Emission factor applied to days of a window (declaration in force on those days)
 */
public class KpiEmissionFactorPeriod
{
   private LocalDate dayFrom;
   private LocalDate dayTo;
   private Double factor;

   /**
    * @return first day of the window the factor is applied to
    */
   public LocalDate getDayFrom()
   {
      return dayFrom;
   }

   /**
    * @return last day of the window the factor is applied to
    */
   public LocalDate getDayTo()
   {
      return dayTo;
   }

   /**
    * @return emission factor in gCO2eq/kWh
    */
   public Double getFactor()
   {
      return factor;
   }
}
