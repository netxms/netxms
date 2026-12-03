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
import java.util.Arrays;
import java.util.List;
import java.util.Map;
import com.google.gson.GsonBuilder;
import com.google.gson.JsonArray;
import com.google.gson.JsonElement;
import com.google.gson.JsonObject;
import com.google.gson.JsonParser;

/**
 * Compliance policy definition as it is presented by rule builder: policy properties and one rule for the common
 * cases (firmware baseline, configuration line present or absent, object attribute). Any other check is kept as
 * JSON text of the condition tree. Elements of the definition that rule builder does not present (tags, links,
 * applicability other than list of firmware platforms) are preserved.
 */
public class PolicyDefinitionModel
{
   /**
    * Type of rule
    */
   public enum RuleType
   {
      FIRMWARE, CONFIG, ATTRIBUTE, CUSTOM
   }

   public static final String[] SEVERITY_NAMES = { "normal", "warning", "minor", "major", "critical" };
   public static final String[] FIRMWARE_OPERATIONS = { "eq", "ne", "lt", "le", "gt", "ge", "exists", "absent" };
   public static final String[] ATTRIBUTE_OPERATIONS = { "eq", "ne", "regex", "exists", "absent" };

   public String id = "";
   public int revision = 1;
   public String title = "";
   public String severity = "major";
   public String description = "";
   public String remediation = "";

   /**
    * True if applicability of the policy is not restricted or is restricted by list of firmware platforms
    */
   public boolean platformListEditable = true;
   public String platforms = "";   // Comma separated list of firmware platform IDs

   public RuleType ruleType = RuleType.FIRMWARE;

   public String firmwarePlatform = "";
   public String firmwareOperation = "ge";
   public String firmwareVersion = "";

   public String configSource = "running";
   public String configLine = "";
   public boolean configPresent = true;
   public String configBlock = "";   // One regular expression per line, from outermost block to innermost

   public String attributeName = "";
   public String attributeOperation = "eq";
   public String attributeValue = "";

   public String customCheck = "{\n}";   // Condition tree as JSON text

   private JsonObject document = new JsonObject();

