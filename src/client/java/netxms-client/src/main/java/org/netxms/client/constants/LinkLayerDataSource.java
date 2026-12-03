/**
 * NetXMS - open source network management system
 * Copyright (C) 2003-2026 Victor Kirhenshtein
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
 * Source of link layer neighbor information
 */
public enum LinkLayerDataSource
{
   DRIVER(0),
   LLDP(1),
   LLDP_V2(2),
   LLDP_AGENT(3),
   CDP(4),
   NDP(5),
   STP(6),
   FDB(7),
   UNKNOWN(-1);

   private static Logger logger = LoggerFactory.getLogger(LinkLayerDataSource.class);
   private static Map<Integer, LinkLayerDataSource> lookupTable = new HashMap<Integer, LinkLayerDataSource>();
   static
   {
      for(LinkLayerDataSource element : LinkLayerDataSource.values())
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
   private LinkLayerDataSource(int value)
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
   public static LinkLayerDataSource getByValue(int value)
   {
      final LinkLayerDataSource element = lookupTable.get(value);
      if (element == null)
      {
         logger.warn("Unknown element " + value);
         return UNKNOWN; // fallback
      }
      return element;
   }
}
