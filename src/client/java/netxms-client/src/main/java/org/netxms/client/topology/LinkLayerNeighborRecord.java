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
package org.netxms.client.topology;

import java.net.InetAddress;
import org.netxms.base.MacAddress;
import org.netxms.base.NXCPMessage;
import org.netxms.client.constants.LinkLayerDataSource;
import org.netxms.client.constants.LinkLayerDiscoveryProtocol;

/**
 * Link layer neighbor as reported by single data source (driver, LLDP, CDP, NDP, STP, FDB), together with result of its
 * resolution to objects. Fields not provided by the source are empty.
 */
public class LinkLayerNeighborRecord
{
   private LinkLayerDataSource source;
   private LinkLayerDiscoveryProtocol protocol;
   private boolean pointToPoint;
   private int localPort;
   private String localPortName;
   private int remoteChassisIdSubtype;
   private String remoteChassisId;
   private int remotePortIdSubtype;
   private String remotePortId;
   private int remotePortNumber;
   private String remotePortName;
   private String remoteSystemName;
   private String remoteSystemDescription;
   private InetAddress remoteIpAddress;
   private MacAddress remoteMacAddress;
   private int localIfIndex;
   private long localInterfaceId;
   private long remoteObjectId;
   private int remoteIfIndex;
   private long remoteInterfaceId;
   private boolean selected;

   /**
    * Create record from NXCP message.
    *
    * @param msg NXCP message
    * @param baseId base field ID
    */
   public LinkLayerNeighborRecord(NXCPMessage msg, long baseId)
   {
      source = LinkLayerDataSource.getByValue(msg.getFieldAsInt32(baseId));
      protocol = LinkLayerDiscoveryProtocol.getByValue(msg.getFieldAsInt32(baseId + 1));
      pointToPoint = msg.getFieldAsBoolean(baseId + 2);
      localPort = msg.getFieldAsInt32(baseId + 3);
      localPortName = msg.getFieldAsString(baseId + 4);
      remoteChassisIdSubtype = msg.getFieldAsInt32(baseId + 5);
      remoteChassisId = msg.getFieldAsString(baseId + 6);
      remotePortIdSubtype = msg.getFieldAsInt32(baseId + 7);
      remotePortId = msg.getFieldAsString(baseId + 8);
      remotePortNumber = msg.getFieldAsInt32(baseId + 9);
      remotePortName = msg.getFieldAsString(baseId + 10);
      remoteSystemName = msg.getFieldAsString(baseId + 11);
      remoteSystemDescription = msg.getFieldAsString(baseId + 12);
      remoteIpAddress = msg.getFieldAsInetAddress(baseId + 13);
      if ((remoteIpAddress != null) && remoteIpAddress.isAnyLocalAddress())
         remoteIpAddress = null;
      remoteMacAddress = msg.getFieldAsMacAddress(baseId + 14);
      if ((remoteMacAddress != null) && remoteMacAddress.isNull())
         remoteMacAddress = null;
      localIfIndex = msg.getFieldAsInt32(baseId + 15);
      localInterfaceId = msg.getFieldAsInt64(baseId + 16);
      remoteObjectId = msg.getFieldAsInt64(baseId + 17);
      remoteIfIndex = msg.getFieldAsInt32(baseId + 18);
      remoteInterfaceId = msg.getFieldAsInt64(baseId + 19);
      selected = msg.getFieldAsBoolean(baseId + 20);
   }

   /**
    * Get data source that reported this neighbor.
    *
    * @return data source
    */
   public LinkLayerDataSource getSource()
   {
      return source;
   }

   /**
    * Get discovery protocol.
    *
    * @return discovery protocol
    */
   public LinkLayerDiscoveryProtocol getProtocol()
   {
      return protocol;
   }

   /**
    * Check if link is point-to-point.
    *
    * @return true if link is point-to-point
    */
   public boolean isPointToPoint()
   {
      return pointToPoint;
   }

