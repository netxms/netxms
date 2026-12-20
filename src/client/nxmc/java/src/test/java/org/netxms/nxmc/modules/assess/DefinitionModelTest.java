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

import static org.junit.jupiter.api.Assertions.assertEquals;
import static org.junit.jupiter.api.Assertions.assertFalse;
import static org.junit.jupiter.api.Assertions.assertNull;
import static org.junit.jupiter.api.Assertions.assertThrows;
import static org.junit.jupiter.api.Assertions.assertTrue;
import org.junit.jupiter.api.Test;
import org.netxms.nxmc.modules.assess.ConditionModel.RuleType;
import com.google.gson.JsonElement;
import com.google.gson.JsonParser;

/**
 * Tests for models that rule builders of compliance policies and advisory rules work with
 */
public class DefinitionModelTest
{
   /**
    * Parse condition and build it again
    */
   private static JsonElement roundTrip(String condition)
   {
      return ConditionModel.parse(JsonParser.parseString(condition)).toJson();
   }

   /**
    * Check that condition is presented as rule of given type and is built again without change
    */
   private static ConditionModel checkCondition(RuleType type, String condition)
   {
      ConditionModel model = ConditionModel.parse(JsonParser.parseString(condition));
      assertEquals(type, model.ruleType);
      assertEquals(JsonParser.parseString(condition), model.toJson());
      return model;
   }

   @Test
   public void testFirmwareCondition()
   {
      ConditionModel model = checkCondition(RuleType.FIRMWARE, "{\"firmware\":{\"platform\":\"junos\",\"op\":\"ge\",\"version\":\"21.4R3\"}}");
      assertEquals("junos", model.firmwarePlatform);
      assertEquals("ge", model.firmwareOperation);
      assertEquals("21.4R3", model.firmwareVersion);

      checkCondition(RuleType.FIRMWARE, "{\"firmware\":{\"platform\":\"junos\",\"op\":\"exists\"}}");

      // Operation or element that the editor does not present
      checkCondition(RuleType.CUSTOM, "{\"firmware\":{\"platform\":\"junos\",\"op\":\"in\",\"version\":\"21.4R3\"}}");
      checkCondition(RuleType.CUSTOM, "{\"firmware\":{\"platform\":\"junos\",\"op\":\"ge\",\"version\":\"21.4R3\",\"component\":1}}");
   }

   @Test
   public void testAttributeCondition()
   {
      ConditionModel model = checkCondition(RuleType.ATTRIBUTE, "{\"attribute\":{\"name\":\"customAttribute:Feature\",\"op\":\"regex\",\"value\":\"^on$\"}}");
      assertEquals("customAttribute:Feature", model.attributeName);
      assertEquals("regex", model.attributeOperation);
      assertEquals("^on$", model.attributeValue);

      checkCondition(RuleType.ATTRIBUTE, "{\"attribute\":{\"name\":\"productCode\",\"op\":\"absent\"}}");
      checkCondition(RuleType.CUSTOM, "{\"attribute\":{\"name\":\"productCode\",\"op\":\"eq\",\"value\":5}}");
   }

   @Test
   public void testConfigCondition()
   {
      ConditionModel model = checkCondition(RuleType.CONFIG,
            "{\"config\":{\"source\":\"startup\",\"block\":[\"^interfaces \\\\{$\",\"^ge-0/0/0 \\\\{$\"],\"line\":\"^disable;$\",\"present\":false}}");
      assertEquals("startup", model.configSource);
      assertEquals("^disable;$", model.configLine);
      assertFalse(model.configPresent);
      assertEquals("^interfaces \\{$\n^ge-0/0/0 \\{$", model.configBlock);

      // Defaults are written out when condition is built
      model = ConditionModel.parse(JsonParser.parseString("{\"config\":{\"line\":\"^set system services web-management\"}}"));
      assertEquals(RuleType.CONFIG, model.ruleType);
      assertEquals("running", model.configSource);
      assertTrue(model.configPresent);
      assertEquals(JsonParser.parseString("{\"config\":{\"source\":\"running\",\"line\":\"^set system services web-management\",\"present\":true}}"), model.toJson());

      // What the editor cannot present without loss stays as it is
      checkCondition(RuleType.CUSTOM, "{\"config\":{\"source\":\"candidate\",\"line\":\"x\"}}");
      checkCondition(RuleType.CUSTOM, "{\"config\":{\"line\":\"x\",\"count\":2}}");
      checkCondition(RuleType.CUSTOM, "{\"config\":{\"block\":[\"a\"]}}");
      checkCondition(RuleType.CUSTOM, "{\"config\":{\"line\":\"x\",\"block\":[\"a\\nb\"]}}");
   }

   @Test
   public void testCustomCondition()
   {
      String condition = "{\"all\":[{\"nxsl\":\"Check-Feature\"},{\"not\":{\"attribute\":{\"name\":\"productCode\",\"op\":\"exists\"}}}]}";
      assertEquals(JsonParser.parseString(condition), roundTrip(condition));
      checkCondition(RuleType.CUSTOM, "{\"nxsl\":\"Check-Feature\"}");
      checkCondition(RuleType.CUSTOM, "{\"firmware\":{\"platform\":\"junos\",\"op\":\"ge\",\"version\":\"1\"},\"attribute\":{\"name\":\"a\",\"op\":\"exists\"}}");

      // Regular expression is shown as it is written
      ConditionModel model = ConditionModel.parse(JsonParser.parseString("{\"any\":[{\"config\":{\"line\":\"^a=<b>&c$\"}}]}"));
      assertTrue(model.customCondition.contains("^a=<b>&c$"));

      model.customCondition = "{ not a JSON document";
      assertThrows(IllegalArgumentException.class, () -> model.toJson());
   }

