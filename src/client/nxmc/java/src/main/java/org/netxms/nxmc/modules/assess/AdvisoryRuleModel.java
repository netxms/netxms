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

import java.util.Map;
import com.google.gson.GsonBuilder;
import com.google.gson.JsonElement;
import com.google.gson.JsonObject;
import com.google.gson.JsonParser;

/**
 * Advisory rule definition as it is presented by rule editor: rule properties and the condition as condition model.
 * Elements of the definition that rule editor does not present are preserved.
 */
public class AdvisoryRuleModel
{
   public String id = "";
   public int revision = 1;
   public String vulnerabilityId = "";
   public String affectsEntryId = "";
   public String description = "";
   public boolean enabled = true;
   public ConditionModel condition = new ConditionModel();

   private JsonObject document = new JsonObject();

   /**
    * Create model of new rule. Condition of new rule is a line in device configuration, as most rules tell if the
    * vulnerable feature is turned on.
    */
   public AdvisoryRuleModel()
   {
      condition.ruleType = ConditionModel.RuleType.CONFIG;
   }

   /**
    * Check if text can be parsed as rule definition.
    *
    * @param json rule definition
    * @return true if text is a JSON object
    */
   public static boolean isValid(String json)
   {
      try
      {
         return JsonParser.parseString(json).isJsonObject();
      }
      catch(Exception e)
      {
         return false;
      }
   }

   /**
    * Parse rule definition. Definition does not have to be valid: missing or malformed elements get default values.
    *
    * @param json rule definition (JSON document)
    * @return model
    * @throws IllegalArgumentException if text is not a JSON object
    */
   public static AdvisoryRuleModel parse(String json)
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

      AdvisoryRuleModel model = new AdvisoryRuleModel();
      model.document = root.getAsJsonObject();
      model.id = ConditionModel.getString(model.document, "rule_id", "");
      JsonElement rev = model.document.get("rev");
      if ((rev != null) && rev.isJsonPrimitive() && rev.getAsJsonPrimitive().isNumber())
         model.revision = rev.getAsInt();
      model.vulnerabilityId = ConditionModel.getString(model.document, "vuln", "");
      model.affectsEntryId = ConditionModel.getString(model.document, "aid", "");
      model.description = ConditionModel.getString(model.document, "description", "");
      JsonElement enabled = model.document.get("enabled");
      if ((enabled != null) && enabled.isJsonPrimitive() && enabled.getAsJsonPrimitive().isBoolean())
         model.enabled = enabled.getAsBoolean();

      JsonElement condition = model.document.get("condition");
      if (condition != null)
         model.condition = ConditionModel.parse(condition);
      return model;
   }

   /**
    * Build rule definition from the model.
    *
    * @return rule definition (JSON document)
    * @throws IllegalArgumentException if custom condition is not a valid JSON document
    */
   public String toJson()
   {
      JsonObject doc = document.deepCopy();
      JsonObject result = new JsonObject();

      // Known elements go first in fixed order, other elements of the original document follow
      result.addProperty("rule_id", id.trim());
      result.addProperty("rev", revision);
      result.addProperty("vuln", vulnerabilityId.trim());
      result.addProperty("aid", affectsEntryId.trim());
      JsonElement effect = doc.get("effect");
      if (effect != null)
         result.add("effect", effect);
      else
         result.addProperty("effect", "require");
      result.addProperty("enabled", enabled);
      if (!description.trim().isEmpty())
         result.addProperty("description", description.trim());
      result.add("condition", condition.toJson());

      for(String name : new String[] { "rule_id", "rev", "vuln", "aid", "effect", "enabled", "description", "condition" })
         doc.remove(name);
      for(Map.Entry<String, JsonElement> e : doc.entrySet())
         result.add(e.getKey(), e.getValue());

      return new GsonBuilder().setPrettyPrinting().disableHtmlEscaping().create().toJson(result);
   }
}
