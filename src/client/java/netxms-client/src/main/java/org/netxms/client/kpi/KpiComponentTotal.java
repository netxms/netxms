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
 * Total of energy component over a window
 */
public class KpiComponentTotal
{
   private Double value;
   private String quality;
   private Double lower;
   private Double upper;
   private Double completeness;
   private int daysTotal;
   private int daysMissing;

   /**
    * @return sum over days with a value or null if no day has a value
    */
   public Double getValue()
   {
      return value;
   }

   /**
    * @return worst quality among days with a value
    */
   public String getQuality()
   {
      return quality;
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
    * @return mean completeness over all days of the window
    */
   public Double getCompleteness()
   {
      return completeness;
   }

   /**
    * @return number of days in the window
    */
   public int getDaysTotal()
   {
      return daysTotal;
   }

   /**
    * @return number of days without value
    */
   public int getDaysMissing()
   {
      return daysMissing;
   }
}
