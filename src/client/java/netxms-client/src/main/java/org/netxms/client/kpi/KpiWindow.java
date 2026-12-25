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
import java.util.Map;

/**
 * KPI of a facility derived for a window of facility-local days
 */
public class KpiWindow
{
   private long facilityId;
   private LocalDate clipDay;
   private LocalDate dayFrom;
   private LocalDate dayTo;
   private String setId;
   private String setVersion;
   private Map<String, KpiComponentTotal> components;
   private Map<String, KpiValue> quantities;
   private Map<String, KpiValue> kpis;
   private KpiEitBasis eitBasis;
   private boolean nonConformantBasis;
   private boolean negativeOnSiteRenewable;
   private boolean classApplicable;
   private KpiRatingClass pueClass;
   private KpiRatingClass wueClass;
   private List<KpiLedgerContribution> ledger;
   private List<Long> ledgerEntryIds;
   private KpiCarbon carbon;

   /**
    * @return facility ID
    */
   public long getFacilityId()
   {
      return facilityId;
   }

   /**
    * @return first day of operation of the facility or null
    */
   public LocalDate getClipDay()
   {
      return clipDay;
   }

   /**
    * @return first day of the window (after clipping to entry into operation)
    */
   public LocalDate getDayFrom()
   {
      return dayFrom;
   }

   /**
    * @return last day of the window
    */
   public LocalDate getDayTo()
   {
      return dayTo;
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
    * @return totals by energy component name
    */
   public Map<String, KpiComponentTotal> getComponents()
   {
      return components;
   }

   /**
    * @return regulatory quantities by name
    */
   public Map<String, KpiValue> getQuantities()
   {
      return quantities;
   }

   /**
    * @return KPIs by name (PUE, WUE, ERF, REF, LEEF)
    */
   public Map<String, KpiValue> getKpis()
   {
      return kpis;
   }

   /**
    * @return IT energy measurement basis
    */
   public KpiEitBasis getEitBasis()
   {
      return eitBasis;
   }

   /**
    * @return true if lowest IT energy basis is below minimum of the definition set
    */
   public boolean isNonConformantBasis()
   {
      return nonConformantBasis;
   }

   /**
    * @return true if on-site adjustments deduct more than on-site renewable generation of the window
    */
   public boolean isNegativeOnSiteRenewable()
   {
      return negativeOnSiteRenewable;
   }

   /**
    * @return true if window is one for which rating class is given
    */
   public boolean isClassApplicable()
   {
      return classApplicable;
   }

   /**
    * @return PUE rating class or null
    */
   public KpiRatingClass getPueClass()
   {
      return pueClass;
   }

   /**
    * @return WUE rating class or null
    */
   public KpiRatingClass getWueClass()
   {
      return wueClass;
   }

   /**
    * @return contributions of energy attribute ledger entries
    */
   public List<KpiLedgerContribution> getLedger()
   {
      return ledger;
   }

   /**
    * @return IDs of ledger entries with volume in the window
    */
   public List<Long> getLedgerEntryIds()
   {
      return ledgerEntryIds;
   }

   /**
    * @return carbon emissions and carbon usage effectiveness or null (annual snapshot frozen by server that did not derive them)
    */
   public KpiCarbon getCarbon()
   {
      return carbon;
   }
}
