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

import org.netxms.base.NXCPMessage;

/**
 * Advisory rule: condition that tells if a vulnerability applies to an object that runs affected firmware (feature in
 * use, configuration present). Rule targets one affects entry of a vulnerability record. Rules come with advisory bundle
 * or are defined on the server (local rules); local rule replaces rule of the bundle with the same ID.
 */
public class AdvisoryRule
{
   private String id;
   private AdvisoryRuleOrigin origin;
   private int revision;
   private String vulnerabilityId;
   private String affectsEntryId;
   private boolean enabled;
   private AdvisoryRuleState state;
   private boolean supported;
   private String conditionError;
   private String definition;

   /**
    * Create rule from NXCP message.
    *
    * @param msg NXCP message
    * @param baseId base field ID
    */
   public AdvisoryRule(NXCPMessage msg, long baseId)
   {
      id = msg.getFieldAsString(baseId);
      origin = AdvisoryRuleOrigin.getByValue(msg.getFieldAsInt32(baseId + 1));
      revision = msg.getFieldAsInt32(baseId + 2);
      vulnerabilityId = msg.getFieldAsString(baseId + 3);
      affectsEntryId = msg.getFieldAsString(baseId + 4);
      enabled = msg.getFieldAsBoolean(baseId + 5);
      state = AdvisoryRuleState.getByValue(msg.getFieldAsInt32(baseId + 6));
      supported = msg.getFieldAsBoolean(baseId + 7);
      conditionError = msg.getFieldAsString(baseId + 8);
      definition = msg.getFieldAsString(baseId + 9);
   }

   /**
    * @return rule ID
    */
   public String getId()
   {
      return id;
   }

   /**
    * @return origin of the rule
    */
   public AdvisoryRuleOrigin getOrigin()
   {
      return origin;
   }

   /**
    * @return true if rule is stored on the server (local rule or local copy of bundle rule) and so can be deleted
    */
   public boolean isLocal()
   {
      return origin != AdvisoryRuleOrigin.BUNDLE;
   }

   /**
    * @return revision of the rule
    */
   public int getRevision()
   {
      return revision;
   }

   /**
    * @return ID of vulnerability record the rule targets
    */
   public String getVulnerabilityId()
   {
      return vulnerabilityId;
   }

   /**
    * @return ID of affects entry of vulnerability record the rule targets
    */
   public String getAffectsEntryId()
   {
      return affectsEntryId;
   }

   /**
    * @return true if rule is enabled
    */
   public boolean isEnabled()
   {
      return enabled;
   }

   /**
    * @return state of the rule within the set of rules in use
    */
   public AdvisoryRuleState getState()
   {
      return state;
   }

   /**
    * Check if server can evaluate condition of the rule. Rule with condition that cannot be evaluated (made for newer
    * server version, or bundle rule that uses a script) is kept and gives result "unknown".
    *
    * @return true if server can evaluate condition of the rule
    */
   public boolean isSupported()
   {
      return supported;
   }

   /**
    * @return why condition of the rule cannot be evaluated (empty if it can)
    */
   public String getConditionError()
   {
      return conditionError;
   }

   /**
    * @return rule definition (JSON document)
    */
   public String getDefinition()
   {
      return definition;
   }
}
