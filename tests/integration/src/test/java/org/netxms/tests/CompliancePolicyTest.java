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
import static org.junit.jupiter.api.Assertions.assertFalse;
import static org.junit.jupiter.api.Assertions.assertNotNull;
import static org.junit.jupiter.api.Assertions.assertNull;
import static org.junit.jupiter.api.Assertions.assertThrows;
import static org.junit.jupiter.api.Assertions.assertTrue;
import static org.junit.jupiter.api.Assumptions.assumeTrue;
import java.util.List;
import java.util.concurrent.atomic.AtomicInteger;
import org.junit.jupiter.api.Test;
import org.netxms.client.FirmwarePlatform;
import org.netxms.client.NXCException;
import org.netxms.client.NXCSession;
import org.netxms.client.ProtocolVersion;
import org.netxms.client.SessionNotification;
import org.netxms.client.assess.AssessmentFinding;
import org.netxms.client.assess.AssessmentReason;
import org.netxms.client.assess.CompliancePolicy;
import org.netxms.client.assess.FindingResult;
import org.netxms.client.assess.FindingSourceType;
import org.netxms.client.assess.FindingState;
import org.netxms.client.assess.PolicyAssignment;
import org.netxms.client.assess.PolicyDryRunResult;
import org.netxms.client.constants.ConfigDialect;
import org.netxms.client.constants.FirmwareVersionScheme;
import org.netxms.client.constants.RCC;
import org.netxms.client.constants.Severity;
import org.netxms.client.objects.AbstractObject;
import org.netxms.client.users.AbstractUserObject;
import org.netxms.client.users.User;
import org.netxms.utilities.TestHelper;

/**
 * Tests for compliance policy and assessment finding API (server should have ASSESS module loaded)
 */
public class CompliancePolicyTest extends AbstractSessionTest
{
   private static final String POLICY_ID = "itest.attribute-policy";
   private static final String NODE_NAME = "compliance-policy-test-node";
   private static final String ATTRIBUTE = "ComplianceTest.Zone";
   private static final String USER_NAME = "compliance-policy-test-user";
   private static final String USER_PASSWORD = "Compliance-Policy-1";
   private static final String SELECTION = "{\"attribute\":{\"name\":\"customAttribute:" + ATTRIBUTE + "\",\"op\":\"exists\"}}";

   /**
    * Build policy definition that requires test attribute to have given value
    */
   private static String definition(int revision, String severity, String value)
   {
      return "{\"policy_id\":\"" + POLICY_ID + "\",\"rev\":" + revision + ",\"title\":\"Integration test policy\",\"severity\":\"" + severity +
            "\",\"description\":\"Created by integration test\",\"check\":{\"attribute\":{\"name\":\"customAttribute:" + ATTRIBUTE +
            "\",\"op\":\"eq\",\"value\":\"" + value + "\"}}}";
   }

   private static CompliancePolicy findPolicy(NXCSession session) throws Exception
   {
      for(CompliancePolicy p : session.getCompliancePolicies())
         if (p.getId().equals(POLICY_ID))
            return p;
      return null;
   }

   private static AssessmentFinding findFinding(List<AssessmentFinding> findings, long objectId)
   {
      for(AssessmentFinding f : findings)
         if ((f.getObjectId() == objectId) && f.getSourceId().equals(POLICY_ID))
            return f;
      return null;
   }

   /**
    * Wait until finding of test policy for given object gets into expected state (null = finding does not exist)
    */
   private static AssessmentFinding waitForState(NXCSession session, long objectId, FindingState state) throws Exception
   {
      AssessmentFinding f = null;
      for(int i = 0; i < 60; i++)
      {
         f = findFinding(session.getAssessmentFindings(objectId), objectId);
         if ((state == null) ? (f == null) : ((f != null) && (f.getState() == state)))
            return f;
         Thread.sleep(500);
      }
      assertEquals(state, (f != null) ? f.getState() : null, "finding state");
      return f;
   }

