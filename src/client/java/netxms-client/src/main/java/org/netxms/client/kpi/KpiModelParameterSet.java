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
import java.util.Collections;
import java.util.Date;
import java.util.Map;
import java.util.TreeMap;

/**
 * Set of model parameters for computation provider. Set belongs to a power domain or to the facility as a whole and is in
 * force from effective day until effective day of the next set of the same object.
 */
public class KpiModelParameterSet
{
   private long id;
   private String providerId;
   private Long objectId;
   private String objectName;
   private LocalDate effectiveFrom;
   private Map<String, Double> values;
   private String justification;
   private int createdBy;
   private Date createdAt;
   private Long supersededBy;
   private boolean inForce;

   /**
    * Default constructor for JSON deserialization
    */
   protected KpiModelParameterSet()
   {
   }

   /**
    * Create new set for adding to facility.
    *
    * @param providerId computation provider ID
    * @param objectId power domain ID or null for the facility as a whole
    * @param effectiveFrom first day in force
    * @param values values by parameter name (empty to end the previous set of the object)
    * @param justification justification
    */
   public KpiModelParameterSet(String providerId, Long objectId, LocalDate effectiveFrom, Map<String, Double> values, String justification)
   {
      this.providerId = providerId;
      this.objectId = objectId;
      this.effectiveFrom = effectiveFrom;
      this.values = new TreeMap<>(values);
      this.justification = justification;
   }

   /**
    * @return set ID
    */
   public long getId()
   {
      return id;
   }

   /**
    * @return computation provider ID
    */
   public String getProviderId()
   {
      return providerId;
   }

   /**
    * @return power domain ID or null if set belongs to the facility as a whole
    */
   public Long getObjectId()
   {
      return objectId;
   }

   /**
    * @return power domain name or null if set belongs to the facility as a whole or object is not accessible
    */
   public String getObjectName()
   {
      return objectName;
   }

   /**
    * @return first day in force
    */
   public LocalDate getEffectiveFrom()
   {
      return effectiveFrom;
   }

   /**
    * @return values by parameter name (empty if this set ends the previous one)
    */
   public Map<String, Double> getValues()
   {
      return (values != null) ? values : Collections.emptyMap();
   }

   /**
    * @return justification
    */
   public String getJustification()
   {
      return justification;
   }

   /**
    * @return ID of user who created the set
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
    * @return ID of superseding set or null if set is current
    */
   public Long getSupersededBy()
   {
      return supersededBy;
   }

   /**
    * @return true if set is current (not superseded)
    */
   public boolean isCurrent()
   {
      return supersededBy == null;
   }

   /**
    * @return true if set is in force on current facility-local day
    */
   public boolean isInForce()
   {
      return inForce;
   }
}
