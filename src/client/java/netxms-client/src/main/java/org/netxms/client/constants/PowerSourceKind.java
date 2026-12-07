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
package org.netxms.client.constants;

import java.util.HashMap;
import java.util.Map;
import org.slf4j.Logger;
import org.slf4j.LoggerFactory;

/**
 * Kind of energy source behind a power domain (meaningful for generator domains)
 */
public enum PowerSourceKind
{
   UNDECLARED(0),
   NON_LOW_EMISSION(1),
   RENEWABLE(2),
   NUCLEAR(3);

   private static Logger logger = LoggerFactory.getLogger(PowerSourceKind.class);
   private static Map<Integer, PowerSourceKind> lookupTable = new HashMap<Integer, PowerSourceKind>();
   static
   {
      for(PowerSourceKind element : PowerSourceKind.values())
      {
         lookupTable.put(element.value, element);
      }
   }

   private int value;

   /**
    * Internal constructor
    *
    * @param value integer value
    */
   private PowerSourceKind(int value)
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
    * Get enum by integer value
    *
    * @param value integer value
    * @return enum element corresponding to given integer value or fall-back element for invalid value
    */
   public static PowerSourceKind getByValue(int value)
   {
      final PowerSourceKind element = lookupTable.get(value);
      if (element == null)
      {
         logger.warn("Unknown element " + value);
         return UNDECLARED; // fall-back
      }
      return element;
   }
}
