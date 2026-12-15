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
 * Condition (check of a compliance policy or condition of an advisory rule) as it is presented by condition editor:
 * one rule for the common cases (firmware version, configuration line present or absent, object attribute). Any other
 * condition is kept as JSON text of the condition tree.
 */
public class ConditionModel
{
   /**
    * Type of rule
    */
   public enum RuleType
   {
      FIRMWARE, CONFIG, ATTRIBUTE, CUSTOM
   }

   public static final String[] FIRMWARE_OPERATIONS = { "eq", "ne", "lt", "le", "gt", "ge", "exists", "absent" };
   public static final String[] ATTRIBUTE_OPERATIONS = { "eq", "ne", "regex", "exists", "absent" };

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

   public String customCondition = "{\n}";   // Condition tree as JSON text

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
    * Create model from condition tree. Condition does not have to be valid: condition that cannot be presented as one
    * of the common cases is kept as JSON text.
    *
    * @param condition condition tree
    * @return model
    */
   public static ConditionModel parse(JsonElement condition)
   {
      ConditionModel model = new ConditionModel();
      model.customCondition = new GsonBuilder().setPrettyPrinting().disableHtmlEscaping().create().toJson(condition);
      model.ruleType = RuleType.CUSTOM;
      if (condition.isJsonObject() && (condition.getAsJsonObject().size() == 1))
      {
         Map.Entry<String, JsonElement> leaf = condition.getAsJsonObject().entrySet().iterator().next();
         if (leaf.getValue().isJsonObject())
            model.parseLeaf(leaf.getKey(), leaf.getValue().getAsJsonObject());
      }
      return model;
   }

   /**
    * Take over leaf condition if condition editor can present it without loss.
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
    * Build condition tree from the model.
    *
    * @return condition tree
    * @throws IllegalArgumentException if custom condition is not a valid JSON document
    */
   public JsonElement toJson()
   {
      JsonObject leaf = new JsonObject();
      JsonObject condition = new JsonObject();
      switch(ruleType)
      {
         case FIRMWARE:
            leaf.addProperty("platform", firmwarePlatform.trim());
            leaf.addProperty("op", firmwareOperation);
            if (!isUnaryOperation(firmwareOperation))
               leaf.addProperty("version", firmwareVersion.trim());
            condition.add("firmware", leaf);
            return condition;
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
            condition.add("config", leaf);
            return condition;
         case ATTRIBUTE:
            leaf.addProperty("name", attributeName.trim());
            leaf.addProperty("op", attributeOperation);
            if (!isUnaryOperation(attributeOperation))
               leaf.addProperty("value", attributeValue);
            condition.add("attribute", leaf);
            return condition;
         default:
            try
            {
               return JsonParser.parseString(customCondition);
            }
            catch(Exception e)
            {
               throw new IllegalArgumentException(e.getMessage(), e);
            }
      }
   }

   /**
    * Check if JSON element is a string
    */
   static boolean isString(JsonElement e)
   {
      return e.isJsonPrimitive() && e.getAsJsonPrimitive().isString();
   }

   /**
    * Get string element of JSON object
    */
   static String getString(JsonObject object, String name, String defaultValue)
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
