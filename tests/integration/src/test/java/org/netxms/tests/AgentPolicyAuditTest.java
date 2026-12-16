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
package org.netxms.tests;

import static org.junit.jupiter.api.Assertions.assertEquals;
import static org.junit.jupiter.api.Assertions.assertNotNull;
import static org.junit.jupiter.api.Assertions.assertTrue;
import static org.junit.jupiter.api.Assertions.assertThrows;
import java.util.ArrayList;
import java.util.List;
import java.util.UUID;
import org.junit.jupiter.api.AfterEach;
import org.junit.jupiter.api.BeforeEach;
import org.junit.jupiter.api.Test;
import org.netxms.client.AgentPolicy;
import org.netxms.client.NXCException;
import org.netxms.client.NXCObjectCreationData;
import org.netxms.client.NXCSession;
import org.netxms.client.ProtocolVersion;
import org.netxms.client.Table;
import org.netxms.client.constants.ColumnFilterType;
import org.netxms.client.constants.RCC;
import org.netxms.client.log.ColumnFilter;
import org.netxms.client.log.Log;
import org.netxms.client.log.LogFilter;
import org.netxms.client.log.LogRecordDetails;
import org.netxms.client.log.OrderingColumn;
import org.netxms.client.objects.AbstractObject;
import org.netxms.client.objects.GenericObject;
import org.netxms.client.users.AbstractUserObject;
import org.netxms.client.users.User;
import org.netxms.utilities.TestHelper;

/**
 * Audit log records for agent policy create, update and delete in a template
 */
public class AgentPolicyAuditTest extends AbstractSessionTest
{
   private static final String TEMPLATE_NAME = "AgentPolicyAuditTest-template";
   private static final String USER_NAME = "AgentPolicyAuditTest-user";
   private static final String USER_PASSWORD = "AgentPolicyAuditTest-1";
   private static final String POLICY_NAME = "Audit test policy";
   private static final long LOG_WAIT_TIMEOUT = 10000;

   /**
    * Audit record fields checked by the tests
    */
   private static class AuditRecord
   {
      final String message;
      final String oldValue;
      final String newValue;

      AuditRecord(String message, String oldValue, String newValue)
      {
         this.message = message;
         this.oldValue = oldValue;
         this.newValue = newValue;
      }
   }

   private NXCSession admin;
   private NXCSession user;
   private long templateId;

   @BeforeEach
   void setup() throws Exception
   {
      admin = connectAndLogin();
      admin.syncObjects();
      deleteTemplate();

      AbstractObject template = admin.createObjectSync(new NXCObjectCreationData(GenericObject.OBJECT_TEMPLATE, TEMPLATE_NAME, GenericObject.TEMPLATEROOT));
      templateId = template.getObjectId();
   }

   @AfterEach
   void teardown() throws Exception
   {
      if (user != null)
         user.disconnect();
      if (admin != null)
         deleteTemplate();
   }

   /**
    * Delete template left by this or a previous run
    */
   private void deleteTemplate() throws Exception
   {
      AbstractObject template = admin.findObjectByName(TEMPLATE_NAME);
      if (template != null)
         admin.deleteObject(template.getObjectId());
   }

   /**
    * Create, update and delete produce one record each with policy JSON as old and new value
    */
   @Test
   public void testPolicyChangesAudited() throws Exception
   {
      AgentPolicy policy = new AgentPolicy(POLICY_NAME, AgentPolicy.AGENT_CONFIG);
      policy.setContent("Original=1");
      UUID guid = admin.savePolicy(templateId, policy, false);
      assertNotNull(guid);

      AgentPolicy created = admin.getAgentPolicyList(templateId).get(guid);
      created.setContent("Changed=2");
      admin.savePolicy(templateId, created, false);

      admin.deletePolicy(templateId, guid);

      List<AuditRecord> records = waitForPolicyRecords(3);
      String prefix = "Agent policy " + POLICY_NAME + " [" + guid + "] ";

      AuditRecord r = records.get(0);
      assertTrue(r.message.startsWith(prefix + "created in template " + TEMPLATE_NAME), r.message);
      assertTrue((r.oldValue == null) || r.oldValue.isEmpty(), r.oldValue);
      assertTrue(r.newValue.contains("Original=1"));

      r = records.get(1);
      assertTrue(r.message.startsWith(prefix + "modified in template " + TEMPLATE_NAME), r.message);
      assertTrue(r.oldValue.contains("Original=1"));
      assertTrue(r.newValue.contains("Changed=2"));

      r = records.get(2);
      assertTrue(r.message.startsWith(prefix + "deleted from template " + TEMPLATE_NAME), r.message);
      assertTrue(r.oldValue.contains("Changed=2"));
      assertTrue((r.newValue == null) || r.newValue.isEmpty(), r.newValue);
   }

