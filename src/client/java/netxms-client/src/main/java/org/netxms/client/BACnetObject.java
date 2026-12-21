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
package org.netxms.client;

import org.netxms.base.NXCPMessage;
import org.netxms.client.constants.DataType;

/**
 * Object of BACnet device (as listed by BACnet object browser)
 */
public class BACnetObject
{
   private int type;
   private long instance;
   private String reference;
   private String typeName;
   private String name;
   private String description;
   private int units;
   private String unitsName;
   private String presentValue;
   private DataType dataType;

   /**
    * Create from NXCP message.
    *
    * @param msg NXCP message
    * @param baseId base field ID of this record
    */
   protected BACnetObject(NXCPMessage msg, long baseId)
   {
      type = msg.getFieldAsInt32(baseId);
      instance = msg.getFieldAsInt64(baseId + 1);
      reference = msg.getFieldAsString(baseId + 2);
      typeName = msg.getFieldAsString(baseId + 3);
      name = msg.getFieldAsString(baseId + 4);
      description = msg.getFieldAsString(baseId + 5);
      units = msg.getFieldAsInt32(baseId + 6);
      unitsName = msg.getFieldAsString(baseId + 7);
      presentValue = msg.getFieldAsString(baseId + 8);
      dataType = DataType.getByValue(msg.getFieldAsInt32(baseId + 9));
   }

   /**
    * Get object type code.
    *
    * @return object type code
    */
   public int getType()
   {
      return type;
   }

   /**
    * Get object instance.
    *
    * @return object instance
    */
   public long getInstance()
   {
      return instance;
   }

   /**
    * Get object reference in data collection metric syntax (for example AI:3).
    *
    * @return object reference
    */
   public String getReference()
   {
      return reference;
   }

   /**
    * Get object type name (empty for proprietary types).
    *
    * @return object type name
    */
   public String getTypeName()
   {
      return typeName;
   }

   /**
    * Get object name.
    *
    * @return object name
    */
   public String getName()
   {
      return name;
   }

   /**
    * Get object description.
    *
    * @return object description (empty if not available)
    */
   public String getDescription()
   {
      return description;
   }

   /**
    * Get engineering units code.
    *
    * @return engineering units code or -1 if object has no units
    */
   public int getUnits()
   {
      return units;
   }

   /**
    * Get engineering units name.
    *
    * @return engineering units name (empty if object has no units or units code is not known)
    */
   public String getUnitsName()
   {
      return unitsName;
   }

   /**
    * Get present value as text.
    *
    * @return present value (empty if object has no present value)
    */
   public String getPresentValue()
   {
      return presentValue;
   }

   /**
    * Get DCI data type suggested by server for present value of this object.
    *
    * @return suggested data type
    */
   public DataType getDataType()
   {
      return dataType;
   }
}
