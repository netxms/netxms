/**
 * NetXMS - open source network management system
 * Copyright (C) 2003-2022 Victor Kirhenshtein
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

import java.net.InetAddress;
import java.util.Date;
import java.util.UUID;
import org.netxms.base.NXCPMessage;
import org.netxms.base.NXCommon;
import org.netxms.client.constants.AgentTunnelCertificateType;
import org.netxms.client.constants.AgentTunnelMismatch;

/**
 * Agent tunnel information
 */
public class AgentTunnel
{
   private int id;
   private UUID guid;
   private InetAddress address;
   private UUID agentId;
   private byte[] hardwareId;
   private String serialNumber;
   private String systemName;
   private String systemInformation;
   private String platformName;
   private String agentVersion;
   private long nodeId;
   private int zoneUIN;
   private Date certificateExpirationTime;
   private Date connectionTime;
   private int activeChannelCount;
   private String hostname;
   private boolean agentProxy;
   private boolean snmpProxy;
   private boolean snmpTrapProxy;
   private boolean userAgentInstalled;
   private boolean syslogProxy;
   private boolean inbound;
   private boolean externallyProvisionedCertificate;
   private String certificateIssuer;
   private String certificateSubject;
   private String certificateCommonName;
   private String certificateTemplateId;
   private String certificatePublicKeyFingerprint;
   private String osHostname;
   private String certificateHostname;
   private byte[] certificateHardwareId;
   private AgentTunnelMismatch mismatch;

   /**
    * Create from NXCP message
    * 
    * @param msg NXCP message
    * @param baseId base field ID
    */
   protected AgentTunnel(NXCPMessage msg, long baseId)
   {
      id = msg.getFieldAsInt32(baseId);
      guid = msg.getFieldAsUUID(baseId + 1);
      nodeId = msg.getFieldAsInt64(baseId + 2);
      address = msg.getFieldAsInetAddress(baseId + 3);
      systemName = msg.getFieldAsString(baseId + 4);
      systemInformation = msg.getFieldAsString(baseId + 5);
      platformName = msg.getFieldAsString(baseId + 6);
      agentVersion = msg.getFieldAsString(baseId + 7);
      activeChannelCount = msg.getFieldAsInt32(baseId + 8);
      zoneUIN = msg.getFieldAsInt32(baseId + 9);
      hostname = msg.getFieldAsString(baseId + 10);
      agentId = msg.getFieldAsUUID(baseId + 11);
      userAgentInstalled = msg.getFieldAsBoolean(baseId + 12);
      agentProxy = msg.getFieldAsBoolean(baseId + 13);
      snmpProxy = msg.getFieldAsBoolean(baseId + 14);
      snmpTrapProxy = msg.getFieldAsBoolean(baseId + 15);
      certificateExpirationTime = msg.getFieldAsDate(baseId + 16);
      hardwareId = msg.getFieldAsBinary(baseId + 17);
      syslogProxy = msg.getFieldAsBoolean(baseId + 18);
      externallyProvisionedCertificate = msg.getFieldAsBoolean(baseId + 19);
      certificateIssuer = msg.getFieldAsString(baseId + 20);
      certificateSubject = msg.getFieldAsString(baseId + 21);
      connectionTime = msg.getFieldAsDate(baseId + 22);
      serialNumber = msg.getFieldAsString(baseId + 23);
      inbound = (msg.findField(baseId + 24) != null) ? msg.getFieldAsBoolean(baseId + 24) : true;
      certificateCommonName = msg.getFieldAsString(baseId + 25);
      certificateTemplateId = msg.getFieldAsString(baseId + 26);
      certificatePublicKeyFingerprint = msg.getFieldAsString(baseId + 27);
      osHostname = msg.getFieldAsString(baseId + 28);
      certificateHostname = msg.getFieldAsString(baseId + 29);
      certificateHardwareId = msg.getFieldAsBinary(baseId + 30);
      mismatch = AgentTunnelMismatch.getByValue(msg.getFieldAsInt32(baseId + 31));
   }

   /**
    * Check if tunnel is inbound (established by agent). Outbound tunnels are established by server.
    *
    * @return true if tunnel is inbound
    */
   public boolean isInbound()
   {
      return inbound;
   }

