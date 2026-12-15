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
import java.util.Date;
import java.util.List;
import java.util.Map;
import org.netxms.base.NXCPMessage;
import org.netxms.client.constants.Severity;

/**
 * Assessment finding: result of checking an object against single source (compliance policy, or affects entry of
 * a vulnerability record that matches firmware of the object)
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
   private FindingConfidence confidence;
   private int priority;
   private String platform;
   private List<String> fixedVersions;
   private Vulnerability vulnerability;

   /**
    * Create finding from NXCP message.
    *
    * @param msg NXCP message
    * @param baseId base field ID
    * @param vulnerabilities vulnerabilities that advisory findings in the message refer to, by ID of vulnerability record
    */
   public AssessmentFinding(NXCPMessage msg, long baseId, Map<String, Vulnerability> vulnerabilities)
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
      confidence = FindingConfidence.getByValue(msg.getFieldAsInt32(baseId + 18));
      priority = msg.getFieldAsInt32(baseId + 19);
      platform = msg.getFieldAsString(baseId + 20);
      List<String> list = msg.getFieldAsStringList(baseId + 21);
      fixedVersions = (list != null) ? new ArrayList<>(list) : new ArrayList<>(0);
      vulnerability = (sourceType == FindingSourceType.ADVISORY) ? vulnerabilities.get(sourceId) : null;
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
    * @return ID of finding source (policy ID for compliance policy, ID of vulnerability record for advisory)
    */
   public String getSourceId()
   {
      return sourceId;
   }

   /**
    * @return ID of element within finding source (ID of affects entry of vulnerability record for advisory, empty for policy)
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

   /**
    * @return confidence that the finding applies to the object (always exact for policy findings)
    */
   public FindingConfidence getConfidence()
   {
      return confidence;
   }

   /**
    * Get priority of the finding: sort key where higher value means more urgent finding. Policy findings have priority
    * from 0 to 500 (by severity), advisory findings from 0 to 1000 (by CVSS score, listing as known exploited and exploit
    * prediction score, reduced for lower confidence). Finding with result "pass" has priority 0.
    *
    * @return priority of the finding
    */
   public int getPriority()
   {
      return priority;
   }

   /**
    * @return ID of firmware platform of the affects entry (empty for policy finding)
    */
   public String getPlatform()
   {
      return platform;
   }

   /**
    * @return versions with the fix as given by the source of the affects entry (empty for policy finding)
    */
   public List<String> getFixedVersions()
   {
      return fixedVersions;
   }

   /**
    * @return vulnerability the finding is for, or null for policy finding
    */
   public Vulnerability getVulnerability()
   {
      return vulnerability;
   }
}
