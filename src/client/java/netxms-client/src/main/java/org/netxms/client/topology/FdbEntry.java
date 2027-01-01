/**
 * NetXMS - open source network management system
 * Copyright (C) 2003-2023 Victor Kirhenshtein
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
package org.netxms.client.topology;

import java.net.InetAddress;
import org.netxms.base.MacAddress;
import org.netxms.base.NXCPMessage;

/**
 * Switch forwarding database entry
 */
public class FdbEntry
{
   private MacAddress address;
   private int interfaceIndex;
   private String interfaceName;
   private int port;
   private long nodeId;
   private int vlanId;
   private int type;
   private InetAddress ipAddress;
   private String hostname;
   
   /**
    * Create FDB entry from NXCP message.
    * 
    * @param msg NXCP message
    * @param baseId object base id
    */
   public FdbEntry(NXCPMessage msg, long baseId)
   {
      address = msg.getFieldAsMacAddress(baseId);
      interfaceIndex = msg.getFieldAsInt32(baseId + 1);
      port = msg.getFieldAsInt32(baseId + 2);
      nodeId = msg.getFieldAsInt64(baseId + 3);
      vlanId = msg.getFieldAsInt32(baseId + 4);
      type = msg.getFieldAsInt32(baseId + 5);
      interfaceName = msg.getFieldAsString(baseId + 6);
      ipAddress = msg.getFieldAsInetAddress(baseId + 7);
      hostname = msg.getFieldAsString(baseId + 8);
   }

   /**
    * @return the address
    */
   public MacAddress getAddress()
   {
      return address;
   }

   /**
    * @return the interfaceIndex
    */
   public int getInterfaceIndex()
   {
      return interfaceIndex;
   }

   /**
    * @return the port
    */
   public int getPort()
   {
      return port;
   }

   /**
    * @return the nodeId
    */
   public long getNodeId()
   {
      return nodeId;
   }

   /**
    * @return the vlanId
    */
   public int getVlanId()
   {
      return vlanId;
   }

   /**
    * @return the type
    */
   public int getType()
   {
      return type;
   }

   /* (non-Javadoc)
    * @see java.lang.Object#toString()
    */
   @Override
   public String toString()
   {
      return "FdbEntry [address=" + address + ", interfaceIndex=" + interfaceIndex + ", port=" + port + ", nodeId=" + nodeId
            + ", vlanId=" + vlanId + ", type=" + type + ", ipAddress=" + ipAddress + ", hostname=" + hostname + "]";
   }

   /**
    * @return the interfaceName
    */
   public String getInterfaceName()
   {
      return interfaceName;
   }

   /**
    * Get IP address of this endpoint. This is address of interface object with matching MAC address, or address from active DHCP
    * lease if there is no such interface.
    *
    * @return IP address or null if unknown
    */
   public InetAddress getIpAddress()
   {
      return ipAddress;
   }

   /**
    * Get host name from active DHCP lease.
    *
    * @return host name or empty string if unknown
    */
   public String getHostname()
   {
      return (hostname != null) ? hostname : "";
   }
}