   /**
    * Check if tunnel is bound
    * 
    * @return true if tunnel is bound
    */
   public boolean isBound()
   {
      return nodeId != 0;
   }

   /**
    * Get reason why tunnel was left unbound although its certificate belongs to a node (agent identity attributes in certificate do
    * not match data provided by agent, or tunnel source address does not match primary IP address of the node).
    *
    * @return mismatch reason, {@link AgentTunnelMismatch#NONE} if there is none
    */
   public AgentTunnelMismatch getMismatch()
   {
      return mismatch;
   }

   /**
    * Get tunnel internal ID.
    * 
    * @return tunnel internal ID
    */
   public int getId()
   {
      return id;
   }

   /**
    * Get tunnel globally unique identifier.
    * 
    * @return tunnel globally unique identifier
    */
   public UUID getGuid()
   {
      return guid;
   }

   /**
    * @return the address
    */
   public InetAddress getAddress()
   {
      return address;
   }

   /**
    * @return the nodeId
    */
   public long getNodeId()
   {
      return nodeId;
   }

   /**
    * @return the agentId
    */
   public UUID getAgentId()
   {
      return (agentId != null) ? agentId : NXCommon.EMPTY_GUID;
   }

   /**
    * Get node's hardware ID.
    * 
    * @return node's hardware ID
    */
   public byte[] getHardwareId()
   {
      return hardwareId;
   }

   /**
    * Get node's hardware ID in text form.
    * 
    * @return node's hardware ID in text form
    */
   public String getHardwareIdAsText()
   {
      return hardwareIdToText(hardwareId);
   }

   /**
    * Convert hardware ID to text form.
    *
    * @param id hardware ID (can be null)
    * @return hardware ID in text form (empty string if ID is null)
    */
   private static String hardwareIdToText(byte[] id)
   {
      if (id == null)
         return "";
      StringBuilder sb = new StringBuilder();
      for(byte b : id)
      {
         int i = Byte.toUnsignedInt(b);
         if (i < 16)
            sb.append('0');
         sb.append(Integer.toString(i, 16));
      }
      return sb.toString();
   }

   /**
    * Get node's hardware serial number.
    *
    * @return node's hardware serial number
    */
   public String getSerialNumber()
   {
      return serialNumber;
   }

   /**
    * @return the certificateExpirationTime
    */
   public Date getCertificateExpirationTime()
   {
      return certificateExpirationTime;
   }

   /**
    * Check if agent uses externally provisioned certificate (certificate not issued by this server). Such tunnels are attached to
    * nodes via certificate mapping; binding sets the mapping on the target node instead of issuing a new certificate.
    *
    * @return true if agent certificate is externally provisioned
    */
   public boolean isExternallyProvisionedCertificate()
   {
      return externallyProvisionedCertificate;
   }

   /**
    * Get type of certificate used by agent for this tunnel. Agent reports externally provisioned certificate based on its
    * configuration, even if that certificate was not actually presented, so presence of certificate is checked first.
    *
    * @return type of certificate used by agent for this tunnel
    */
   public AgentTunnelCertificateType getCertificateType()
   {
      if (!inbound)
         return AgentTunnelCertificateType.SELF_SIGNED;
      if ((certificateExpirationTime == null) || (certificateExpirationTime.getTime() == 0))
         return AgentTunnelCertificateType.NONE;
      return externallyProvisionedCertificate ? AgentTunnelCertificateType.EXTERNAL : AgentTunnelCertificateType.SERVER_ISSUED;
   }

   /**
    * @return agent certificate issuer (empty string if certificate was not provided)
    */
   public String getCertificateIssuer()
   {
      return certificateIssuer;
   }

   /**
    * @return agent certificate subject (empty string if certificate was not provided)
    */
   public String getCertificateSubject()
   {
      return certificateSubject;
   }

   /**
    * @return agent certificate common name (empty string if certificate has no CN)
    */
   public String getCertificateCommonName()
   {
      return certificateCommonName;
   }

   /**
    * @return agent certificate template ID (empty string if certificate has no template ID extension)
    */
   public String getCertificateTemplateId()
   {
      return certificateTemplateId;
   }

