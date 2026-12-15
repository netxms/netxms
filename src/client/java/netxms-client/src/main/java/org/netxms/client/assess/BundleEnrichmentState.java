/**
 * NetXMS - open source network management system
 * Copyright (C) 2026 Raden Solutions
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
package org.netxms.client.assess;

/**
 * What was done with enrichment data of an imported bundle
 */
public enum BundleEnrichmentState
{
   /**
    * Bundle has no enrichment data, or bundle was rejected
    */
   NONE(0),
   /**
    * Enrichment data of the bundle was put to use
    */
   IMPORTED(1),
   /**
    * Enrichment data was left out: bundle is older than the one enrichment data of this publisher was imported from before
    */
   OUTDATED(2);

   private int value;

   /**
    * Internal constructor
    *
    * @param value integer value
    */
   private BundleEnrichmentState(int value)
   {
      this.value = value;
   }

   /**
    * Get integer value
    *
    * @return integer value
    */
   public int getValue()
   {
      return value;
   }

   /**
    * Get enum element by integer value
    *
    * @param value integer value
    * @return enum element corresponding to given integer value or fall-back element for invalid value
    */
   public static BundleEnrichmentState getByValue(int value)
   {
      for(BundleEnrichmentState element : values())
      {
         if (element.value == value)
            return element;
      }
      return NONE;
   }
}
