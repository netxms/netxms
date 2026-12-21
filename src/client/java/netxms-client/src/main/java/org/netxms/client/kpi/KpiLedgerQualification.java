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
import java.util.Map;

/**
 * Qualification of energy attribute ledger entries for a reporting year
 */
public class KpiLedgerQualification
{
   private long facilityId;
   private int year;
   private String setId;
   private String setVersion;
   private List<KpiLedgerContribution> contributions;
   private Map<String, Double> volumes;

   /**
    * @return facility ID
    */
   public long getFacilityId()
   {
      return facilityId;
   }

   /**
    * @return reporting year
    */
   public int getYear()
   {
      return year;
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
    * @return contribution of each current entry covering days of the year
    */
   public List<KpiLedgerContribution> getContributions()
   {
      return contributions;
   }

   /**
    * @return qualifying volumes in kWh by quantity (ERES_PPA, ERES_PPA_NC, ERES_GOO, ERES_GOO_NC, ENUC_PPA, ENUC_PPA_NC, ENUC_GOO, ENUC_GOO_NC, ERES_OS_ADJ, ENUC_OS_ADJ)
    */
   public Map<String, Double> getVolumes()
   {
      return volumes;
   }
}
