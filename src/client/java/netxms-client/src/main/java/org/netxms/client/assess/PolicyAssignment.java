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

import org.netxms.base.NXCPCodes;
import org.netxms.base.NXCPMessage;
import org.netxms.client.constants.Severity;

/**
 * Assignment of compliance policy: selection of objects where policy is enforced
 */
public class PolicyAssignment
{
   private int id;
   private String policyId;
   private String selection;
   private Severity severityOverride;
   private boolean enabled;
   private int createdBy;

   /**
    * Create new assignment (it will get ID from server when saved).
    *
    * @param policyId ID of compliance policy
    * @param selection selection of objects (JSON document)
    */
   public PolicyAssignment(String policyId, String selection)
   {
      this.id = 0;
      this.policyId = policyId;
      this.selection = selection;
      this.severityOverride = null;
      this.enabled = true;
      this.createdBy = 0;
   }

   /**
    * Create copy of assignment.
    *
    * @param src source assignment
    */
   public PolicyAssignment(PolicyAssignment src)
   {
      id = src.id;
      policyId = src.policyId;
      selection = src.selection;
      severityOverride = src.severityOverride;
      enabled = src.enabled;
      createdBy = src.createdBy;
   }

   /**
    * Create assignment from NXCP message.
    *
    * @param msg NXCP message
    * @param baseId base field ID
    */
   public PolicyAssignment(NXCPMessage msg, long baseId)
   {
      id = msg.getFieldAsInt32(baseId);
      policyId = msg.getFieldAsString(baseId + 1);
      selection = msg.getFieldAsString(baseId + 2);
      int severity = msg.getFieldAsInt32(baseId + 3);
      severityOverride = (severity != -1) ? Severity.getByValue(severity) : null;
      enabled = msg.getFieldAsBoolean(baseId + 4);
      createdBy = msg.getFieldAsInt32(baseId + 5);
   }

   /**
    * Fill NXCP message with assignment data.
    *
    * @param msg NXCP message
    */
   public void fillMessage(NXCPMessage msg)
   {
      msg.setFieldInt32(NXCPCodes.VID_RECORD_ID, id);
      msg.setField(NXCPCodes.VID_POLICY_ID, policyId);
      msg.setField(NXCPCodes.VID_SELECTION, selection);
      msg.setFieldInt32(NXCPCodes.VID_SEVERITY, (severityOverride != null) ? severityOverride.getValue() : -1);
      msg.setField(NXCPCodes.VID_ENABLED, enabled);
   }

   /**
    * @return assignment ID (0 for assignment that is not saved yet)
    */
   public int getId()
   {
      return id;
   }

   /**
    * @param id assignment ID
    */
   public void setId(int id)
   {
      this.id = id;
   }

   /**
    * @return ID of compliance policy
    */
   public String getPolicyId()
   {
      return policyId;
   }

   /**
    * @return selection of objects (JSON document)
    */
   public String getSelection()
   {
      return selection;
   }

   /**
    * @param selection selection of objects (JSON document)
    */
   public void setSelection(String selection)
   {
      this.selection = selection;
   }

   /**
    * @return severity to use instead of severity of the policy or null
    */
   public Severity getSeverityOverride()
   {
      return severityOverride;
   }

   /**
    * @param severityOverride severity to use instead of severity of the policy or null
    */
   public void setSeverityOverride(Severity severityOverride)
   {
      this.severityOverride = severityOverride;
   }

   /**
    * @return true if assignment is enabled
    */
   public boolean isEnabled()
   {
      return enabled;
   }

   /**
    * @param enabled true if assignment is enabled
    */
   public void setEnabled(boolean enabled)
   {
      this.enabled = enabled;
   }

   /**
    * @return ID of user that created this assignment
    */
   public int getCreatedBy()
   {
      return createdBy;
   }
}
