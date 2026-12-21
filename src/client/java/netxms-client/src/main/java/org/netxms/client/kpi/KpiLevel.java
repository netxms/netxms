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

import com.google.gson.annotations.SerializedName;

/**
 * Level of facility hierarchy (object class and power domain type)
 */
public class KpiLevel
{
   @SerializedName("class")
   private String objectClass;
   private String domainType;

   /**
    * @return object class name
    */
   public String getObjectClass()
   {
      return objectClass;
   }

   /**
    * @return power domain type or null
    */
   public String getDomainType()
   {
      return domainType;
   }
}
