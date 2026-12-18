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
package org.netxms.nxmc.modules.datacollection.dialogs.helpers;

import java.util.List;
import org.netxms.base.NXCPCodes;
import org.netxms.base.NXCPMessage;
import org.netxms.client.datacollection.RetentionPolicy;

/**
 * Bulk DCI update element for retention policy selection (sends ID of selected policy)
 */
public class BulkDciRetentionPolicyElement extends BulkDciUpdateElementUI
{
   private List<RetentionPolicy> policies;

   /**
    * Create element.
    *
    * @param name field name
    * @param possibleValues drop-down values: "No change" followed by one entry per policy
    * @param policies retention policies in drop-down order
    * @param callback callback that returns if field is editable
    */
   public BulkDciRetentionPolicyElement(String name, String[] possibleValues, List<RetentionPolicy> policies, EditModeSelector callback)
   {
      super(name, NXCPCodes.VID_RETENTION_POLICY_ID, possibleValues, callback);
      this.policies = policies;
   }

   /**
    * @see org.netxms.client.datacollection.BulkDciUpdateElement#setField(org.netxms.base.NXCPMessage)
    */
   @Override
   public void setField(NXCPMessage msg)
   {
      if (isModified())
         msg.setFieldInt32(NXCPCodes.VID_RETENTION_POLICY_ID, policies.get(getSelectionValue()).getId());
   }
}
