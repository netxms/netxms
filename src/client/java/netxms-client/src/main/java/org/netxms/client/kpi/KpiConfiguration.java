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
 * KPI configuration of a facility: metering profile, declarations, proxy declarations and sets of model parameters with history
 */
public class KpiConfiguration
{
   private long facilityId;
   private List<KpiMeteringProfileRecord> profile;
   private List<KpiDeclaration> declarations;
   private List<KpiProxyDeclaration> proxies;
   private List<KpiModelParameterSet> modelParameterSets;
   private boolean inDesign;
   private LocalDate clipDay;

   /**
    * @return facility ID
    */
   public long getFacilityId()
   {
      return facilityId;
   }

   /**
    * @return stored metering profile records ordered by slot tag
    */
   public List<KpiMeteringProfileRecord> getProfile()
   {
      return profile;
   }

   /**
    * @return declaration records ordered by key and effective day
    */
   public List<KpiDeclaration> getDeclarations()
   {
      return declarations;
   }

   /**
    * @return proxy declarations with history ordered by ID
    */
   public List<KpiProxyDeclaration> getProxies()
   {
      return proxies;
   }

   /**
    * @return sets of model parameters for all computation providers with history ordered by ID
    */
   public List<KpiModelParameterSet> getModelParameterSets()
   {
      return modelParameterSets;
   }

   /**
    * @return true if facility is in design
    */
   public boolean isInDesign()
   {
      return inDesign;
   }

   /**
    * @return first day of operation or null
    */
   public LocalDate getClipDay()
   {
      return clipDay;
   }
}