   /**
    * Check if operation takes no operand.
    *
    * @param operation operation name
    * @return true if operation takes no operand
    */
   public static boolean isUnaryOperation(String operation)
   {
      return operation.equals("exists") || operation.equals("absent");
   }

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
      model.id = getString(model.document, "policy_id", "");
      JsonElement rev = model.document.get("rev");
      if ((rev != null) && rev.isJsonPrimitive() && rev.getAsJsonPrimitive().isNumber())
         model.revision = rev.getAsInt();
      model.title = getString(model.document, "title", "");
      model.severity = getString(model.document, "severity", "major");
      model.description = getString(model.document, "description", "");
      model.remediation = getString(model.document, "remediation", "");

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
      {
         model.customCheck = new GsonBuilder().setPrettyPrinting().create().toJson(check);
         model.ruleType = RuleType.CUSTOM;
         if (check.isJsonObject() && (check.getAsJsonObject().size() == 1))
         {
            Map.Entry<String, JsonElement> leaf = check.getAsJsonObject().entrySet().iterator().next();
            if (leaf.getValue().isJsonObject())
               model.parseLeaf(leaf.getKey(), leaf.getValue().getAsJsonObject());
         }
      }
      return model;
   }

   /**
    * Take over leaf condition if rule builder can present it without loss.
    *
    * @param type condition type
    * @param leaf condition
    */
   private void parseLeaf(String type, JsonObject leaf)
   {
      if (type.equals("firmware") && hasOnlyStrings(leaf, "platform", "op", "version") &&
          Arrays.asList(FIRMWARE_OPERATIONS).contains(getString(leaf, "op", "")))
      {
         ruleType = RuleType.FIRMWARE;
         firmwarePlatform = getString(leaf, "platform", "");
         firmwareOperation = getString(leaf, "op", "");
         firmwareVersion = getString(leaf, "version", "");
      }
      else if (type.equals("attribute") && hasOnlyStrings(leaf, "name", "op", "value") &&
               Arrays.asList(ATTRIBUTE_OPERATIONS).contains(getString(leaf, "op", "")))
      {
         ruleType = RuleType.ATTRIBUTE;
         attributeName = getString(leaf, "name", "");
         attributeOperation = getString(leaf, "op", "");
         attributeValue = getString(leaf, "value", "");
      }
      else if (type.equals("config"))
      {
         String source = "running";
         String line = null;
         boolean present = true;
         List<String> block = new ArrayList<>();
         for(Map.Entry<String, JsonElement> e : leaf.entrySet())
         {
            JsonElement v = e.getValue();
            switch(e.getKey())
            {
               case "source":
                  if (!isString(v) || (!v.getAsString().equals("running") && !v.getAsString().equals("startup")))
                     return;
                  source = v.getAsString();
                  break;
               case "line":
                  if (!isString(v))
                     return;
                  line = v.getAsString();
                  break;
               case "present":
                  if (!v.isJsonPrimitive() || !v.getAsJsonPrimitive().isBoolean())
                     return;
                  present = v.getAsBoolean();
                  break;
               case "block":
                  if (!v.isJsonArray())
                     return;
                  for(JsonElement b : v.getAsJsonArray())
                  {
                     // Expression with line break cannot be shown as one line of block list
                     if (!isString(b) || b.getAsString().contains("\n") || b.getAsString().isEmpty())
                        return;
                     block.add(b.getAsString());
                  }
                  break;
               default:
                  return;
            }
         }
         if (line == null)
            return;
         ruleType = RuleType.CONFIG;
         configSource = source;
         configLine = line;
         configPresent = present;
         configBlock = String.join("\n", block);
      }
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
      if (!remediation.trim().isEmpty())
         result.addProperty("remediation", remediation.trim());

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

      result.add("check", buildCheck());

      for(String name : new String[] { "policy_id", "rev", "title", "severity", "description", "remediation", "applies_to", "check" })
         doc.remove(name);
      for(Map.Entry<String, JsonElement> e : doc.entrySet())
         result.add(e.getKey(), e.getValue());

      return new GsonBuilder().setPrettyPrinting().disableHtmlEscaping().create().toJson(result);
   }

   /**
    * Build check from rule.
    *
    * @return condition tree
    */
   private JsonElement buildCheck()
   {
      JsonObject leaf = new JsonObject();
      JsonObject check = new JsonObject();
      switch(ruleType)
      {
         case FIRMWARE:
            leaf.addProperty("platform", firmwarePlatform.trim());
            leaf.addProperty("op", firmwareOperation);
            if (!isUnaryOperation(firmwareOperation))
               leaf.addProperty("version", firmwareVersion.trim());
            check.add("firmware", leaf);
            return check;
         case CONFIG:
            leaf.addProperty("source", configSource);
            JsonArray block = new JsonArray();
            for(String b : configBlock.split("\\r?\\n"))
               if (!b.trim().isEmpty())
                  block.add(b.trim());
            if (block.size() > 0)
               leaf.add("block", block);
            leaf.addProperty("line", configLine);
            leaf.addProperty("present", configPresent);
            check.add("config", leaf);
            return check;
         case ATTRIBUTE:
            leaf.addProperty("name", attributeName.trim());
            leaf.addProperty("op", attributeOperation);
            if (!isUnaryOperation(attributeOperation))
               leaf.addProperty("value", attributeValue);
            check.add("attribute", leaf);
            return check;
         default:
            try
            {
               return JsonParser.parseString(customCheck);
            }
            catch(Exception e)
            {
               throw new IllegalArgumentException(e.getMessage(), e);
            }
      }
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
         if (!isString(e) || !e.getAsString().matches("[^,\\s]+"))
            return null;
         platforms.add(e.getAsString());
      }
      return platforms;
   }

   /**
    * Check if JSON element is a string
    */
   private static boolean isString(JsonElement e)
   {
      return e.isJsonPrimitive() && e.getAsJsonPrimitive().isString();
   }

   /**
    * Get string element of JSON object
    */
   private static String getString(JsonObject object, String name, String defaultValue)
   {
      JsonElement e = object.get(name);
      return ((e != null) && isString(e)) ? e.getAsString() : defaultValue;
   }

   /**
    * Check that JSON object has no elements other than given ones and that all of them are strings
    */
   private static boolean hasOnlyStrings(JsonObject object, String... names)
   {
      for(Map.Entry<String, JsonElement> e : object.entrySet())
      {
         if (!Arrays.asList(names).contains(e.getKey()) || !isString(e.getValue()))
            return false;
      }
      return true;
   }
}
