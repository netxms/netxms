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
package org.netxms.client.constants;

/**
 * Configuration dialect: how stored device configuration text is split into lines and blocks. Configuration of
 * platform with dialect NONE cannot be checked by compliance policies.
 */
public enum ConfigDialect
{
   NONE(0),
   INDENT(1),
   JUNOS(2),
   ROUTEROS(3),
   FLAT(4);

   private int value;

   /**
    * Internal constructor
    *
    * @param value integer value
    */
   private ConfigDialect(int value)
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
   public static ConfigDialect getByValue(int value)
   {
      for(ConfigDialect element : values())
      {
         if (element.value == value)
            return element;
      }
      return NONE;
   }
}