   /**
    * @return SHA-256 fingerprint of agent certificate public key, as upper case hex string (empty string if not available)
    */
   public String getCertificatePublicKeyFingerprint()
   {
      return certificatePublicKeyFingerprint;
   }

   /**
    * @return the connectionTime
    */
   public Date getConnectionTime()
   {
      return connectionTime;
   }

   /**
    * @return the systemName
    */
   public String getSystemName()
   {
      return systemName;
   }

   /**
    * @return the systemInformation
    */
   public String getSystemInformation()
   {
      return systemInformation;
   }

   /**
    * Get platform name for this agent's host.
    * 
    * @return platform name for this agent's host
    */
   public String getPlatformName()
   {
      return platformName;
   }

   /**
    * Get agent version.
    * 
    * @return agent version
    */
   public String getAgentVersion()
   {
      return agentVersion;
   }

   /**
    * Get zone UIN for this agent. For unbound tunnels it is zone UIN
    * set in agent's configuration file.
    * 
    * @return zone UIN for this agent
    */
   public int getZoneUIN()
   {
      return zoneUIN;
   }

   /**
    * Get active channel count for this tunnel.
    * 
    * @return active channel count for this tunnel
    */
   public int getActiveChannelCount()
   {
      return activeChannelCount;
   }
   
   /**
    * Get remote host name.
    * 
    * @return remote host name
    */
   public String getHostname()
   {
      return hostname;
   }
   
   /**
    * Get host name as set in remote system's operating system (not resolved via DNS, without domain part). Empty string if
    * not provided by agent.
    *
    * @return host name as set in operating system
    */
   public String getOSHostname()
   {
      return osHostname;
   }

   /**
    * Get host name embedded into agent certificate as identity attribute.
    *
    * @return host name from agent certificate (empty string if certificate does not contain host name)
    */
   public String getCertificateHostname()
   {
      return certificateHostname;
   }

   /**
    * Get hardware ID embedded into agent certificate as identity attribute.
    *
    * @return hardware ID from agent certificate or null if certificate does not contain hardware ID
    */
   public byte[] getCertificateHardwareId()
   {
      return certificateHardwareId;
   }

   /**
    * Get hardware ID embedded into agent certificate as identity attribute in text form.
    *
    * @return hardware ID from agent certificate in text form (empty string if certificate does not contain hardware ID)
    */
   public String getCertificateHardwareIdAsText()
   {
      return hardwareIdToText(certificateHardwareId);
   }

   /**
    * Check if agent proxy is enabled on this agent.
    * 
    * @return true if agent proxy is enabled on this agent
    */
   public boolean isAgentProxy()
   {
      return agentProxy;
   }

   /**
    * Check if SNMP proxy is enabled on this agent.
    * 
    * @return true if SNMP proxy is enabled on this agent
    */
   public boolean isSnmpProxy()
   {
      return snmpProxy;
   }

   /**
    * Check if SNMP trap proxy is enabled on this agent.
    * 
    * @return true if SNMP trap proxy is enabled on this agent
    */
   public boolean isSnmpTrapProxy()
   {
      return snmpTrapProxy;
   }

   /**
    * Check if syslog proxy is enabled on this agent
    * 
    * @return true if syslog proxy is enabled on this agent
    */
   public boolean isSyslogProxy()
   {
      return syslogProxy;
   }
   
   /**
    * Check if user agent is installed on remote system.
    * 
    * @return true if user agent is installed on remote system
    */
   public boolean isUserAgentInstalled()
   {
      return userAgentInstalled;
   }

   /* (non-Javadoc)
    * @see java.lang.Object#toString()
    */
   @Override
   public String toString()
   {
      return "AgentTunnel [id=" + id + ", guid=" + guid + ", address=" + address + ", nodeId=" + nodeId + ", systemName="
            + systemName + ", hostname=" + hostname + ", systemInformation=" + systemInformation + ", platformName="
            + platformName + ", agentVersion=" + agentVersion + ", zoneUIN=" + zoneUIN + ", activeChannelCount=" 
            + activeChannelCount + ", userAgentInstalled=" + userAgentInstalled + ", connectionTime=" + connectionTime + "]";
   }
}
