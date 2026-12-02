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
package org.netxms.client.assess;

import java.util.ArrayList;
import java.util.List;
import org.netxms.base.NXCPCodes;
import org.netxms.base.NXCPMessage;

/**
 * Result of compliance policy dry run: evaluation of policy against selection of objects with current data,
 * without storing anything on the server.
 */
public class PolicyDryRunResult
{
   /**
    * Object evaluated by dry run
    */
   public static class Example
   {
      private long objectId;
      private FindingResult result;
      private AssessmentReason reason;
      private String evidence;

      /**
       * Create example from NXCP message.
       *
       * @param msg NXCP message
       * @param baseId base field ID
       */
      protected Example(NXCPMessage msg, long baseId)
      {
         objectId = msg.getFieldAsInt64(baseId);
         result = FindingResult.getByValue(msg.getFieldAsInt32(baseId + 1));
         reason = AssessmentReason.getByValue(msg.getFieldAsInt32(baseId + 2));
         evidence = msg.getFieldAsString(baseId + 3);
      }

      /**
       * @return ID of evaluated object
       */
      public long getObjectId()
      {
         return objectId;
      }

      /**
       * @return evaluation result
       */
      public FindingResult getResult()
      {
         return result;
      }

      /**
       * @return reason for result being unknown
       */
      public AssessmentReason getReason()
      {
         return reason;
      }

      /**
       * @return evidence (JSON document with one element for every evaluated condition)
       */
      public String getEvidence()
      {
         return evidence;
      }
   }

   private int examinedCount;
   private int inScopeCount;
   private int passedCount;
   private int failedCount;
   private int notAssessableCount;
   private int notEvaluatedCount;
   private List<Example> examples;

   /**
    * Create dry run result from NXCP message.
    *
    * @param msg NXCP message
    */
   public PolicyDryRunResult(NXCPMessage msg)
   {
      examinedCount = msg.getFieldAsInt32(NXCPCodes.VID_NUM_OBJECTS);
      inScopeCount = msg.getFieldAsInt32(NXCPCodes.VID_NUM_IN_SCOPE);
      passedCount = msg.getFieldAsInt32(NXCPCodes.VID_NUM_PASSED);
      failedCount = msg.getFieldAsInt32(NXCPCodes.VID_NUM_FAILED);
      notAssessableCount = msg.getFieldAsInt32(NXCPCodes.VID_NUM_NOT_ASSESSABLE);
      notEvaluatedCount = msg.getFieldAsInt32(NXCPCodes.VID_NUM_NOT_EVALUATED);

      int count = msg.getFieldAsInt32(NXCPCodes.VID_NUM_ELEMENTS);
      examples = new ArrayList<>(count);
      long fieldId = NXCPCodes.VID_ELEMENT_LIST_BASE;
      for(int i = 0; i < count; i++, fieldId += 0x10)
         examples.add(new Example(msg, fieldId));
   }

   /**
    * @return number of objects checked for being in scope (nodes accessible by current user)
    */
   public int getExaminedCount()
   {
      return examinedCount;
   }

   /**
    * @return number of objects the policy is applicable to and that match the selection
    */
   public int getInScopeCount()
   {
      return inScopeCount;
   }

   /**
    * @return number of objects that satisfy the policy
    */
   public int getPassedCount()
   {
      return passedCount;
   }

   /**
    * @return number of objects that violate the policy
    */
   public int getFailedCount()
   {
      return failedCount;
   }

   /**
    * @return number of objects that cannot be assessed
    */
   public int getNotAssessableCount()
   {
      return notAssessableCount;
   }

   /**
    * @return number of objects left out because server reached time limit (0 if dry run is complete)
    */
   public int getNotEvaluatedCount()
   {
      return notEvaluatedCount;
   }

   /**
    * @return evaluated objects (server limits number of objects returned for each result)
    */
   public List<Example> getExamples()
   {
      return examples;
   }
}
