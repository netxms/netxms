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
 * Annual snapshots of a facility
 */
public class KpiSnapshots
{
   private long facilityId;
   private List<KpiSnapshotInfo> snapshots;
   private List<KpiSnapshotStatus> years;

   /**
    * @return facility ID
    */
   public long getFacilityId()
   {
      return facilityId;
   }

   /**
    * @return headers of all snapshots (every version) ordered by reporting year and version
    */
   public List<KpiSnapshotInfo> getSnapshots()
   {
      return snapshots;
   }

   /**
    * @return state of annual snapshot of each reporting year from the year of the first daily record to the current one
    */
   public List<KpiSnapshotStatus> getYears()
   {
      return years;
   }
}
