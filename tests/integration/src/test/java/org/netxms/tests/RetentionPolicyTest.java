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
import static org.junit.jupiter.api.Assertions.assertNull;
import static org.junit.jupiter.api.Assertions.assertThrows;
import static org.junit.jupiter.api.Assertions.assertTrue;
import java.io.File;
import java.nio.charset.StandardCharsets;
import java.util.Arrays;
import java.util.HashSet;
import java.util.Set;
import java.util.UUID;
import java.util.function.BooleanSupplier;
import org.apache.commons.io.FileUtils;
import org.junit.jupiter.api.Test;
import org.netxms.base.NXCPCodes;
import org.netxms.client.NXCException;
import org.netxms.client.NXCObjectCreationData;
import org.netxms.client.NXCSession;
import org.netxms.client.ProtocolVersion;
import org.netxms.client.constants.DataOrigin;
import org.netxms.client.constants.RCC;
import org.netxms.client.datacollection.BulkDciUpdateElement;
import org.netxms.client.datacollection.DataCollectionConfiguration;
import org.netxms.client.datacollection.DataCollectionItem;
import org.netxms.client.datacollection.DataCollectionObject;
import org.netxms.client.datacollection.DciValue;
import org.netxms.client.datacollection.RetentionPolicy;
import org.netxms.client.objects.AbstractObject;
import org.netxms.client.objects.Collector;
import org.netxms.client.objects.Template;
import org.netxms.client.users.AbstractUserObject;
import org.netxms.client.users.User;
import org.netxms.utilities.TestHelper;
import com.google.gson.JsonArray;
import com.google.gson.JsonObject;
import com.google.gson.JsonParser;

/**
 * Tests for management of named DCI retention policies
 */
public class RetentionPolicyTest extends AbstractSessionTest
{
   private static final String USER_NAME = "retention-policy-test-user";
   private static final String USER_PASSWORD = "RetentionPolicyTest1!";

   private static final String COLLECTOR_NAME = "retention-policy-test-collector";

   private static RetentionPolicy findPolicy(NXCSession session, int id) throws Exception
   {
      for(RetentionPolicy p : session.getRetentionPolicies())
         if (p.getId() == id)
            return p;
      return null;
   }

   /**
    * Built-in default policy exists, cannot be deleted or renamed
    */
   @Test
   public void testDefaultPolicy() throws Exception
   {
      final NXCSession session = connectAndLogin();
      try
      {
         RetentionPolicy policy = findPolicy(session, RetentionPolicy.DEFAULT_POLICY_ID);
         assertNotNull(policy);
         assertEquals("default", policy.getName());

         NXCException e = assertThrows(NXCException.class, () -> session.deleteRetentionPolicy(RetentionPolicy.DEFAULT_POLICY_ID));
         assertEquals(RCC.INVALID_ARGUMENT, e.getErrorCode());

         policy.setName("renamed-default");
         e = assertThrows(NXCException.class, () -> session.modifyRetentionPolicy(policy));
         assertEquals(RCC.INVALID_ARGUMENT, e.getErrorCode());
         assertEquals("default", findPolicy(session, RetentionPolicy.DEFAULT_POLICY_ID).getName());
      }
      finally
      {
         session.disconnect();
      }
   }

   /**
    * Create, modify and delete policy; name is unique (case-insensitive); values must be positive; unknown ID rejected
    */
   @Test
   public void testPolicyCache() throws Exception
   {
      final NXCSession session = connectAndLogin();
      try
      {
         session.syncRetentionPolicies();
         assertTrue(session.isRetentionPoliciesSynchronized());
         assertNotNull(session.findRetentionPolicyById(RetentionPolicy.DEFAULT_POLICY_ID));

         final String name = "retention-cache-" + System.currentTimeMillis();
         final int id = session.modifyRetentionPolicy(new RetentionPolicy(name, 7, 30, 90));
         try
         {
            waitFor(() -> session.findRetentionPolicyById(id) != null);
            assertEquals(name, session.findRetentionPolicyById(id).getName());
            assertTrue(session.getCachedRetentionPolicies().stream().anyMatch(p -> p.getId() == id));

            RetentionPolicy policy = new RetentionPolicy(session.findRetentionPolicyById(id));
            policy.setRetentionTime(8);
            session.modifyRetentionPolicy(policy);
            waitFor(() -> session.findRetentionPolicyById(id).getRetentionTime() == 8);
         }
         finally
         {
            session.deleteRetentionPolicy(id);
         }
         waitFor(() -> session.findRetentionPolicyById(id) == null);
      }
      finally
      {
         session.disconnect();
      }
   }

