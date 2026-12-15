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
 * Confidence that an assessment finding applies to the object. Policy findings are always exact.
 */
public enum FindingConfidence
{
   /**
    * Data of the vendor or of the publisher of advisory data, device model matched by a firm attribute
    */
   EXACT(0),
   /**
    * Data of a third party, or device model matched by product name only
    */
   PROBABLE(1),
   /**
    * Low grade data, or vulnerability depends on device state that could not be checked
    */
   POSSIBLE(2);

   private int value;

   /**
    * Internal constructor
    *
    * @param value integer value
    */
   private FindingConfidence(int value)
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
   public static FindingConfidence getByValue(int value)
   {
      for(FindingConfidence element : values())
      {
         if (element.value == value)
            return element;
      }
      return POSSIBLE;
   }
}