   /**
    * Get local port as reported by the source: LLDP local port number, interface index (driver, agent LLDP, CDP, FDB), bridge
    * port (STP), or slot in high 16 bits and port in low 16 bits (NDP).
    *
    * @return local port as reported by the source
    */
   public int getLocalPort()
   {
      return localPort;
   }

   /**
    * Get local interface name as reported by the source (agent LLDP only).
    *
    * @return local interface name or empty string
    */
   public String getLocalPortName()
   {
      return localPortName;
   }

   /**
    * Get LLDP chassis ID subtype.
    *
    * @return LLDP chassis ID subtype
    */
   public int getRemoteChassisIdSubtype()
   {
      return remoteChassisIdSubtype;
   }

   /**
    * Get remote chassis ID in text form (MAC or IP address, text, or hex string for binary values). For STP records this is
    * designated bridge ID as priority/MAC.
    *
    * @return remote chassis ID or empty string
    */
   public String getRemoteChassisId()
   {
      return remoteChassisId;
   }

   /**
    * Get LLDP port ID subtype.
    *
    * @return LLDP port ID subtype
    */
   public int getRemotePortIdSubtype()
   {
      return remotePortIdSubtype;
   }

   /**
    * Get remote port ID in text form.
    *
    * @return remote port ID or empty string
    */
   public String getRemotePortId()
   {
      return remotePortId;
   }

   /**
    * Get remote port number: designated port (STP), slot in high 16 bits and port in low 16 bits (NDP), or interface index
    * (driver).
    *
    * @return remote port number or 0
    */
   public int getRemotePortNumber()
   {
      return remotePortNumber;
   }

   /**
    * Get remote port name: port description (LLDP), device port (CDP), or interface name (driver).
    *
    * @return remote port name or empty string
    */
   public String getRemotePortName()
   {
      return remotePortName;
   }

   /**
    * Get remote system name: system name (LLDP), device ID (CDP), or system or DNS name (driver).
    *
    * @return remote system name or empty string
    */
   public String getRemoteSystemName()
   {
      return remoteSystemName;
   }

   /**
    * Get remote system description: system description (LLDP) or platform (CDP).
    *
    * @return remote system description or empty string
    */
   public String getRemoteSystemDescription()
   {
      return remoteSystemDescription;
   }

   /**
    * Get remote IP address (CDP, NDP, driver).
    *
    * @return remote IP address or null
    */
   public InetAddress getRemoteIpAddress()
   {
      return remoteIpAddress;
   }

   /**
    * Get remote MAC address (FDB, driver), or MAC address part of designated bridge ID (STP).
    *
    * @return remote MAC address or null
    */
   public MacAddress getRemoteMacAddress()
   {
      return remoteMacAddress;
   }

   /**
    * Get index of resolved local interface.
    *
    * @return index of resolved local interface or 0 if not resolved
    */
   public int getLocalIfIndex()
   {
      return localIfIndex;
   }

   /**
    * Get ID of resolved local interface object.
    *
    * @return ID of resolved local interface object or 0
    */
   public long getLocalInterfaceId()
   {
      return localInterfaceId;
   }

   /**
    * Get ID of node or access point this record was resolved to.
    *
    * @return remote object ID or 0 if not resolved
    */
   public long getRemoteObjectId()
   {
      return remoteObjectId;
   }

   /**
    * Get index of resolved remote interface.
    *
    * @return index of resolved remote interface or 0
    */
   public int getRemoteIfIndex()
   {
      return remoteIfIndex;
   }

   /**
    * Get ID of resolved remote interface object.
    *
    * @return ID of resolved remote interface object or 0
    */
   public long getRemoteInterfaceId()
   {
      return remoteInterfaceId;
   }

   /**
    * Check if this record was selected into neighbor list used for topology.
    *
    * @return true if this record was selected
    */
   public boolean isSelected()
   {
      return selected;
   }
}
