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
import java.util.List;
import java.util.Map;

/**
 * Daily component records of a facility for one facility-local day
 */
public class KpiDailyRecord
{
   private LocalDate day;
   private String state;
   private String inputDigest;
   private Date computedAt;
   private Map<String, KpiComponentValue> components;
   private List<KpiDiagnostic> diagnostics;

   /**
    * @return facility-local day
    */
   public LocalDate getDay()
   {
      return day;
   }

   /**
    * @return state of the day (PROVISIONAL or SETTLED)
    */
   public String getState()
   {
      return state;
   }

   /**
    * @return digest of computation input
    */
   public String getInputDigest()
   {
      return inputDigest;
   }

   /**
    * @return time of computation
    */
   public Date getComputedAt()
   {
      return computedAt;
   }

   /**
    * @return values by energy component name
    */
   public Map<String, KpiComponentValue> getComponents()
   {
      return components;
   }

   /**
    * @return diagnostics of the day or null if not requested
    */
   public List<KpiDiagnostic> getDiagnostics()
   {
      return diagnostics;
   }
}
