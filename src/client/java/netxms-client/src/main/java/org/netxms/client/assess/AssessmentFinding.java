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

import java.util.Date;
import org.netxms.base.NXCPMessage;
import org.netxms.client.constants.Severity;

/**
 * Assessment finding: result of checking an object against single source (compliance policy)
 */
public class AssessmentFinding
{
   private long id;
   private long objectId;
   private int componentIndex;
   private FindingSourceType sourceType;
   private String sourceId;
   private String sourceSubId;
   private FindingResult result;
   private AssessmentReason reason;
   private Severity severity;
   private FindingState state;
   private String evidence;
   private Date firstSeen;
   private Date lastChanged;
   private Date lastEvaluated;
   private boolean suppressionDefined;
   private int suppressedBy;
   private Date suppressionTime;
   private String suppressionComments;

   /**
    * Create finding from NXCP message.
    *
    * @param msg NXCP message
    * @param baseId base field ID
    */
   public AssessmentFinding(NXCPMessage msg, long baseId)
   {
      id = msg.getFieldAsInt64(baseId);
      objectId = msg.getFieldAsInt64(baseId + 1);
      componentIndex = msg.getFieldAsInt32(baseId + 2);
      sourceType = FindingSourceType.getByValue(msg.getFieldAsInt32(baseId + 3));
      sourceId = msg.getFieldAsString(baseId + 4);
      sourceSubId = msg.getFieldAsString(baseId + 5);
      result = FindingResult.getByValue(msg.getFieldAsInt32(baseId + 6));
      reason = AssessmentReason.getByValue(msg.getFieldAsInt32(baseId + 7));
      severity = Severity.getByValue(msg.getFieldAsInt32(baseId + 8));
      state = FindingState.getByValue(msg.getFieldAsInt32(baseId + 9));
      evidence = msg.getFieldAsString(baseId + 10);
      firstSeen = msg.getFieldAsDate(baseId + 11);
      lastChanged = msg.getFieldAsDate(baseId + 12);
      lastEvaluated = msg.getFieldAsDate(baseId + 13);
      suppressionDefined = msg.getFieldAsBoolean(baseId + 14);
      suppressedBy = msg.getFieldAsInt32(baseId + 15);
      suppressionTime = suppressionDefined ? msg.getFieldAsDate(baseId + 16) : null;
      suppressionComments = msg.getFieldAsString(baseId + 17);
   }

   /**
    * @return finding ID
    */
   public long getId()
   {
      return id;
   }

   /**
    * @return ID of assessed object
    */
   public long getObjectId()
   {
      return objectId;
   }

   /**
    * @return index of object's component the finding is for (-1 for object itself)
    */
   public int getComponentIndex()
   {
      return componentIndex;
   }

   /**
    * @return type of finding source
    */
   public FindingSourceType getSourceType()
   {
      return sourceType;
   }

   /**
    * @return ID of finding source (policy ID for compliance policy)
    */
   public String getSourceId()
   {
      return sourceId;
   }

   /**
    * @return ID of element within finding source (empty if not used)
    */
   public String getSourceSubId()
   {
      return sourceSubId;
   }

   /**
    * @return computed result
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
    * @return severity
    */
   public Severity getSeverity()
   {
      return severity;
   }

   /**
    * @return effective state
    */
   public FindingState getState()
   {
      return state;
   }

   /**
    * @return evidence (JSON document with one element for every evaluated condition)
    */
   public String getEvidence()
   {
      return evidence;
   }

   /**
    * @return time when finding was created
    */
   public Date getFirstSeen()
   {
      return firstSeen;
   }

   /**
    * @return time of last change of computed result
    */
   public Date getLastChanged()
   {
      return lastChanged;
   }

   /**
    * @return time of last evaluation
    */
   public Date getLastEvaluated()
   {
      return lastEvaluated;
   }

   /**
    * Check if finding source is marked as false positive for the object. Suppression can be defined for a finding in any
    * state; it changes effective state only when computed result is not "pass".
    *
    * @return true if suppression is defined
    */
   public boolean isSuppressionDefined()
   {
      return suppressionDefined;
   }

   /**
    * @return ID of user that suppressed the finding (0 if suppression is not defined)
    */
   public int getSuppressedBy()
   {
      return suppressedBy;
   }

   /**
    * @return time when finding was suppressed or null
    */
   public Date getSuppressionTime()
   {
      return suppressionTime;
   }

   /**
    * @return comments given when finding was suppressed (empty if suppression is not defined)
    */
   public String getSuppressionComments()
   {
      return suppressionComments;
   }
}
