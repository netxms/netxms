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

import java.util.Date;

/**
 * Header of annual snapshot
 */
public class KpiSnapshotInfo
{
   private long id;
   private int reportingYear;
   private int version;
   private Long supersedes;
   private String setId;
   private String setVersion;
   private Date frozenAt;
   private int frozenBy;
   private String reason;

   /**
    * @return snapshot ID
    */
   public long getId()
   {
      return id;
   }

   /**
    * @return reporting year
    */
   public int getReportingYear()
   {
      return reportingYear;
   }

   /**
    * @return version (1 for first snapshot of the year)
    */
   public int getVersion()
   {
      return version;
   }

   /**
    * @return ID of superseded version or null for version 1
    */
   public Long getSupersedes()
   {
      return supersedes;
   }

   /**
    * @return ID of regulatory definition set
    */
   public String getSetId()
   {
      return setId;
   }

   /**
    * @return version of regulatory definition set
    */
   public String getSetVersion()
   {
      return setVersion;
   }

   /**
    * @return time of freeze
    */
   public Date getFrozenAt()
   {
      return frozenAt;
   }

   /**
    * @return ID of user who froze the snapshot (0 if frozen automatically)
    */
   public int getFrozenBy()
   {
      return frozenBy;
   }

   /**
    * @return reason (mandatory for versions after the first)
    */
   public String getReason()
   {
      return reason;
   }
}
