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
 * Contribution of energy attribute ledger entry to a window, for one reporting year
 */
public class KpiLedgerContribution
{
   private KpiLedgerEntry entry;
   private int reportYear;
   private boolean qualifies;
   private String quantity;
   private boolean nc;
   private double volume;
   private String reason;
   private int reasonCode;
   private double windowVolume;

   /**
    * @return ledger entry
    */
   public KpiLedgerEntry getEntry()
   {
      return entry;
   }

   /**
    * @return reporting year
    */
   public int getReportYear()
   {
      return reportYear;
   }

   /**
    * @return true if entry qualifies in the reporting year
    */
   public boolean isQualifies()
   {
      return qualifies;
   }

   /**
    * @return regulatory quantity fed by the entry or null
    */
   public String getQuantity()
   {
      return quantity;
   }

   /**
    * @return true if entry meets the stricter requirements and also feeds the _NC quantity
    */
   public boolean isNc()
   {
      return nc;
   }

   /**
    * @return qualifying volume in the reporting year, kWh
    */
   public double getVolume()
   {
      return volume;
   }

   /**
    * @return qualification reason
    */
   public String getReason()
   {
      return reason;
   }

   /**
    * @return qualification reason code
    */
   public int getReasonCode()
   {
      return reasonCode;
   }

   /**
    * @return part of qualifying volume that falls into the window, kWh
    */
   public double getWindowVolume()
   {
      return windowVolume;
   }
}