   /**
    * Wait up to 10 seconds for condition to become true (cache is updated from notifications).
    */
   private static void waitFor(BooleanSupplier condition) throws InterruptedException
   {
      for(int i = 0; i < 100; i++)
      {
         if (condition.getAsBoolean())
            return;
         Thread.sleep(100);
      }
      assertTrue(condition.getAsBoolean());
   }

   @Test
   public void testCreateModifyDelete() throws Exception
   {
      final NXCSession session = connectAndLogin();
      try
      {
         final String name = "retention-test-" + System.currentTimeMillis();
         RetentionPolicy policy = new RetentionPolicy(name, 7, 30, 90);
         policy.setDescription("integration test");
         int id = session.modifyRetentionPolicy(policy);
         try
         {
            RetentionPolicy created = findPolicy(session, id);
            assertNotNull(created);
            assertEquals(name, created.getName());
            assertEquals("integration test", created.getDescription());
            assertEquals(7, created.getRetentionTime());
            assertEquals(30, created.getHourlyRetention());
            assertEquals(90, created.getDailyRetention());

            created.setRetentionTime(14);
            assertEquals(id, session.modifyRetentionPolicy(created));
            assertEquals(14, findPolicy(session, id).getRetentionTime());

            NXCException e = assertThrows(NXCException.class, () -> session.modifyRetentionPolicy(new RetentionPolicy(name.toUpperCase(), 7, 30, 90)));
            assertEquals(RCC.NAME_ALEARDY_EXISTS, e.getErrorCode());
            e = assertThrows(NXCException.class, () -> session.modifyRetentionPolicy(new RetentionPolicy("Default", 7, 30, 90)));
            assertEquals(RCC.NAME_ALEARDY_EXISTS, e.getErrorCode());

            created.setDailyRetention(0);
            e = assertThrows(NXCException.class, () -> session.modifyRetentionPolicy(created));
            assertEquals(RCC.INVALID_ARGUMENT, e.getErrorCode());

            RetentionPolicy unknown = new RetentionPolicy(name + "-unknown", 7, 30, 90);
            unknown.setId(Integer.MAX_VALUE);
            e = assertThrows(NXCException.class, () -> session.modifyRetentionPolicy(unknown));
            assertEquals(RCC.INVALID_RETENTION_POLICY_ID, e.getErrorCode());
         }
         finally
         {
            session.deleteRetentionPolicy(id);
         }
         assertNull(findPolicy(session, id));

         NXCException e = assertThrows(NXCException.class, () -> session.deleteRetentionPolicy(id));
         assertEquals(RCC.INVALID_RETENTION_POLICY_ID, e.getErrorCode());
      }
      finally
      {
         session.disconnect();
      }
   }

   /**
    * User without server configuration right can list policies but cannot change them
    */
   @Test
   public void testAccessControl() throws Exception
   {
      final NXCSession admin = connectAndLogin();
      User u = TestHelper.findOrCreateUser(admin, USER_NAME, USER_PASSWORD);
      admin.setUserPassword(u.getId(), USER_PASSWORD, null);
      u.setSystemRights(0);
      u.setFlags(u.getFlags() & ~AbstractUserObject.CHANGE_PASSWORD);
      admin.modifyUserDBObject(u, AbstractUserObject.MODIFY_ACCESS_RIGHTS | AbstractUserObject.MODIFY_FLAGS);

      final int id = admin.modifyRetentionPolicy(new RetentionPolicy("retention-access-" + System.currentTimeMillis(), 7, 30, 90));
      final NXCSession user = new NXCSession(TestConstants.SERVER_ADDRESS, TestConstants.SERVER_PORT_CLIENT, true);
      try
      {
         user.connect(new int[] { ProtocolVersion.INDEX_FULL });
         user.login(USER_NAME, USER_PASSWORD);

         RetentionPolicy policy = findPolicy(user, id);
         assertNotNull(policy);

         policy.setRetentionTime(1);
         NXCException e = assertThrows(NXCException.class, () -> user.modifyRetentionPolicy(policy));
         assertEquals(RCC.ACCESS_DENIED, e.getErrorCode());
         e = assertThrows(NXCException.class, () -> user.modifyRetentionPolicy(new RetentionPolicy("retention-denied", 7, 30, 90)));
         assertEquals(RCC.ACCESS_DENIED, e.getErrorCode());
         e = assertThrows(NXCException.class, () -> user.deleteRetentionPolicy(id));
         assertEquals(RCC.ACCESS_DENIED, e.getErrorCode());
         assertEquals(7, findPolicy(admin, id).getRetentionTime());
      }
      finally
      {
         user.disconnect();
         admin.deleteRetentionPolicy(id);
         admin.disconnect();
      }
   }

