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
import org.netxms.client.constants.Severity;
import com.google.gson.JsonElement;
import com.google.gson.JsonObject;
import com.google.gson.JsonParser;

/**
 * Compliance policy: definition (JSON document), state, assignments and number of findings by effective state.
 */
public class CompliancePolicy
{
   private static final String[] SEVERITY_NAMES = { "normal", "warning", "minor", "major", "critical" };

   private String id;
   private boolean enabled;
   private String definition;
   private JsonObject parsedDefinition;
   private List<PolicyAssignment> assignments = new ArrayList<>();
   private int findingCount;
   private int compliantCount;
   private int violationCount;
   private int notAssessableCount;
   private int suppressedCount;

   /**
    * Create new policy from definition. Policy ID is taken from the definition; server validates definition when policy is saved.
    *
    * @param definition policy definition (JSON document)
    */
   public CompliancePolicy(String definition)
   {
      enabled = true;
      setDefinition(definition);
   }

   /**
    * Create policy from NXCP message.
    *
    * @param msg NXCP message
    * @param baseId base field ID
    */
   public CompliancePolicy(NXCPMessage msg, long baseId)
   {
      enabled = msg.getFieldAsBoolean(baseId + 1);
      setDefinition(msg.getFieldAsString(baseId + 2));
      id = msg.getFieldAsString(baseId);
      findingCount = msg.getFieldAsInt32(baseId + 3);
      compliantCount = msg.getFieldAsInt32(baseId + 4);
      violationCount = msg.getFieldAsInt32(baseId + 5);
      notAssessableCount = msg.getFieldAsInt32(baseId + 6);
      suppressedCount = msg.getFieldAsInt32(baseId + 7);
   }

   /**
    * Fill NXCP message with policy data.
    *
    * @param msg NXCP message
    */
   public void fillMessage(NXCPMessage msg)
   {
      msg.setField(NXCPCodes.VID_POLICY_DEFINITION, definition);
      msg.setField(NXCPCodes.VID_ENABLED, enabled);
   }

   /**
    * Get string element of definition.
    *
    * @param name element name
    * @return element value or empty string if definition has no such element
    */
   private String getDefinitionElement(String name)
   {
      JsonElement e = (parsedDefinition != null) ? parsedDefinition.get(name) : null;
      return ((e != null) && e.isJsonPrimitive()) ? e.getAsString() : "";
   }

   /**
    * @return policy ID
    */
   public String getId()
   {
      return id;
   }

   /**
    * @return true if policy is enabled
    */
   public boolean isEnabled()
   {
      return enabled;
   }

   /**
    * @param enabled true if policy is enabled
    */
   public void setEnabled(boolean enabled)
   {
      this.enabled = enabled;
   }

   /**
    * @return policy definition (JSON document)
    */
   public String getDefinition()
   {
      return definition;
   }

   /**
    * Set policy definition. Policy ID is updated from the definition.
    *
    * @param definition policy definition (JSON document)
    */
   public void setDefinition(String definition)
   {
      this.definition = definition;
      try
      {
         JsonElement e = JsonParser.parseString(definition);
         parsedDefinition = e.isJsonObject() ? e.getAsJsonObject() : null;
      }
      catch(Exception e)
      {
         parsedDefinition = null;
      }
      id = getDefinitionElement("policy_id");
   }

   /**
    * @return policy revision from definition (0 if definition has no valid revision)
    */
   public int getRevision()
   {
      try
      {
         return Integer.parseInt(getDefinitionElement("rev"));
      }
      catch(NumberFormatException e)
      {
         return 0;
      }
   }

   /**
    * @return policy title from definition
    */
   public String getTitle()
   {
      return getDefinitionElement("title");
   }

   /**
    * @return policy description from definition
    */
   public String getDescription()
   {
      return getDefinitionElement("description");
   }

   /**
    * Get remediation element of definition.
    *
    * @return remediation element or null if definition has no valid remediation
    */
   private JsonObject getRemediationElement()
   {
      JsonElement e = (parsedDefinition != null) ? parsedDefinition.get("remediation") : null;
      return ((e != null) && e.isJsonObject()) ? e.getAsJsonObject() : null;
   }

   /**
    * @return remediation advice from definition (empty string if not set)
    */
   public String getRemediation()
   {
      JsonObject remediation = getRemediationElement();
      JsonElement e = (remediation != null) ? remediation.get("summary") : null;
      return ((e != null) && e.isJsonPrimitive()) ? e.getAsString() : "";
   }

   /**
    * @return links to remediation information from definition (empty list if not set)
    */
   public List<String> getRemediationLinks()
   {
      List<String> links = new ArrayList<String>();
      JsonObject remediation = getRemediationElement();
      JsonElement e = (remediation != null) ? remediation.get("links") : null;
      if ((e != null) && e.isJsonArray())
      {
         for(JsonElement l : e.getAsJsonArray())
            if (l.isJsonPrimitive())
               links.add(l.getAsString());
      }
      return links;
   }

   /**
    * @return policy severity from definition (UNKNOWN if definition has no valid severity)
    */
   public Severity getSeverity()
   {
      String name = getDefinitionElement("severity");
      for(int i = 0; i < SEVERITY_NAMES.length; i++)
      {
         if (SEVERITY_NAMES[i].equals(name))
            return Severity.getByValue(i);
      }
      return Severity.UNKNOWN;
   }

   /**
    * @return assignments of this policy
    */
   public List<PolicyAssignment> getAssignments()
   {
      return assignments;
   }

   /**
    * @return number of findings (objects in scope of the policy)
    */
   public int getFindingCount()
   {
      return findingCount;
   }

   /**
    * @return number of compliant objects
    */
   public int getCompliantCount()
   {
      return compliantCount;
   }

   /**
    * @return number of objects violating the policy
    */
   public int getViolationCount()
   {
      return violationCount;
   }

   /**
    * @return number of objects that cannot be assessed
    */
   public int getNotAssessableCount()
   {
      return notAssessableCount;
   }

   /**
    * @return number of objects with suppressed finding
    */
   public int getSuppressedCount()
   {
      return suppressedCount;
   }

   /**
    * Get coverage: part of objects in scope of the policy that could be assessed (are either compliant or violating the policy).
    * Objects with suppressed finding are not counted.
    *
    * @return coverage (0 to 1) or -1 if there are no objects to calculate it from
    */
   public double getCoverage()
   {
      int assessed = compliantCount + violationCount;
      int total = assessed + notAssessableCount;
      return (total > 0) ? (double)assessed / (double)total : -1;
   }

   /**
    * Get compliance: part of assessed objects that are compliant. Objects that cannot be assessed and objects with suppressed
    * finding are not counted, so compliance has to be read together with coverage.
    *
    * @return compliance (0 to 1) or -1 if there are no assessed objects
    */
   public double getCompliance()
   {
      int assessed = compliantCount + violationCount;
      return (assessed > 0) ? (double)compliantCount / (double)assessed : -1;
   }
}