   private static long findOrCreateNode(NXCSession session) throws Exception
   {
      session.syncObjects();
      TestHelper.checkNodeCreatedOrCreate(session, NODE_NAME);
      AbstractObject node = session.findObjectByName(NODE_NAME);
      assertNotNull(node);
      return node.getObjectId();
   }

   /**
    * Policy, assignment, finding and suppression life cycle
    */
   @Test
   public void testPolicyLifecycle() throws Exception
   {
      final NXCSession session = connectAndLogin();
      assumeTrue(session.isServerComponentRegistered("ASSESS"), "ASSESS module is not loaded");

      if (findPolicy(session) != null)
         session.deleteCompliancePolicy(POLICY_ID);

      final long nodeId = findOrCreateNode(session);
      TestHelper.changeCustomAttributes(session, ATTRIBUTE, "dmz", 0, nodeId);

      final AtomicInteger policyNotifications = new AtomicInteger();
      final AtomicInteger findingNotifications = new AtomicInteger();
      session.addListener((n) -> {
         if (n.getCode() == SessionNotification.COMPLIANCE_POLICY_CHANGED)
            policyNotifications.incrementAndGet();
         else if ((n.getCode() == SessionNotification.ASSESSMENT_FINDINGS_CHANGED) && (n.getSubCode() == nodeId))
            findingNotifications.incrementAndGet();
      });

      try
      {
         // Invalid definitions are rejected with explanation
         NXCException e = assertThrows(NXCException.class, () -> session.updateCompliancePolicy(new CompliancePolicy("{ not json")));
         assertEquals(RCC.INVALID_POLICY_DEFINITION, e.getErrorCode());
         e = assertThrows(NXCException.class, () -> session.updateCompliancePolicy(new CompliancePolicy(definition(1, "fatal", "internal"))));
         assertEquals(RCC.INVALID_POLICY_DEFINITION, e.getErrorCode());
         assertTrue(e.getAdditionalInfo().contains("severity"), e.getAdditionalInfo());
         assertNull(findPolicy(session));

         // Create policy
         session.updateCompliancePolicy(new CompliancePolicy(definition(1, "major", "internal")));
         CompliancePolicy policy = findPolicy(session);
         assertNotNull(policy);
         assertTrue(policy.isEnabled());
         assertEquals(1, policy.getRevision());
         assertEquals("Integration test policy", policy.getTitle());
         assertEquals("Created by integration test", policy.getDescription());
         assertEquals(Severity.MAJOR, policy.getSeverity());
         assertEquals(0, policy.getAssignments().size());
         assertEquals(0, policy.getFindingCount());

         // Policy without assignment has no findings
         assertNull(findFinding(session.getAssessmentFindings(nodeId), nodeId));

         // Invalid selection and unknown policy are rejected
         e = assertThrows(NXCException.class, () -> session.updatePolicyAssignment(new PolicyAssignment(POLICY_ID, "{\"planet\":\"mars\"}")));
         assertEquals(RCC.INVALID_POLICY_DEFINITION, e.getErrorCode());
         assertTrue(e.getAdditionalInfo().contains("planet"), e.getAdditionalInfo());
         e = assertThrows(NXCException.class, () -> session.updatePolicyAssignment(new PolicyAssignment("itest.no-such-policy", SELECTION)));
         assertEquals(RCC.INVALID_POLICY_ID, e.getErrorCode());

         // Assign policy: node gets into scope and violates the policy
         PolicyAssignment assignment = new PolicyAssignment(POLICY_ID, SELECTION);
         int assignmentId = session.updatePolicyAssignment(assignment);
         assertTrue(assignmentId > 0);

         AssessmentFinding finding = waitForState(session, nodeId, FindingState.VIOLATION);
         assertEquals(FindingSourceType.POLICY, finding.getSourceType());
         assertEquals(-1, finding.getComponentIndex());
         assertEquals("", finding.getSourceSubId());
         assertEquals(FindingResult.FAIL, finding.getResult());
         assertEquals(AssessmentReason.NONE, finding.getReason());
         assertEquals(Severity.MAJOR, finding.getSeverity());
         assertTrue(finding.getEvidence().contains("\"dmz\""), finding.getEvidence());
         assertNotNull(finding.getFirstSeen());
         assertTrue(finding.getFirstSeen().getTime() > System.currentTimeMillis() - 3600000L);
         assertFalse(finding.isSuppressionDefined());
         assertNull(finding.getSuppressionTime());

         policy = findPolicy(session);
         assertEquals(1, policy.getAssignments().size());
         PolicyAssignment stored = policy.getAssignments().get(0);
         assertEquals(assignmentId, stored.getId());
         assertEquals(POLICY_ID, stored.getPolicyId());
         assertNull(stored.getSeverityOverride());
         assertTrue(stored.isEnabled());
         assertEquals(session.getUserId(), stored.getCreatedBy());
         assertEquals(1, policy.getFindingCount());
         assertEquals(1, policy.getViolationCount());
         assertEquals(0, policy.getCompliantCount());

         assertNotNull(findFinding(session.getCompliancePolicyFindings(POLICY_ID), nodeId));

         // Severity override
         stored.setId(assignmentId);
         stored.setSeverityOverride(Severity.CRITICAL);
         assertEquals(assignmentId, session.updatePolicyAssignment(stored));
         for(int i = 0; (i < 60) && (finding.getSeverity() != Severity.CRITICAL); i++)
         {
            Thread.sleep(500);
            finding = findFinding(session.getAssessmentFindings(nodeId), nodeId);
         }
         assertEquals(Severity.CRITICAL, finding.getSeverity());
         assertEquals(Severity.CRITICAL, findPolicy(session).getAssignments().get(0).getSeverityOverride());

         // Suppression
         session.suppressAssessmentFinding(finding, "Accepted by integration test");
         finding = waitForState(session, nodeId, FindingState.SUPPRESSED);
         assertEquals(FindingResult.FAIL, finding.getResult());
         assertTrue(finding.isSuppressionDefined());
         assertEquals(session.getUserId(), finding.getSuppressedBy());
         assertEquals("Accepted by integration test", finding.getSuppressionComments());
         assertNotNull(finding.getSuppressionTime());
         policy = findPolicy(session);
         assertEquals(0, policy.getViolationCount());
         assertEquals(1, policy.getSuppressedCount());

         session.unsuppressAssessmentFinding(finding);
         finding = waitForState(session, nodeId, FindingState.VIOLATION);
         assertFalse(finding.isSuppressionDefined());

         // Change of attribute makes node compliant
         TestHelper.changeCustomAttributes(session, ATTRIBUTE, "internal", 0, nodeId);
         finding = waitForState(session, nodeId, FindingState.COMPLIANT);
         assertEquals(FindingResult.PASS, finding.getResult());
         assertEquals(1, findPolicy(session).getCompliantCount());

         // New revision of policy requires different value
         policy = findPolicy(session);
         policy.setDefinition(definition(2, "minor", "core"));
         session.updateCompliancePolicy(policy);
         waitForState(session, nodeId, FindingState.VIOLATION);
         assertEquals(2, findPolicy(session).getRevision());
         assertEquals(1, findPolicy(session).getAssignments().size());

         // Disabled policy has no objects in scope
         policy.setEnabled(false);
         session.updateCompliancePolicy(policy);
         waitForState(session, nodeId, null);
         assertFalse(findPolicy(session).isEnabled());
         policy.setEnabled(true);
         session.updateCompliancePolicy(policy);
         waitForState(session, nodeId, FindingState.VIOLATION);

         // Dry run does not change anything
         int notificationsBefore = policyNotifications.get();
         PolicyDryRunResult dryRun = session.evaluateCompliancePolicy(definition(3, "minor", "core"), SELECTION);
         assertTrue(dryRun.getExaminedCount() >= 1);
         assertEquals(1, dryRun.getInScopeCount());
         assertEquals(1, dryRun.getFailedCount());
         assertEquals(0, dryRun.getPassedCount());
         assertEquals(0, dryRun.getNotAssessableCount());
         assertEquals(0, dryRun.getNotEvaluatedCount());
         assertEquals(1, dryRun.getExamples().size());
         assertEquals(nodeId, dryRun.getExamples().get(0).getObjectId());
         assertEquals(FindingResult.FAIL, dryRun.getExamples().get(0).getResult());
         assertTrue(dryRun.getExamples().get(0).getEvidence().contains("\"internal\""), dryRun.getExamples().get(0).getEvidence());

         dryRun = session.evaluateCompliancePolicy(definition(3, "minor", "internal"), null);
         assertEquals(dryRun.getExaminedCount(), dryRun.getInScopeCount());
         assertEquals(1, dryRun.getPassedCount());
         assertEquals(dryRun.getInScopeCount() - 1, dryRun.getFailedCount());

         dryRun = session.evaluateCompliancePolicy(definition(3, "minor", "internal"), "{\"not\":" + SELECTION + "}");
         assertEquals(0, dryRun.getPassedCount());

         e = assertThrows(NXCException.class, () -> session.evaluateCompliancePolicy(definition(3, "minor", "internal"), "{\"planet\":\"mars\"}"));
         assertEquals(RCC.INVALID_POLICY_DEFINITION, e.getErrorCode());
         assertTrue(e.getAdditionalInfo().contains("planet"), e.getAdditionalInfo());
         e = assertThrows(NXCException.class, () -> session.evaluateCompliancePolicy(definition(3, "fatal", "internal"), null));
         assertEquals(RCC.INVALID_POLICY_DEFINITION, e.getErrorCode());

         assertEquals(2, findPolicy(session).getRevision());
         assertEquals(FindingState.VIOLATION, findFinding(session.getAssessmentFindings(nodeId), nodeId).getState());
         assertEquals(notificationsBefore, policyNotifications.get());

         // Deleted assignment takes node out of scope
         session.deletePolicyAssignment(assignmentId);
         waitForState(session, nodeId, null);
         assertEquals(0, findPolicy(session).getAssignments().size());
         e = assertThrows(NXCException.class, () -> session.deletePolicyAssignment(assignmentId));
         assertEquals(RCC.INVALID_ARGUMENT, e.getErrorCode());

         assertTrue(policyNotifications.get() >= 7, "policy change notifications: " + policyNotifications.get());
         assertTrue(findingNotifications.get() >= 7, "finding change notifications: " + findingNotifications.get());
      }
      finally
      {
         if (findPolicy(session) != null)
            session.deleteCompliancePolicy(POLICY_ID);
      }

      assertNull(findPolicy(session));
      NXCException e = assertThrows(NXCException.class, () -> session.deleteCompliancePolicy(POLICY_ID));
      assertEquals(RCC.INVALID_POLICY_ID, e.getErrorCode());
      e = assertThrows(NXCException.class, () -> session.getCompliancePolicyFindings(POLICY_ID));
      assertEquals(RCC.INVALID_POLICY_ID, e.getErrorCode());
      e = assertThrows(NXCException.class, () -> session.getAssessmentFindings(0x7FFFFFF0L));
      assertEquals(RCC.INVALID_OBJECT_ID, e.getErrorCode());

      session.disconnect();
   }

