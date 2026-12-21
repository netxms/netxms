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
 * Facility declaration record (value of a key effective from a facility-local day)
 */
public class KpiDeclaration
{
   private String key;
   private LocalDate effectiveFrom;
   private String value;
   private Date createdAt;
   private int createdBy;
   private boolean frozen;

   /**
    * @return declaration key
    */
   public String getKey()
   {
      return key;
   }

   /**
    * @return first day the value is in effect
    */
   public LocalDate getEffectiveFrom()
   {
      return effectiveFrom;
   }

   /**
    * @return declared value
    */
   public String getValue()
   {
      return value;
   }

   /**
    * @return time of declaration
    */
   public Date getCreatedAt()
   {
      return createdAt;
   }

   /**
    * @return ID of user who made the declaration
    */
   public int getCreatedBy()
   {
      return createdBy;
   }

   /**
    * @return true if record is in effect in a reporting year that has an annual snapshot (record cannot be replaced)
    */
   public boolean isFrozen()
   {
      return frozen;
   }
}
