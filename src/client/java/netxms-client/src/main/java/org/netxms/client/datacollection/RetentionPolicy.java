/**
 * NetXMS - open source network management system
 * Copyright (C) 2026 Raden Solutions
 * <p>
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 * <p>
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 * <p>
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the Free Software
 * Foundation, Inc., 675 Mass Ave, Cambridge, MA 02139, USA.
 */
package org.netxms.client.datacollection;

import org.netxms.base.NXCPCodes;
import org.netxms.base.NXCPMessage;

/**
 * Named DCI retention policy. All retention values are in days.
 */
public class RetentionPolicy
{
   public static final int DEFAULT_POLICY_ID = 1;

   private int id;
   private String name;
   private String description;
   private int retentionTime;
   private int hourlyRetention;
   private int dailyRetention;

   /**
    * Create new policy (ID 0, server assigns ID on creation).
    *
    * @param name policy name
    * @param retentionTime raw data retention
    * @param hourlyRetention hourly aggregate retention
    * @param dailyRetention daily aggregate retention
    */
   public RetentionPolicy(String name, int retentionTime, int hourlyRetention, int dailyRetention)
   {
      this.id = 0;
      this.name = name;
      this.description = "";
      this.retentionTime = retentionTime;
      this.hourlyRetention = hourlyRetention;
      this.dailyRetention = dailyRetention;
   }

   /**
    * Copy constructor.
    *
    * @param src source policy
    */
   public RetentionPolicy(RetentionPolicy src)
   {
      this.id = src.id;
      this.name = src.name;
      this.description = src.description;
      this.retentionTime = src.retentionTime;
      this.hourlyRetention = src.hourlyRetention;
      this.dailyRetention = src.dailyRetention;
   }

   /**
    * Create from list entry in NXCP message.
    *
    * @param msg NXCP message
    * @param baseId base field ID
    */
   public RetentionPolicy(NXCPMessage msg, long baseId)
   {
      id = msg.getFieldAsInt32(baseId);
      name = msg.getFieldAsString(baseId + 1);
      description = msg.getFieldAsString(baseId + 2);
      retentionTime = msg.getFieldAsInt32(baseId + 3);
      hourlyRetention = msg.getFieldAsInt32(baseId + 4);
      dailyRetention = msg.getFieldAsInt32(baseId + 5);
   }

   /**
    * Fill NXCP message for create or update request.
    *
    * @param msg NXCP message
    */
   public void fillMessage(NXCPMessage msg)
   {
      msg.setFieldUInt32(NXCPCodes.VID_RETENTION_POLICY_ID, id);
      msg.setField(NXCPCodes.VID_NAME, name);
      msg.setField(NXCPCodes.VID_DESCRIPTION, description);
      msg.setFieldInt32(NXCPCodes.VID_RETENTION_TIME, retentionTime);
      msg.setFieldInt32(NXCPCodes.VID_DCI_HOURLY_RETENTION, hourlyRetention);
      msg.setFieldInt32(NXCPCodes.VID_DCI_DAILY_RETENTION, dailyRetention);
   }

   /**
    * @return true for built-in "default" policy
    */
   public boolean isDefault()
   {
      return id == DEFAULT_POLICY_ID;
   }

   public int getId()
   {
      return id;
   }

   public void setId(int id)
   {
      this.id = id;
   }

   public String getName()
   {
      return name;
   }

   public void setName(String name)
   {
      this.name = name;
   }

   public String getDescription()
   {
      return description;
   }

   public void setDescription(String description)
   {
      this.description = (description != null) ? description : "";
   }

   public int getRetentionTime()
   {
      return retentionTime;
   }

   public void setRetentionTime(int retentionTime)
   {
      this.retentionTime = retentionTime;
   }

   public int getHourlyRetention()
   {
      return hourlyRetention;
   }

   public void setHourlyRetention(int hourlyRetention)
   {
      this.hourlyRetention = hourlyRetention;
   }

   public int getDailyRetention()
   {
      return dailyRetention;
   }

   public void setDailyRetention(int dailyRetention)
   {
      this.dailyRetention = dailyRetention;
   }

   /**
    * @see java.lang.Object#toString()
    */
   @Override
   public String toString()
   {
      return "RetentionPolicy [id=" + id + ", name=" + name + ", retentionTime=" + retentionTime + ", hourlyRetention=" + hourlyRetention + ", dailyRetention=" + dailyRetention + "]";
   }
}
