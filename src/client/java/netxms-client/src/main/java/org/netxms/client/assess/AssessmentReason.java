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
 * Reason for assessment result being unknown
 */
public enum AssessmentReason
{
   NONE(0),
   NO_FIRMWARE(1),
   VERSION_NOT_COMPARABLE(2),
   ATTRIBUTE_NOT_AVAILABLE(3),
   NO_BACKUP(4),
   BINARY_BACKUP(5),
   NO_CONFIG_DIALECT(6),
   BLOCK_NOT_SUPPORTED(7),
   SCRIPT_ERROR(8),
   SCRIPT_NO_RESULT(9),
   SCRIPT_TIMEOUT(10),
   NO_RULE(11),
   RULE_NOT_SUPPORTED(12),
   UNKNOWN_PLATFORM(13);

   private int value;

   /**
    * Internal constructor
    *
    * @param value integer value
    */
   private AssessmentReason(int value)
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
   public static AssessmentReason getByValue(int value)
   {
      for(AssessmentReason element : values())
      {
         if (element.value == value)
            return element;
      }
      return NONE;
   }
}
