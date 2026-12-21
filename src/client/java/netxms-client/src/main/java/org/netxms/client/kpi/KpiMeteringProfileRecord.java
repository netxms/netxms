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
 * Stored metering profile record of a slot
 */
public class KpiMeteringProfileRecord
{
   private String slot;
   private String state;
   private int expectedBindings;
   private KpiLevel summingLevel;
   private String comments;

   /**
    * @return slot tag
    */
   public String getSlot()
   {
      return slot;
   }

   /**
    * @return declared state (METERED, PROXIED, ABSENT, NOT_APPLICABLE)
    */
   public String getState()
   {
      return state;
   }

   /**
    * @return expected number of primary bindings (0 = unspecified)
    */
   public int getExpectedBindings()
   {
      return expectedBindings;
   }

   /**
    * @return declared summing level or null
    */
   public KpiLevel getSummingLevel()
   {
      return summingLevel;
   }

   /**
    * @return comments
    */
   public String getComments()
   {
      return comments;
   }

   /**
    * Default constructor for JSON deserialization
    */
   protected KpiMeteringProfileRecord()
   {
   }

   /**
    * Create new record.
    *
    * @param slot slot tag
    * @param state declared state (METERED, PROXIED, ABSENT, NOT_APPLICABLE)
    * @param expectedBindings expected number of primary bindings (0 = unspecified)
    * @param summingLevel declared summing level or null
    * @param comments comments
    */
   public KpiMeteringProfileRecord(String slot, String state, int expectedBindings, KpiLevel summingLevel, String comments)
   {
      this.slot = slot;
      this.state = state;
      this.expectedBindings = expectedBindings;
      this.summingLevel = summingLevel;
      this.comments = comments;
   }
}
