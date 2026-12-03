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
package org.netxms.client;

import org.netxms.base.NXCPMessage;
import org.netxms.client.constants.ConfigDialect;
import org.netxms.client.constants.FirmwareVersionScheme;

/**
 * Firmware platform: firmware or operating system product line whose versions are comparable with one scheme
 */
public class FirmwarePlatform
{
   private String id;
   private String vendor;
   private String name;
   private FirmwareVersionScheme versionScheme;
   private ConfigDialect configDialect;

   /**
    * Create platform from NXCP message.
    *
    * @param msg NXCP message
    * @param baseId base field ID
    */
   protected FirmwarePlatform(NXCPMessage msg, long baseId)
   {
      id = msg.getFieldAsString(baseId);
      vendor = msg.getFieldAsString(baseId + 1);
      name = msg.getFieldAsString(baseId + 2);
      versionScheme = FirmwareVersionScheme.getByValue(msg.getFieldAsInt32(baseId + 3));
      configDialect = ConfigDialect.getByValue(msg.getFieldAsInt32(baseId + 4));
   }

   /**
    * @return platform ID
    */
   public String getId()
   {
      return id;
   }

   /**
    * @return vendor ID (empty if platform is not bound to single vendor)
    */
   public String getVendor()
   {
      return vendor;
   }

   /**
    * @return display name
    */
   public String getName()
   {
      return name;
   }

   /**
    * @return version scheme
    */
   public FirmwareVersionScheme getVersionScheme()
   {
      return versionScheme;
   }

   /**
    * @return dialect of device configuration on this platform
    */
   public ConfigDialect getConfigDialect()
   {
      return configDialect;
   }
}
