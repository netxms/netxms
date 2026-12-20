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
package org.netxms.nxmc.modules.assess;

import java.util.ArrayList;
import java.util.List;
import java.util.Map;
import com.google.gson.GsonBuilder;
import com.google.gson.JsonArray;
import com.google.gson.JsonElement;
import com.google.gson.JsonObject;
import com.google.gson.JsonParser;

/**
 * Compliance policy definition as it is presented by rule builder: policy properties and the check as condition
 * model. Elements of the definition that rule builder does not present (tags, applicability other than list of
 * firmware platforms) are preserved.
 */
public class PolicyDefinitionModel
{
   public static final String[] SEVERITY_NAMES = { "normal", "warning", "minor", "major", "critical" };

   public String id = "";
   public int revision = 1;
   public String title = "";
   public String severity = "major";
   public String description = "";
   public String remediation = "";
   public String remediationLinks = "";   // One link per line

   /**
    * True if applicability of the policy is not restricted or is restricted by list of firmware platforms
    */
   public boolean platformListEditable = true;
   public String platforms = "";   // Comma separated list of firmware platform IDs

   public ConditionModel check = new ConditionModel();

   private JsonObject document = new JsonObject();

   /**
    * Parse policy definition. Definition does not have to be valid: missing or malformed elements get default values.
    *
    * @param json policy definition (JSON document)
    * @return model
    * @throws IllegalArgumentException if text is not a JSON object
    */
   public static PolicyDefinitionModel parse(String json)
   {
      JsonElement root;
      try
      {
         root = JsonParser.parseString(json);
      }
      catch(Exception e)
      {
         throw new IllegalArgumentException(e.getMessage(), e);
      }
      if (!root.isJsonObject())
         throw new IllegalArgumentException("not a JSON object");

      PolicyDefinitionModel model = new PolicyDefinitionModel();
      model.document = root.getAsJsonObject();
      model.id = ConditionModel.getString(model.document, "policy_id", "");
      JsonElement rev = model.document.get("rev");
      if ((rev != null) && rev.isJsonPrimitive() && rev.getAsJsonPrimitive().isNumber())
         model.revision = rev.getAsInt();
      model.title = ConditionModel.getString(model.document, "title", "");
      model.severity = ConditionModel.getString(model.document, "severity", "major");
      model.description = ConditionModel.getString(model.document, "description", "");
      JsonElement remediation = model.document.get("remediation");
      if ((remediation != null) && remediation.isJsonObject())
      {
         model.remediation = ConditionModel.getString(remediation.getAsJsonObject(), "summary", "");
         JsonElement links = remediation.getAsJsonObject().get("links");
         if ((links != null) && links.isJsonArray())
         {
            StringBuilder sb = new StringBuilder();
            for(JsonElement e : links.getAsJsonArray())
            {
               if (e.isJsonPrimitive())
               {
                  if (sb.length() > 0)
                     sb.append('\n');
                  sb.append(e.getAsString());
               }
            }
            model.remediationLinks = sb.toString();
         }
      }

      JsonElement appliesTo = model.document.get("applies_to");
      if (appliesTo != null)
      {
         List<String> platformList = getPlatformList(appliesTo);
         model.platformListEditable = (platformList != null);
         if (platformList != null)
            model.platforms = String.join(", ", platformList);
      }

      JsonElement check = model.document.get("check");
      if (check != null)
         model.check = ConditionModel.parse(check);
      return model;
   }

   /**
    * Build policy definition from the model.
    *
    * @return policy definition (JSON document)
    * @throws IllegalArgumentException if custom check is not a valid JSON document
    */
   public String toJson()
   {
      JsonObject doc = document.deepCopy();
      JsonObject result = new JsonObject();

      // Known elements go first in fixed order, other elements of the original document follow
      result.addProperty("policy_id", id.trim());
      result.addProperty("rev", revision);
      result.addProperty("title", title.trim());
      result.addProperty("severity", severity);
      if (!description.trim().isEmpty())
         result.addProperty("description", description.trim());
      JsonElement originalRemediation = doc.get("remediation");
      JsonObject remediationObject = ((originalRemediation != null) && originalRemediation.isJsonObject()) ? originalRemediation.getAsJsonObject() : new JsonObject();
      remediationObject.remove("summary");
      remediationObject.remove("links");
      if (!remediation.trim().isEmpty())
         remediationObject.addProperty("summary", remediation.trim());
      JsonArray links = new JsonArray();
      for(String l : remediationLinks.split("\n"))
         if (!l.trim().isEmpty())
            links.add(l.trim());
      if (links.size() > 0)
         remediationObject.add("links", links);
      if (remediationObject.size() > 0)
         result.add("remediation", remediationObject);

      if (platformListEditable)
      {
         JsonArray list = new JsonArray();
         for(String p : platforms.split("[,\\s]+"))
            if (!p.isEmpty())
               list.add(p);
         if (list.size() > 0)
         {
            JsonObject appliesTo = new JsonObject();
            appliesTo.add("platform", list);
            result.add("applies_to", appliesTo);
         }
      }
      else
      {
         result.add("applies_to", doc.get("applies_to"));
      }

      result.add("check", check.toJson());

      for(String name : new String[] { "policy_id", "rev", "title", "severity", "description", "remediation", "applies_to", "check" })
         doc.remove(name);
      for(Map.Entry<String, JsonElement> e : doc.entrySet())
         result.add(e.getKey(), e.getValue());

      return new GsonBuilder().setPrettyPrinting().disableHtmlEscaping().create().toJson(result);
   }

   /**
    * Get list of platforms from applicability selection that is a single "platform" selector.
    *
    * @param appliesTo applicability selection
    * @return list of platforms or null if selection is anything else
    */
   private static List<String> getPlatformList(JsonElement appliesTo)
   {
      if (!appliesTo.isJsonObject() || (appliesTo.getAsJsonObject().size() != 1))
         return null;
      JsonElement list = appliesTo.getAsJsonObject().get("platform");
      if ((list == null) || !list.isJsonArray())
         return null;
      List<String> platforms = new ArrayList<>();
      for(JsonElement e : list.getAsJsonArray())
      {
         if (!ConditionModel.isString(e) || !e.getAsString().matches("[^,\\s]+"))
            return null;
         platforms.add(e.getAsString());
      }
      return platforms;
   }
}