   @Test
   public void testAdvisoryRule()
   {
      AdvisoryRuleModel model = AdvisoryRuleModel.parse(
            "{\"rule_id\":\"acme:CVE-2026-1234:a1:jweb\",\"rev\":2,\"vuln\":\"CVE-2026-1234\",\"aid\":\"a1\",\"effect\":\"require\",\"enabled\":false,"
                  + "\"description\":\"Only with J-Web\",\"x-note\":{\"a\":1},\"condition\":{\"config\":{\"line\":\"^set system services web-management\"}}}");
      assertEquals("acme:CVE-2026-1234:a1:jweb", model.id);
      assertEquals(2, model.revision);
      assertEquals("CVE-2026-1234", model.vulnerabilityId);
      assertEquals("a1", model.affectsEntryId);
      assertEquals("Only with J-Web", model.description);
      assertFalse(model.enabled);
      assertEquals(RuleType.CONFIG, model.condition.ruleType);

      model.enabled = true;
      model.revision = 3;
      model.description = "";
      assertEquals(JsonParser.parseString(
            "{\"rule_id\":\"acme:CVE-2026-1234:a1:jweb\",\"rev\":3,\"vuln\":\"CVE-2026-1234\",\"aid\":\"a1\",\"effect\":\"require\",\"enabled\":true,"
                  + "\"condition\":{\"config\":{\"source\":\"running\",\"line\":\"^set system services web-management\",\"present\":true}},\"x-note\":{\"a\":1}}"),
            JsonParser.parseString(model.toJson()));
   }

   @Test
   public void testNewAdvisoryRule()
   {
      AdvisoryRuleModel model = new AdvisoryRuleModel();
      model.id = " local:CVE-2026-1234:a1 ";
      model.vulnerabilityId = "CVE-2026-1234";
      model.affectsEntryId = "a1";
      model.condition.configLine = "^feature on$";
      assertEquals(JsonParser.parseString(
            "{\"rule_id\":\"local:CVE-2026-1234:a1\",\"rev\":1,\"vuln\":\"CVE-2026-1234\",\"aid\":\"a1\",\"effect\":\"require\",\"enabled\":true,"
                  + "\"condition\":{\"config\":{\"source\":\"running\",\"line\":\"^feature on$\",\"present\":true}}}"),
            JsonParser.parseString(model.toJson()));

      // Effect that this version does not know is kept, missing elements get defaults
      model = AdvisoryRuleModel.parse("{\"rule_id\":\"r\",\"effect\":\"exclude\",\"rev\":\"x\",\"enabled\":\"yes\"}");
      assertEquals(1, model.revision);
      assertTrue(model.enabled);
      assertEquals("exclude", JsonParser.parseString(model.toJson()).getAsJsonObject().get("effect").getAsString());

      assertTrue(AdvisoryRuleModel.isValid("{}"));
      assertFalse(AdvisoryRuleModel.isValid("[]"));
      assertFalse(AdvisoryRuleModel.isValid("{ not JSON"));
      assertThrows(IllegalArgumentException.class, () -> AdvisoryRuleModel.parse("[]"));
   }

   @Test
   public void testPolicyDefinition()
   {
      String definition = "{\"policy_id\":\"local.junos-baseline\",\"rev\":4,\"title\":\"Junos baseline\",\"severity\":\"critical\",\"description\":\"d\",\"remediation\":{\"summary\":\"r\",\"links\":[\"https://example.com/a\",\"https://example.com/b\"]},"
            + "\"applies_to\":{\"platform\":[\"junos\",\"junos-evolved\"]},\"check\":{\"firmware\":{\"platform\":\"junos\",\"op\":\"ge\",\"version\":\"21.4R3\"}},\"tags\":[\"baseline\"]}";
      PolicyDefinitionModel model = PolicyDefinitionModel.parse(definition);
      assertEquals("local.junos-baseline", model.id);
      assertEquals(4, model.revision);
      assertEquals("critical", model.severity);
      assertTrue(model.platformListEditable);
      assertEquals("junos, junos-evolved", model.platforms);
      assertEquals(RuleType.FIRMWARE, model.check.ruleType);
      assertEquals("21.4R3", model.check.firmwareVersion);
      assertEquals("r", model.remediation);
      assertEquals("https://example.com/a\nhttps://example.com/b", model.remediationLinks);
      assertEquals(JsonParser.parseString(definition), JsonParser.parseString(model.toJson()));

      // Remediation is left out when it has neither summary nor links
      model.remediation = " ";
      model.remediationLinks = "\n \n";
      assertNull(JsonParser.parseString(model.toJson()).getAsJsonObject().get("remediation"));

      // Applicability that rule builder does not present is preserved
      definition = "{\"policy_id\":\"p\",\"rev\":1,\"title\":\"t\",\"severity\":\"minor\",\"applies_to\":{\"all\":[{\"platform\":[\"junos\"]},{\"capability\":[\"isRouter\"]}]},"
            + "\"check\":{\"any\":[{\"nxsl\":\"A\"},{\"nxsl\":\"B\"}]}}";
      model = PolicyDefinitionModel.parse(definition);
      assertFalse(model.platformListEditable);
      assertEquals(RuleType.CUSTOM, model.check.ruleType);
      assertEquals(JsonParser.parseString(definition), JsonParser.parseString(model.toJson()));

      // New policy starts with rule on firmware version
      assertEquals(RuleType.FIRMWARE, new PolicyDefinitionModel().check.ruleType);
   }
}
