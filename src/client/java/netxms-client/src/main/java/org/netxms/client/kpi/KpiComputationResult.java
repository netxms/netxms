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
 * Result of compute or recompute request
 */
public class KpiComputationResult
{
   private Long taskId;
   private Integer computedDays;

   /**
    * @return ID of background task processing the days or null if days were processed synchronously
    */
   public Long getTaskId()
   {
      return taskId;
   }

   /**
    * @return number of computed days (synchronous computation of missing days only) or null
    */
   public Integer getComputedDays()
   {
      return computedDays;
   }
}