   /**
    * Create DCI with given retention settings and return its ID
    */
   private static long createDci(DataCollectionConfiguration dcc, String name, int retentionType, String retentionTime, int policyId) throws Exception
   {
      DataCollectionItem dci = new DataCollectionItem(dcc, 0);
      dci.setOrigin(DataOrigin.INTERNAL);
      dci.setName("Dummy");
      dci.setDescription(name);
      dci.setRetentionType(retentionType);
      dci.setRetentionTime(retentionTime);
      dci.setRetentionPolicyId(policyId);
      return dcc.modifyObject(dci);
   }

   /**
    * Get retention policy ID of DCI as currently known by server
    */
   private static int getDciPolicyId(NXCSession session, long ownerId, long dciId) throws Exception
   {
      DataCollectionConfiguration dcc = session.openDataCollectionConfiguration(ownerId);
      try
      {
         return dcc.findItem(dciId).getRetentionPolicyId();
      }
      finally
      {
         dcc.close();
      }
   }

   /**
    * Get IDs of DCIs on given object matching search query
    */
   private static Set<Long> findDcis(NXCSession session, long objectId, String query) throws Exception
   {
      Set<Long> ids = new HashSet<Long>();
      for(DciValue v : session.findDCI(objectId, query))
         ids.add(v.getId());
      return ids;
   }

