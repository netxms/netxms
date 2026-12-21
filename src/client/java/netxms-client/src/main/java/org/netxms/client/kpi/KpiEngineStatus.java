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
import java.util.List;

/**
 * State of KPI engine for a facility
 */
public class KpiEngineStatus
{
   private long facilityId;
   private boolean enabled;
   private String providerId;
   private String methodVersion;
   private String skipReason;
   private boolean inDesign;
   private LocalDate clipDay;
   private LocalDate firstDay;
   private LocalDate lastComputedDay;
   private LocalDate lastSettledDay;
   private int provisionalDays;
   private List<KpiSnapshotStatus> snapshots;

   /**
    * @return facility ID
    */
   public long getFacilityId()
   {
      return facilityId;
   }

   /**
    * @return true if computation provider is selected
    */
   public boolean isEnabled()
   {
      return enabled;
   }

   /**
    * @return ID of selected computation provider or null
    */
   public String getProviderId()
   {
      return providerId;
   }

   /**
    * @return method version of selected provider or null if provider is not registered
    */
   public String getMethodVersion()
   {
      return methodVersion;
   }

   /**
    * @return reason for facility not being processed by the engine or null
    */
   public String getSkipReason()
   {
      return skipReason;
   }

   /**
    * @return true if facility is in design
    */
   public boolean isInDesign()
   {
      return inDesign;
   }

   /**
    * @return first day of operation of the facility or null
    */
   public LocalDate getClipDay()
   {
      return clipDay;
   }

   /**
    * @return first day with daily records or null
    */
   public LocalDate getFirstDay()
   {
      return firstDay;
   }

   /**
    * @return last day with daily records or null
    */
   public LocalDate getLastComputedDay()
   {
      return lastComputedDay;
   }

   /**
    * @return last settled day or null
    */
   public LocalDate getLastSettledDay()
   {
      return lastSettledDay;
   }

   /**
    * @return number of provisional days
    */
   public int getProvisionalDays()
   {
      return provisionalDays;
   }

   /**
    * @return state of annual snapshot of each reporting year from the year of the first record to the current one
    */
   public List<KpiSnapshotStatus> getSnapshots()
   {
      return snapshots;
   }
}
