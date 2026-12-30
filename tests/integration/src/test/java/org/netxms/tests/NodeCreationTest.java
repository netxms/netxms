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
package org.netxms.tests;

import static org.junit.jupiter.api.Assertions.assertEquals;
import static org.junit.jupiter.api.Assertions.assertNotNull;
import org.junit.jupiter.api.Test;
import org.netxms.client.NXCObjectCreationData;
import org.netxms.client.NXCSession;
import org.netxms.client.objects.AbstractObject;
import org.netxms.client.objects.GenericObject;
import org.netxms.client.objects.Node;

/**
 * Tests for communication settings passed to server on node creation
 */
public class NodeCreationTest extends AbstractSessionTest
{
   private static final String NODE_NAME = "NodeCreationTest-node";

   /**
    * Delete test node left by previous run.
    */
   private static void deleteTestNode(NXCSession session) throws Exception
   {
      AbstractObject object = session.findObjectByName(NODE_NAME);
      if (object != null)
         session.deleteObject(object.getObjectId());
   }

   /**
    * Create unmanaged node without IP address and check that agent secret and SSH credentials are set by creation request.
    */
   @Test
   public void testCreateNodeWithoutAddress() throws Exception
   {
      final NXCSession session = connectAndLogin();
      session.syncObjects();
      deleteTestNode(session);

      NXCObjectCreationData cd = new NXCObjectCreationData(AbstractObject.OBJECT_NODE, NODE_NAME, GenericObject.SERVICEROOT);
      cd.setCreationFlags(NXCObjectCreationData.CF_CREATE_UNMANAGED);
      cd.setPrimaryName("0.0.0.0");
      cd.setAgentPort(4701);
      cd.setAgentSecret("agent-secret");
      cd.setSshLogin("ssh-user");
      cd.setSshPassword("ssh-password");
      Node node = (Node)session.createObjectSync(cd);
      assertNotNull(node);

      try
      {
         assertEquals(NODE_NAME, node.getObjectName());
         assertEquals("0.0.0.0", node.getPrimaryName());
         assertEquals(4701, node.getAgentPort());
         assertEquals("agent-secret", node.getAgentSharedSecret());
         assertEquals("ssh-user", node.getSshLogin());
         assertEquals("ssh-password", node.getSshPassword());
      }
      finally
      {
         session.deleteObject(node.getObjectId());
         session.disconnect();
      }
   }
}
