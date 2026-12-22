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
 * Energy attribute ledger entry
 */
public class KpiLedgerEntry
{
   private long id;
   private String kind;
   private String energyType;
   private double quantity;
   private LocalDate periodFrom;
   private LocalDate periodTo;
   private LocalDate assetCommissioned;
   private LocalDate productionFrom;
   private LocalDate productionTo;
   private boolean sameZone;
   private String externalRef;
   private String justification;
   private int createdBy;
   private Date createdAt;
   private Long supersededBy;

   /**
    * @return entry ID
    */
   public long getId()
   {
      return id;
   }

   /**
    * @return kind (PPA, GOO, OS_ADJ)
    */
   public String getKind()
   {
      return kind;
   }

   /**
    * @return type of energy (RENEWABLE, NUCLEAR)
    */
   public String getEnergyType()
   {
      return energyType;
   }

   /**
    * @return quantity in kWh (negative only for on-site adjustment of renewable energy)
    */
   public double getQuantity()
   {
      return quantity;
   }

   /**
    * @return first day covered
    */
   public LocalDate getPeriodFrom()
   {
      return periodFrom;
   }

   /**
    * @return last day covered
    */
   public LocalDate getPeriodTo()
   {
      return periodTo;
   }

   /**
    * @return commissioning or last substantial refurbishment day of production asset or null
    */
   public LocalDate getAssetCommissioned()
   {
      return assetCommissioned;
   }

   /**
    * @return first day of production period or null
    */
   public LocalDate getProductionFrom()
   {
      return productionFrom;
   }

   /**
    * @return last day of production period or null
    */
   public LocalDate getProductionTo()
   {
      return productionTo;
   }

   /**
    * @return true if production of guarantee of origin is located in the bidding zone or Member State of the facility
    */
   public boolean isSameZone()
   {
      return sameZone;
   }

   /**
    * @return certificate or contract number
    */
   public String getExternalRef()
   {
      return externalRef;
   }

   /**
    * @return justification
    */
   public String getJustification()
   {
      return justification;
   }

   /**
    * @return ID of user who created the entry
    */
   public int getCreatedBy()
   {
      return createdBy;
   }

   /**
    * @return creation time
    */
   public Date getCreatedAt()
   {
      return createdAt;
   }

   /**
    * @return ID of superseding entry or null if entry is current
    */
   public Long getSupersededBy()
   {
      return supersededBy;
   }

   /**
    * Default constructor for JSON deserialization
    */
   protected KpiLedgerEntry()
   {
   }

   /**
    * Create new entry for adding to ledger or superseding existing entry.
    *
    * @param kind kind (PPA, GOO, OS_ADJ)
    * @param energyType type of energy (RENEWABLE, NUCLEAR)
    * @param quantity quantity in kWh (negative only for on-site adjustment of renewable energy)
    * @param periodFrom first day covered
    * @param periodTo last day covered
    * @param assetCommissioned commissioning or last substantial refurbishment day of production asset or null
    * @param productionFrom first day of production period (guarantee of origin) or null
    * @param productionTo last day of production period (guarantee of origin) or null
    * @param sameZone true if production of guarantee of origin is located in the bidding zone or Member State of the facility
    * @param externalRef certificate or contract number
    * @param justification justification
    */
   public KpiLedgerEntry(String kind, String energyType, double quantity, LocalDate periodFrom, LocalDate periodTo, LocalDate assetCommissioned,
         LocalDate productionFrom, LocalDate productionTo, boolean sameZone, String externalRef, String justification)
   {
      this.kind = kind;
      this.energyType = energyType;
      this.quantity = quantity;
      this.periodFrom = periodFrom;
      this.periodTo = periodTo;
      this.assetCommissioned = assetCommissioned;
      this.productionFrom = productionFrom;
      this.productionTo = productionTo;
      this.sameZone = sameZone;
      this.externalRef = externalRef;
      this.justification = justification;
   }

   /**
    * @return true if entry is current (not superseded)
    */
   public boolean isCurrent()
   {
      return supersededBy == null;
   }
}
