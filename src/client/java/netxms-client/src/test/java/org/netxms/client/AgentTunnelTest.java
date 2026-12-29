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
package org.netxms.client;

import static org.junit.jupiter.api.Assertions.assertEquals;
import org.junit.jupiter.api.Test;
import org.netxms.base.NXCPCodes;
import org.netxms.base.NXCPMessage;
import org.netxms.client.constants.AgentTunnelCertificateType;

/**
 * Tests for agent tunnel information
 */
public class AgentTunnelTest
{
   private static AgentTunnelCertificateType getCertificateType(boolean inbound, long expirationTime, boolean externallyProvisioned)
   {
      final long baseId = NXCPCodes.VID_ELEMENT_LIST_BASE;
      NXCPMessage msg = new NXCPMessage(NXCPCodes.CMD_REQUEST_COMPLETED);
      msg.setFieldInt64(baseId + 16, expirationTime);
      msg.setField(baseId + 19, externallyProvisioned);
      msg.setField(baseId + 24, inbound);
      return new AgentTunnel(msg, baseId).getCertificateType();
   }

   @Test
   public void testInboundTunnelCertificateType()
   {
      assertEquals(AgentTunnelCertificateType.SERVER_ISSUED, getCertificateType(true, 1800000000L, false));
      assertEquals(AgentTunnelCertificateType.EXTERNAL, getCertificateType(true, 1800000000L, true));
   }

   @Test
   public void testInboundTunnelWithoutCertificate()
   {
      assertEquals(AgentTunnelCertificateType.NONE, getCertificateType(true, 0, false));
      assertEquals(AgentTunnelCertificateType.NONE, getCertificateType(true, 0, true));
   }

   @Test
   public void testOutboundTunnelCertificateType()
   {
      assertEquals(AgentTunnelCertificateType.SELF_SIGNED, getCertificateType(false, 0, false));
   }
}
