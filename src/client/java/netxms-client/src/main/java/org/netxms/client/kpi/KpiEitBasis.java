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
 * IT energy measurement basis (0 - other, 1 - UPS, 2 - PDU or busway, 3 - rack)
 */
public class KpiEitBasis
{
   private Integer lowest;
   private Double[] shares;

   /**
    * @return lowest basis among inputs actually used or null if IT energy is missing
    */
   public Integer getLowest()
   {
      return lowest;
   }

   /**
    * @return energy share at basis 0..3 (null elements for shares that are not a number)
    */
   public Double[] getShares()
   {
      return shares;
   }
}