   /**
    * Firmware platform registry is available to any user
    */
   @Test
   public void testFirmwarePlatforms() throws Exception
   {
      final NXCSession session = connectAndLogin();

      List<FirmwarePlatform> platforms = session.getFirmwarePlatforms();
      assertFalse(platforms.isEmpty());
      FirmwarePlatform junos = null;
      String previousId = "";
      for(FirmwarePlatform p : platforms)
      {
         assertFalse(p.getId().isEmpty());
         assertFalse(p.getName().isEmpty());
         assertTrue(previousId.compareTo(p.getId()) < 0, "platforms are ordered by ID: " + previousId + ", " + p.getId());
         previousId = p.getId();
         if (p.getId().equals("junos"))
            junos = p;
      }
      assertNotNull(junos);
      assertEquals("juniper", junos.getVendor());
      assertEquals("Junos OS", junos.getName());
      assertEquals(FirmwareVersionScheme.JUNOS, junos.getVersionScheme());
      assertEquals(ConfigDialect.JUNOS, junos.getConfigDialect());

      session.disconnect();
   }

   /**
    * User without rights can read list of policies, but cannot change them, cannot see findings of objects
    * without read access, and cannot suppress findings
    */
   @Test
   public void testAccessControl() throws Exception
   {
      final NXCSession admin = connectAndLogin();
      assumeTrue(admin.isServerComponentRegistered("ASSESS"), "ASSESS module is not loaded");

      if (findPolicy(admin) != null)
         admin.deleteCompliancePolicy(POLICY_ID);

      final long nodeId = findOrCreateNode(admin);
      TestHelper.changeCustomAttributes(admin, ATTRIBUTE, "dmz", 0, nodeId);

      User u = TestHelper.findOrCreateUser(admin, USER_NAME, USER_PASSWORD);
      admin.setUserPassword(u.getId(), USER_PASSWORD, null);
      u.setSystemRights(0);
      u.setFlags(u.getFlags() & ~AbstractUserObject.CHANGE_PASSWORD);
      admin.modifyUserDBObject(u, AbstractUserObject.MODIFY_ACCESS_RIGHTS | AbstractUserObject.MODIFY_FLAGS);

      NXCSession user = new NXCSession(TestConstants.SERVER_ADDRESS, TestConstants.SERVER_PORT_CLIENT, true);
      try
      {
         admin.updateCompliancePolicy(new CompliancePolicy(definition(1, "major", "internal")));
         int assignmentId = admin.updatePolicyAssignment(new PolicyAssignment(POLICY_ID, SELECTION));
         AssessmentFinding finding = waitForState(admin, nodeId, FindingState.VIOLATION);

         user.connect(new int[] { ProtocolVersion.INDEX_FULL });
         user.login(USER_NAME, USER_PASSWORD);

         CompliancePolicy policy = findPolicy(user);
         assertNotNull(policy);
         assertEquals(1, policy.getViolationCount());

         NXCException e = assertThrows(NXCException.class, () -> user.updateCompliancePolicy(new CompliancePolicy(definition(2, "major", "internal"))));
         assertEquals(RCC.ACCESS_DENIED, e.getErrorCode());
         e = assertThrows(NXCException.class, () -> user.deleteCompliancePolicy(POLICY_ID));
         assertEquals(RCC.ACCESS_DENIED, e.getErrorCode());
         e = assertThrows(NXCException.class, () -> user.updatePolicyAssignment(new PolicyAssignment(POLICY_ID, SELECTION)));
         assertEquals(RCC.ACCESS_DENIED, e.getErrorCode());
         e = assertThrows(NXCException.class, () -> user.deletePolicyAssignment(assignmentId));
         assertEquals(RCC.ACCESS_DENIED, e.getErrorCode());
         e = assertThrows(NXCException.class, () -> user.evaluateCompliancePolicy(definition(2, "major", "internal"), null));
         assertEquals(RCC.ACCESS_DENIED, e.getErrorCode());
         e = assertThrows(NXCException.class, () -> user.getAssessmentFindings(nodeId));
         assertEquals(RCC.ACCESS_DENIED, e.getErrorCode());
         e = assertThrows(NXCException.class, () -> user.suppressAssessmentFinding(finding, "No access"));
         assertEquals(RCC.ACCESS_DENIED, e.getErrorCode());

         // Findings of objects that are not accessible are left out
         assertNull(findFinding(user.getCompliancePolicyFindings(POLICY_ID), nodeId));
         assertNotNull(findFinding(admin.getCompliancePolicyFindings(POLICY_ID), nodeId));

         assertEquals(1, findPolicy(admin).getRevision());
         assertEquals(FindingState.VIOLATION, findFinding(admin.getAssessmentFindings(nodeId), nodeId).getState());
      }
      finally
      {
         user.disconnect();
         if (findPolicy(admin) != null)
            admin.deleteCompliancePolicy(POLICY_ID);
      }

      admin.disconnect();
   }
}
