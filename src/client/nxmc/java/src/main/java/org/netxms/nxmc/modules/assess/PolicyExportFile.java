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

import java.io.IOException;
import java.util.ArrayList;
import java.util.List;
import org.netxms.client.assess.CompliancePolicy;
import com.google.gson.Gson;
import com.google.gson.GsonBuilder;
import com.google.gson.JsonArray;
import com.google.gson.JsonElement;
import com.google.gson.JsonObject;
import com.google.gson.JsonParseException;
import com.google.gson.JsonParser;

/**
 * File with exported compliance policies: JSON document with policy definitions in array "policies". Policy state, assignments and
 * findings are not part of the file. Import also accepts an array of policy definitions and a single policy definition.
 */
public final class PolicyExportFile
{
   /**
    * Build file content from policies.
    *
    * @param policies policies to export
    * @return file content
    */
   public static String build(List<CompliancePolicy> policies)
   {
      JsonArray definitions = new JsonArray();
      for(CompliancePolicy p : policies)
         definitions.add(JsonParser.parseString(p.getDefinition()));
      JsonObject root = new JsonObject();
      root.add("policies", definitions);
      Gson gson = new GsonBuilder().setPrettyPrinting().disableHtmlEscaping().create();
      return gson.toJson(root) + "\n";
   }

   /**
    * Read policy definitions from file content. Definitions are checked only for being objects with non-empty string policy ID; everything
    * else is validated by the server on import.
    *
    * @param content file content
    * @return policy definitions in file order
    * @throws IOException if content is not a file with compliance policies
    */
   public static List<String> parse(String content) throws IOException
   {
      JsonElement root;
      try
      {
         root = JsonParser.parseString(content);
      }
      catch(JsonParseException e)
      {
         throw new IOException("file is not a valid JSON document", e);
      }

      JsonArray definitions;
      if (root.isJsonArray())
      {
         definitions = root.getAsJsonArray();
      }
      else if (root.isJsonObject() && root.getAsJsonObject().has("policies"))
      {
         JsonElement e = root.getAsJsonObject().get("policies");
         if (!e.isJsonArray())
            throw new IOException("element \"policies\" is not an array");
         definitions = e.getAsJsonArray();
      }
      else if (root.isJsonObject())
      {
         definitions = new JsonArray();
         definitions.add(root);
      }
      else
      {
         throw new IOException("file does not contain compliance policies");
      }

      Gson gson = new GsonBuilder().disableHtmlEscaping().create();
      List<String> result = new ArrayList<>(definitions.size());
      for(int i = 0; i < definitions.size(); i++)
      {
         JsonElement d = definitions.get(i);
         JsonElement id = d.isJsonObject() ? d.getAsJsonObject().get("policy_id") : null;
         if ((id == null) || !id.isJsonPrimitive() || !id.getAsJsonPrimitive().isString() || id.getAsString().isEmpty())
            throw new IOException("element " + (i + 1) + " is not a policy definition (object with string \"policy_id\" expected)");
         result.add(gson.toJson(d));
      }
      return result;
   }
}
