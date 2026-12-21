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
 * Operator-declared static proxy of a slot
 */
public class KpiProxyDeclaration
{
   private long id;
   private String slot;
   private String kind;
   private double dailyQuantity;
   private LocalDate validFrom;
   private LocalDate validTo;
   private String justification;
   private int createdBy;
   private Date createdAt;
   private Long supersededBy;

   /**
    * @return declaration ID
    */
   public long getId()
   {
      return id;
   }

   /**
    * @return slot tag
    */
   public String getSlot()
   {
      return slot;
   }

   /**
    * @return kind (ADD - flow the slot should contain but no meter sees, DEDUCT - flow a meter sees but the slot must exclude)
    */
   public String getKind()
   {
      return kind;
   }

   /**
    * @return quantity in canonical unit of the slot per 24 hours
    */
   public double getDailyQuantity()
   {
      return dailyQuantity;
   }

   /**
    * @return first day in force
    */
   public LocalDate getValidFrom()
   {
      return validFrom;
   }

   /**
    * @return last day in force or null if open
    */
   public LocalDate getValidTo()
   {
      return validTo;
   }

   /**
    * @return justification
    */
   public String getJustification()
   {
      return justification;
   }

   /**
    * @return ID of user who created the declaration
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
    * @return ID of superseding declaration or null if declaration is current
    */
   public Long getSupersededBy()
   {
      return supersededBy;
   }

   /**
    * Default constructor for JSON deserialization
    */
   protected KpiProxyDeclaration()
   {
   }

   /**
    * Create new declaration for adding to facility.
    *
    * @param slot slot tag
    * @param kind kind (ADD or DEDUCT)
    * @param dailyQuantity quantity in canonical unit of the slot per 24 hours
    * @param validFrom first day in force
    * @param validTo last day in force or null for open declaration
    * @param justification justification
    */
   public KpiProxyDeclaration(String slot, String kind, double dailyQuantity, LocalDate validFrom, LocalDate validTo, String justification)
   {
      this.slot = slot;
      this.kind = kind;
      this.dailyQuantity = dailyQuantity;
      this.validFrom = validFrom;
      this.validTo = validTo;
      this.justification = justification;
   }

   /**
    * @return true if declaration is current (not superseded)
    */
   public boolean isCurrent()
   {
      return supersededBy == null;
   }
}
