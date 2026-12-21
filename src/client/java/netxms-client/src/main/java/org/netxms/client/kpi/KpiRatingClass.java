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
 * Indicative rating class of a KPI (A..G)
 */
public class KpiRatingClass
{
   private String value;
   private String low;
   private String high;
   private Double margin;

   /**
    * @return class of the value
    */
   public String getValue()
   {
      return value;
   }

   /**
    * @return class of the lower bound
    */
   public String getLow()
   {
      return low;
   }

   /**
    * @return class of the upper bound
    */
   public String getHigh()
   {
      return high;
   }

   /**
    * @return distance from the value to the nearest class threshold
    */
   public Double getMargin()
   {
      return margin;
   }
}
