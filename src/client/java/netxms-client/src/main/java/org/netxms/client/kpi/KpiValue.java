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

/**
 * Regulatory quantity or KPI derived for a window
 */
public class KpiValue
{
   private Double value;
   private String undefined;
   private Double lower;
   private Double upper;

   /**
    * @return value or null if undefined
    */
   public Double getValue()
   {
      return value;
   }

   /**
    * @return reason for being undefined (MISSING_INPUT, ZERO_DENOMINATOR, NOT_IN_SET, FACTOR_NOT_DECLARED) or null
    */
   public String getUndefined()
   {
      return undefined;
   }

   /**
    * @return lower bound or null
    */
   public Double getLower()
   {
      return lower;
   }

   /**
    * @return upper bound or null
    */
   public Double getUpper()
   {
      return upper;
   }

   /**
    * @return true if value is defined
    */
   public boolean isDefined()
   {
      return undefined == null;
   }
}