   /**
    * Update and delete of an unknown policy fail without an audit record
    */
   @Test
   public void testUnknownPolicyNotAudited() throws Exception
   {
      admin.savePolicy(templateId, new AgentPolicy(POLICY_NAME, AgentPolicy.AGENT_CONFIG), false);

      UUID guid = UUID.randomUUID();
      AgentPolicy policy = new AgentPolicy(POLICY_NAME, AgentPolicy.AGENT_CONFIG);
      policy.setGuid(guid);
      assertEquals(RCC.NO_SUCH_POLICY, assertThrows(NXCException.class, () -> admin.savePolicy(templateId, policy, false)).getErrorCode());
      assertEquals(RCC.NO_SUCH_POLICY, assertThrows(NXCException.class, () -> admin.deletePolicy(templateId, guid)).getErrorCode());

      // Creation record marks that the queue has been flushed up to this point
      List<AuditRecord> records = waitForPolicyRecords(1);
      assertTrue(records.get(0).message.contains(" created"));
      Thread.sleep(2000);
      assertEquals(1, readPolicyRecords().size());
   }

   /**
    * Create, update and delete without "manage policies" access produce access denied records
    */
   @Test
   public void testAccessDeniedAudited() throws Exception
   {
      User u = TestHelper.findOrCreateUser(admin, USER_NAME, USER_PASSWORD);
      admin.setUserPassword(u.getId(), USER_PASSWORD, null);
      u.setSystemRights(0);
      u.setFlags(u.getFlags() & ~AbstractUserObject.CHANGE_PASSWORD);
      admin.modifyUserDBObject(u, AbstractUserObject.MODIFY_ACCESS_RIGHTS | AbstractUserObject.MODIFY_FLAGS);

      UUID guid = admin.savePolicy(templateId, new AgentPolicy(POLICY_NAME, AgentPolicy.AGENT_CONFIG), false);

      user = new NXCSession(TestConstants.SERVER_ADDRESS, TestConstants.SERVER_PORT_CLIENT, true);
      user.connect(new int[] { ProtocolVersion.INDEX_FULL });
      user.login(USER_NAME, USER_PASSWORD);

      AgentPolicy existing = admin.getAgentPolicyList(templateId).get(guid);
      assertEquals(RCC.ACCESS_DENIED, assertThrows(NXCException.class, () -> user.savePolicy(templateId, new AgentPolicy("Denied policy", AgentPolicy.AGENT_CONFIG), false)).getErrorCode());
      assertEquals(RCC.ACCESS_DENIED, assertThrows(NXCException.class, () -> user.savePolicy(templateId, existing, false)).getErrorCode());
      assertEquals(RCC.ACCESS_DENIED, assertThrows(NXCException.class, () -> user.deletePolicy(templateId, guid)).getErrorCode());

      List<AuditRecord> records = waitForPolicyRecords(4);
      assertTrue(records.get(0).message.contains(" created"));
      assertEquals("Access denied on creating agent policy in template " + TEMPLATE_NAME, records.get(1).message);
      assertEquals("Access denied on modifying agent policy [" + guid + "] in template " + TEMPLATE_NAME, records.get(2).message);
      assertEquals("Access denied on deleting agent policy [" + guid + "] from template " + TEMPLATE_NAME, records.get(3).message);
   }

   /**
    * Wait until audit log holds the expected number of agent policy records for the test template. Records are written
    * through the background SQL queue.
    */
   private List<AuditRecord> waitForPolicyRecords(int expectedCount) throws Exception
   {
      long deadline = System.currentTimeMillis() + LOG_WAIT_TIMEOUT;
      List<AuditRecord> records = readPolicyRecords();
      while ((records.size() < expectedCount) && (System.currentTimeMillis() < deadline))
      {
         Thread.sleep(500);
         records = readPolicyRecords();
      }
      assertEquals(expectedCount, records.size());
      return records;
   }

   /**
    * Read agent policy records for the test template, oldest first
    */
   private List<AuditRecord> readPolicyRecords() throws Exception
   {
      Log log = admin.openServerLog("AuditLog");
      try
      {
         LogFilter filter = new LogFilter();
         filter.setColumnFilter("object_id", new ColumnFilter(ColumnFilterType.EQUALS, templateId));
         List<OrderingColumn> ordering = new ArrayList<OrderingColumn>(1);
         ordering.add(new OrderingColumn(log.getColumn("record_id"), false));
         filter.setOrderingColumns(ordering);
         log.query(filter);

         Table data = log.retrieveData(0, 1000);
         int recordIdColumn = log.getColumnIndex("record_id");
         int messageColumn = log.getColumnIndex("message");
         List<AuditRecord> records = new ArrayList<AuditRecord>();
         for(int i = 0; i < data.getRowCount(); i++)
         {
            String message = data.getCellValue(i, messageColumn);
            if (message.startsWith("Agent policy ") || (message.startsWith("Access denied on ") && message.contains(" agent policy")))
            {
               LogRecordDetails details = log.getRecordDetails(Long.parseLong(data.getCellValue(i, recordIdColumn)));
               records.add(new AuditRecord(message, details.getValue("old_value"), details.getValue("new_value")));
            }
         }
         return records;
      }
      finally
      {
         log.close();
      }
   }
}
