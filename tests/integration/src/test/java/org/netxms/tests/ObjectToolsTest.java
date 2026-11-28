/**
 * NetXMS - open source network management system
 * Copyright (C) 2003-2021 Victor Kirhenshtein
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
import static org.junit.jupiter.api.Assertions.assertFalse;
import static org.junit.jupiter.api.Assertions.assertTrue;
import static org.junit.jupiter.api.Assertions.fail;
import java.util.Arrays;
import java.util.HashMap;
import java.util.List;
import java.util.Map;
import java.util.UUID;
import org.junit.jupiter.api.Test;
import org.netxms.client.InputField;
import org.netxms.client.NXCSession;
import org.netxms.client.Table;
import org.netxms.client.constants.InputFieldType;
import org.netxms.client.log.ColumnFilter;
import org.netxms.client.log.Log;
import org.netxms.client.log.LogFilter;
import org.netxms.client.objecttools.ObjectTool;
import org.netxms.client.objecttools.ObjectToolDetails;
import org.netxms.client.objecttools.ObjectToolTableColumn;
import org.netxms.utilities.TestHelper;

/**
 *
 * Test object tools functionality
 *
 */
public class ObjectToolsTest extends AbstractSessionTest
{
   @Test
   public void testGet() throws Exception
   {
      final NXCSession session = connectAndLogin();

      List<ObjectTool> tools = session.getObjectTools();
      for(ObjectTool tool : tools)
      {
         System.out.println(" >>Tool>> " + tool.getId() + " " + tool.getName());
      }
   }

   @Test
   public void testGetDetails() throws Exception
   {
      final NXCSession session = connectAndLogin();
      List <ObjectTool> allObjectTools = session.getObjectTools();
      ObjectTool testObjectTool = null;
      if (!allObjectTools.isEmpty()) {
         testObjectTool = allObjectTools.get(0);
      }
      ObjectToolDetails td = session.getObjectToolDetails(testObjectTool.getId());
      System.out.println("Object tool details:");
      System.out.println("   id = " + td.getId());
      System.out.println("   name = " + td.getName());
      System.out.println("   type = " + td.getToolType());
      System.out.println("   OID = " + td.getSnmpOid());
      System.out.println("   confirmation = " + td.getConfirmationText());
      System.out.println("   columnCount = " + td.getColumns().size());
   }

   @Test
   public void testGenerateId() throws Exception
   {
      final NXCSession session = connectAndLogin();

      long id = session.generateObjectToolId();
      assertFalse(id == 0);

      System.out.println("Object tool ID generated: " + id);
   }

   @Test
   public void testCreateAndDelete() throws Exception
   {
      final NXCSession session = connectAndLogin();

      long id = session.generateObjectToolId();
      assertFalse(id == 0);
      System.out.println("Object tool ID generated: " + id);

      ObjectToolDetails td = new ObjectToolDetails(id, ObjectTool.TYPE_LOCAL_COMMAND, "UnitTest");
      td.setData("ping %{10%(not a field)} -t %(address) -s %(size)");
      td.addInputField(new InputField("size", InputFieldType.NUMBER, "Size (bytes)", 0));
      td.addInputField(new InputField("unused", InputFieldType.PASSWORD, "Unused field", 0));
      session.modifyObjectTool(td);

      td = session.getObjectToolDetails(id);
      for(InputField f : td.getInputFields())
         System.out.println(f);

      session.deleteObjectTool(id);
   }

   @Test
   public void testPasswordFieldMasking() throws Exception
   {
      final NXCSession session = connectAndLogin();
      final long nodeId = TestHelper.findManagementServer(session).getObjectId();

      long id = session.generateObjectToolId();
      ObjectToolDetails td = new ObjectToolDetails(id, ObjectTool.TYPE_AGENT_LIST, "UnitTestMasking");
      // List name comes from the password field, so tool works only if agent request is built from real value
      td.setData("user=%(in:user) password=%(in:password)\u007F%(in:password)\u007F^(.*)$");
      td.setAccessList(Arrays.asList(session.getUserId()));
      ObjectToolTableColumn column = new ObjectToolTableColumn("Value");
      column.setSubstringIndex(1);
      td.setColumns(Arrays.asList(column));
      td.addInputField(new InputField("password", InputFieldType.PASSWORD, "Password", 0));
      td.addInputField(new InputField("user", InputFieldType.TEXT, "User", 0));
      session.modifyObjectTool(td);

      try
      {
         checkMasking(session, id, nodeId, "password", null);
         checkMasking(session, id, nodeId, "password", Arrays.asList("user"));
         checkMasking(session, id, nodeId, "PASSWORD", null);
         checkMasking(session, id, nodeId, "PASSWORD", Arrays.asList("password"));
      }
      finally
      {
         session.deleteObjectTool(id);
      }
   }

   /**
    * Execute table tool and check that only value of password field is masked in title and audit log
    */
   private static void checkMasking(NXCSession session, long toolId, long nodeId, String passwordKey, List<String> maskedFields) throws Exception
   {
      final String password = "Agent.SupportedLists";
      final String user = UUID.randomUUID().toString();

      Map<String, String> values = new HashMap<>();
      values.put(passwordKey, password);
      values.put("user", user);

      Table table = session.executeTableTool(toolId, nodeId, values, maskedFields);
      assertTrue(table.getRowCount() > 0);
      assertEquals("user=" + user + " password=******", table.getTitle());

      String message = waitForAuditRecord(session, user);
      assertTrue(message.contains("[" + toolId + "]"), message);
      assertTrue(message.contains("password=\"******\""), message);
      assertTrue(message.contains("user=\"" + user + "\""), message);
      assertFalse(message.contains(password), message);
   }

   /**
    * Wait for audit record with given marker in message text (audit records are written asynchronously)
    */
   private static String waitForAuditRecord(NXCSession session, String marker) throws Exception
   {
      Log log = session.openServerLog("AuditLog");
      try
      {
         LogFilter filter = new LogFilter();
         filter.setColumnFilter("message", new ColumnFilter("%" + marker + "%"));
         for(int i = 0; i < 30; i++)
         {
            log.query(filter);
            if (log.getNumRecords() > 0)
               return log.retrieveData(0, 1).getCellValue(0, log.getColumnIndex("message"));
            Thread.sleep(500);
         }
      }
      finally
      {
         log.close();
      }
      return fail("Audit record with marker " + marker + " not found");
   }
}
