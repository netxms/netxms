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
 * Daily value of energy component
 */
public class KpiComponentValue
{
   private Double value;
   private String quality;
   private Double lower;
   private Double upper;
   private Double completeness;
   private long methodId;
   private KpiEitBasis basis;

   /**
    * @return value in canonical unit or null if missing
    */
   public Double getValue()
   {
      return value;
   }

   /**
    * @return quality (MEASURED, PROXY, ESTIMATED, INTERPOLATED, MISSING)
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
    * @return completeness (0..1)
    */
   public Double getCompleteness()
   {
      return completeness;
   }

   /**
    * @return method registry ID
    */
   public long getMethodId()
   {
      return methodId;
   }

   /**
    * @return measurement basis (IT energy only) or null
    */
   public KpiEitBasis getBasis()
   {
      return basis;
   }
}