   /**
    * DCI references policy: assignment, search, policy change, bulk update, unknown ID, policy deletion
    */
   @Test
   public void testDciPolicy() throws Exception
   {
      final NXCSession session = connectAndLogin();
      session.syncObjects();
      Collector collector = CollectorTest.findOrCreateCollector(session, COLLECTOR_NAME);
      assertNotNull(collector);
      final long collectorId = collector.getObjectId();

      final String name = "retention-dci-" + System.currentTimeMillis();
      final int policyId = session.modifyRetentionPolicy(new RetentionPolicy(name, 23, 30, 90));
      final DataCollectionConfiguration dcc = session.openDataCollectionConfiguration(collectorId);
      try
      {
         long policyDci = createDci(dcc, "policy", DataCollectionObject.RETENTION_POLICY, null, policyId);
         long defaultDci = createDci(dcc, "default", DataCollectionObject.RETENTION_POLICY, null, RetentionPolicy.DEFAULT_POLICY_ID);
         long customDci = createDci(dcc, "custom", DataCollectionObject.RETENTION_CUSTOM, "5", policyId);

         assertEquals(policyId, getDciPolicyId(session, collectorId, policyDci));
         assertEquals(RetentionPolicy.DEFAULT_POLICY_ID, getDciPolicyId(session, collectorId, defaultDci));
         assertEquals(RetentionPolicy.DEFAULT_POLICY_ID, getDciPolicyId(session, collectorId, customDci));

         assertEquals(new HashSet<Long>(Arrays.asList(policyDci)), findDcis(session, collectorId, "RetentionPolicy:" + name));
         assertEquals(new HashSet<Long>(Arrays.asList(policyDci)), findDcis(session, collectorId, "RetentionTime:23"));
         Set<Long> notMatched = findDcis(session, collectorId, "-RetentionPolicy:" + name);
         assertTrue(notMatched.contains(defaultDci));
         assertTrue(notMatched.contains(customDci));
         assertTrue(!notMatched.contains(policyDci));

         RetentionPolicy policy = findPolicy(session, policyId);
         policy.setRetentionTime(29);
         session.modifyRetentionPolicy(policy);
         assertEquals(new HashSet<Long>(Arrays.asList(policyDci)), findDcis(session, collectorId, "RetentionTime:29"));

         dcc.bulkUpdateDCIs(Arrays.asList(defaultDci), Arrays.asList(new BulkDciUpdateElement(NXCPCodes.VID_RETENTION_POLICY_ID) {{ value = Integer.valueOf(policyId); }}));
         assertEquals(policyId, getDciPolicyId(session, collectorId, defaultDci));
         assertEquals(new HashSet<Long>(Arrays.asList(policyDci, defaultDci)), findDcis(session, collectorId, "RetentionPolicy:" + name));

         NXCException e = assertThrows(NXCException.class,
               () -> dcc.bulkUpdateDCIs(Arrays.asList(defaultDci), Arrays.asList(new BulkDciUpdateElement(NXCPCodes.VID_RETENTION_POLICY_ID) {{ value = Integer.valueOf(Integer.MAX_VALUE); }})));
         assertEquals(RCC.INVALID_RETENTION_POLICY_ID, e.getErrorCode());
         DataCollectionObject dci = dcc.findItem(policyDci);
         dci.setRetentionPolicyId(Integer.MAX_VALUE);
         e = assertThrows(NXCException.class, () -> dcc.modifyObject(dci));
         assertEquals(RCC.INVALID_RETENTION_POLICY_ID, e.getErrorCode());
         assertEquals(policyId, getDciPolicyId(session, collectorId, policyDci));

         session.deleteRetentionPolicy(policyId);
         assertEquals(RetentionPolicy.DEFAULT_POLICY_ID, getDciPolicyId(session, collectorId, policyDci));
         assertEquals(RetentionPolicy.DEFAULT_POLICY_ID, getDciPolicyId(session, collectorId, defaultDci));
         assertTrue(findDcis(session, collectorId, "RetentionPolicy:" + name).isEmpty());
      }
      finally
      {
         if (findPolicy(session, policyId) != null)
            session.deleteRetentionPolicy(policyId);
         dcc.close();
         session.deleteObject(collectorId);
         session.disconnect();
      }
   }

   /**
    * Find policy by name (case-sensitive)
    */
   private static RetentionPolicy findPolicy(NXCSession session, String name) throws Exception
   {
      for(RetentionPolicy p : session.getRetentionPolicies())
         if (p.getName().equals(name))
            return p;
      return null;
   }

   /**
    * Export given template and parse the resulting file
    */
   private static JsonObject exportTemplate(NXCSession session, long templateId) throws Exception
   {
      File file = session.exportConfiguration("RetentionPolicyTest", new long[0], new long[0], new long[] { templateId }, new UUID[0],
            new long[0], new long[0], new long[0], new long[0], new long[0], new long[0], new String[0], new UUID[0], new UUID[0], new UUID[0],
            new long[0], 0);
      String content = FileUtils.readFileToString(file, StandardCharsets.UTF_8);
      file.delete();
      return JsonParser.parseString(content).getAsJsonObject();
   }

   /**
    * Wait for object with given GUID to appear on client side
    */
   private static Template waitForTemplate(NXCSession session, UUID guid) throws Exception
   {
      for(int i = 0; i < 50; i++)
      {
         Template t = session.findObjectByGUID(guid, Template.class);
         if (t != null)
            return t;
         Thread.sleep(100);
      }
      return null;
   }

   /**
    * Delete template and wait until client no longer sees it
    */
   private static void deleteTemplate(NXCSession session, Template template) throws Exception
   {
      session.deleteObject(template.getObjectId());
      for(int i = 0; (i < 50) && (session.findObjectByGUID(template.getGuid()) != null); i++)
         Thread.sleep(100);
   }

   /**
    * Get retention policy ID of the only DCI of given template
    */
   private static int getTemplateDciPolicyId(NXCSession session, Template template) throws Exception
   {
      DataCollectionConfiguration dcc = session.openDataCollectionConfiguration(template.getObjectId());
      try
      {
         DataCollectionObject[] items = dcc.getItems();
         assertEquals(1, items.length);
         return items[0].getRetentionPolicyId();
      }
      finally
      {
         dcc.close();
      }
   }

