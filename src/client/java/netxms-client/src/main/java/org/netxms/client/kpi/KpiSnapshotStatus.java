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
import java.util.Date;

/**
 * State of annual snapshot of a reporting year
 */
public class KpiSnapshotStatus
{
   private int year;
   private String status;
   private Long snapshotId;
   private Integer version;
   private Date frozenAt;
   private Boolean stale;
   private LocalDate firstUnsettledDay;

   /**
    * @return reporting year
    */
   public int getYear()
   {
      return year;
   }

   /**
    * @return state (NONE, FROZEN, BLOCKED)
    */
   public String getStatus()
   {
      return status;
   }

   /**
    * @return ID of latest snapshot version or null if year is not frozen
    */
   public Long getSnapshotId()
   {
      return snapshotId;
   }

   /**
    * @return latest snapshot version or null if year is not frozen
    */
   public Integer getVersion()
   {
      return version;
   }

   /**
    * @return time of latest snapshot version or null if year is not frozen
    */
   public Date getFrozenAt()
   {
      return frozenAt;
   }

   /**
    * @return true if records, ledger or declarations of the year changed after latest version was frozen; null if year is not frozen
    */
   public Boolean getStale()
   {
      return stale;
   }

   /**
    * @return first day without settled records (blocked year) or null
    */
   public LocalDate getFirstUnsettledDay()
   {
      return firstUnsettledDay;
   }
}
