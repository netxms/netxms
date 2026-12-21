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
package org.netxms.client.datacollection;

import java.util.Date;

/**
 * Attributes (provenance) of DCI history sample that has non-default attributes
 */
public class SampleAttributes
{
   private Date timestamp;
   private String quality;
   private Double lower;
   private Double upper;
   private double completeness;
   private Long methodId;

   /**
    * @return sample timestamp
    */
   public Date getTimestamp()
   {
      return timestamp;
   }

   /**
    * @return quality (MEASURED, PROXY, ESTIMATED, INTERPOLATED, MISSING)
    */
   public String getQuality()
   {
      return quality;
   }

   /**
    * @return lower bound or null if sample is not bounded
    */
   public Double getLower()
   {
      return lower;
   }

   /**
    * @return upper bound or null if sample is not bounded
    */
   public Double getUpper()
   {
      return upper;
   }

   /**
    * @return completeness (0..1)
    */
   public double getCompleteness()
   {
      return completeness;
   }

   /**
    * @return computation method registry ID or null
    */
   public Long getMethodId()
   {
      return methodId;
   }

   /**
    * @return true if sample has bounds
    */
   public boolean isBounded()
   {
      return (lower != null) && (upper != null);
   }
}