   /**
    * Template export carries referenced policy by name; import creates missing policy, keeps or replaces existing one,
    * and falls back to default policy for unresolved and missing references
    */
   @Test
   public void testExportImport() throws Exception
   {
      final NXCSession session = connectAndLogin();
      session.syncObjects();
      final String suffix = Long.toString(System.currentTimeMillis());
      final String policyName = "retention-export-" + suffix;
      int policyId = session.modifyRetentionPolicy(new RetentionPolicy(policyName, 11, 22, 33));
      AbstractObject created = session.createObjectSync(new NXCObjectCreationData(AbstractObject.OBJECT_TEMPLATE, "retention-export-template-" + suffix, AbstractObject.TEMPLATEROOT));
      Template template = (Template)created;
      final UUID templateGuid = template.getGuid();
      try
      {
         DataCollectionConfiguration dcc = session.openDataCollectionConfiguration(template.getObjectId());
         createDci(dcc, "export", DataCollectionObject.RETENTION_POLICY, null, policyId);
         dcc.close();

         JsonObject root = exportTemplate(session, template.getObjectId());
         JsonArray policies = root.getAsJsonArray("retentionPolicies");
         assertEquals(1, policies.size());
         JsonObject policyJson = policies.get(0).getAsJsonObject();
         assertEquals(policyName, policyJson.get("name").getAsString());
         assertEquals(11, policyJson.get("retentionTime").getAsInt());
         JsonObject dciJson = root.getAsJsonArray("templates").get(0).getAsJsonObject()
               .getAsJsonObject("dataCollection").getAsJsonArray("dcis").get(0).getAsJsonObject();
         assertEquals(policyName, dciJson.get("retentionPolicy").getAsString());

         // Import into server without the policy
         deleteTemplate(session, template);
         session.deleteRetentionPolicy(policyId);
         session.importConfiguration(root.toString(), 0);
         RetentionPolicy imported = findPolicy(session, policyName);
         assertNotNull(imported);
         assertEquals(11, imported.getRetentionTime());
         assertEquals(22, imported.getHourlyRetention());
         assertEquals(33, imported.getDailyRetention());
         policyId = imported.getId();
         template = waitForTemplate(session, templateGuid);
         assertNotNull(template);
         assertEquals(policyId, getTemplateDciPolicyId(session, template));

         // Existing policy (matched by name, case-insensitive) is kept unless replace flag is set
         policyJson.addProperty("name", policyName.toUpperCase());
         policyJson.addProperty("retentionTime", 44);
         session.importConfiguration(root.toString(), 0);
         assertEquals(11, findPolicy(session, policyId).getRetentionTime());
         session.importConfiguration(root.toString(), NXCSession.CFG_IMPORT_REPLACE_RETENTION_POLICIES);
         RetentionPolicy replaced = findPolicy(session, policyId);
         assertEquals(44, replaced.getRetentionTime());
         assertEquals(policyName, replaced.getName());
         assertEquals(policyId, getTemplateDciPolicyId(session, template));

         // Reference to policy that is neither on server nor in the file
         deleteTemplate(session, template);
         session.deleteRetentionPolicy(policyId);
         root.remove("retentionPolicies");
         session.importConfiguration(root.toString(), 0);
         assertNull(findPolicy(session, policyName));
         template = waitForTemplate(session, templateGuid);
         assertNotNull(template);
         assertEquals(RetentionPolicy.DEFAULT_POLICY_ID, getTemplateDciPolicyId(session, template));

         // Export from older server without any reference
         deleteTemplate(session, template);
         dciJson.remove("retentionPolicy");
         session.importConfiguration(root.toString(), 0);
         template = waitForTemplate(session, templateGuid);
         assertNotNull(template);
         assertEquals(RetentionPolicy.DEFAULT_POLICY_ID, getTemplateDciPolicyId(session, template));
      }
      finally
      {
         Template t = session.findObjectByGUID(templateGuid, Template.class);
         if (t != null)
            session.deleteObject(t.getObjectId());
         RetentionPolicy p = findPolicy(session, policyName);
         if (p != null)
            session.deleteRetentionPolicy(p.getId());
         session.disconnect();
      }
   }
}
