/*
** NetXMS - Network Management System
** Copyright (C) 2026 Raden Solutions
**
** This program is free software; you can redistribute it and/or modify
** it under the terms of the GNU General Public License as published by
** the Free Software Foundation; either version 2 of the License, or
** (at your option) any later version.
**
** This program is distributed in the hope that it will be useful,
** but WITHOUT ANY WARRANTY; without even the implied warranty of
** MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
** GNU General Public License for more details.
**
** You should have received a copy of the GNU General Public License
** along with this program; if not, write to the Free Software
** Foundation, Inc., 675 Mass Ave, Cambridge, MA 02139, USA.
**
** File: test-assess.cpp
**
** Runs condition evaluator and configuration dialect parsers of the assessment module against
** assess-conditions.json and assess-config-dialects.json. Directory with vector files is taken from
** the first argument, or is test-data under the NetXMS share directory where the build installs them.
**
**/

#include <nms_common.h>
#include <nms_util.h>
#include <testtools.h>
#include <netxms-version.h>
#include <evaluator.h>

NETXMS_EXECUTABLE_HEADER(test-assess)

/**
 * Assessment subject defined by test vectors file
 */
class TestSubject : public AssessmentSubject
{
private:
   json_t *m_definition;

public:
   TestSubject(json_t *definition) { m_definition = definition; }

   virtual StructArray<FirmwareInfo> getFirmware() const override
   {
      StructArray<FirmwareInfo> list;
      size_t i;
      json_t *element;
      json_array_foreach(json_object_get(m_definition, "firmware"), i, element)
      {
         FirmwareInfo fw;
         memset(&fw, 0, sizeof(fw));
         fw.role = !strcmp(json_object_get_string_utf8(element, "role", "main"), "main") ? FirmwareRole::MAIN : FirmwareRole::BOOTLOADER;
         fw.componentIndex = json_object_get_int32(element, "componentIndex", -1);
         wcslcpy(fw.platform, json_object_get_string(element, "platform", L""), 64);
         wcslcpy(fw.version, json_object_get_string(element, "version", L""), 64);
         list.add(fw);
      }
      return list;
   }

   virtual AttributeState getAttribute(const wchar_t *name, StringBuffer *value) const override
   {
      char utf8name[256];
      size_t bytes = wchar_to_utf8(name, -1, utf8name, sizeof(utf8name) - 1);
      utf8name[bytes] = 0;

      json_t *v = json_object_get(json_object_get(m_definition, "attributes"), utf8name);
      if (json_is_string(v))
      {
         value->appendUtf8String(json_string_value(v));
         return AttributeState::PRESENT;
      }

      size_t i;
      json_t *element;
      json_array_foreach(json_object_get(m_definition, "unknownAttributes"), i, element)
      {
         if (json_is_string(element) && !strcmp(json_string_value(element), utf8name))
            return AttributeState::UNKNOWN;
      }
      return AttributeState::ABSENT;
   }

   virtual ConfigState getConfiguration(ConfigSource source, ConfigSnapshot *snapshot) const override
   {
      json_t *config = json_object_get(m_definition, "config");
      if (config == nullptr)
         return ConfigState::NO_BACKUP;

      snapshot->backupId = json_object_get_int64(config, "backupId", 0);
      snapshot->timestamp = static_cast<time_t>(json_object_get_int64(config, "timestamp", 0));
      if (json_object_get_boolean(config, "binary", false))
         return ConfigState::BINARY;

      json_t *text = json_object_get(config, (source == ConfigSource::RUNNING) ? "running" : "startup");
      if (!json_is_string(text))
         return ConfigState::NO_BACKUP;
      snapshot->text.appendUtf8String(json_string_value(text));
      return ConfigState::AVAILABLE;
   }

   virtual ScriptOutcome runScript(const wchar_t *name, StringBuffer *errorText) const override
   {
      char utf8name[256];
      size_t bytes = wchar_to_utf8(name, -1, utf8name, sizeof(utf8name) - 1);
      utf8name[bytes] = 0;

      const char *outcome = json_object_get_string_utf8(json_object_get(m_definition, "scripts"), utf8name, "");
      if (!strcmp(outcome, "true"))
         return ScriptOutcome::RETURNED_TRUE;
      if (!strcmp(outcome, "false"))
         return ScriptOutcome::RETURNED_FALSE;
      if (!strcmp(outcome, "null"))
         return ScriptOutcome::NO_RESULT;
      if (!strcmp(outcome, "timeout"))
         return ScriptOutcome::TIMEOUT;
      errorText->append((*outcome != 0) ? L"Script execution error" : L"Script not found");
      return ScriptOutcome::FAILED;
   }

   virtual bool isWithinContainer(uint32_t containerId) const override
   {
      size_t i;
      json_t *element;
      json_array_foreach(json_object_get(m_definition, "containers"), i, element)
      {
         if (json_integer_value(element) == static_cast<json_int_t>(containerId))
            return true;
      }
      return false;
   }
};

/**
 * Report failed vector and terminate
 */
static void FailVector(const wchar_t *section, size_t index, json_t *vector, const wchar_t *message)
{
   char *text = json_dumps(vector, JSON_COMPACT);
   WriteToTerminalEx(L"\x1b[31;1mFAIL\x1b[0m\n   %s vector %d: %s\n   %hs\n", section, static_cast<int>(index), message, text);
   MemFree(text);
   ExitTestProcess();
}

/**
 * Test evaluation of valid conditions
 */
static void TestEvaluation(json_t *root)
{
   StartTest(L"Condition evaluation");

   json_t *subjects = json_object_get(root, "subjects");
   json_t *vectors = json_object_get(root, "evaluation");
   AssertTrue(json_is_object(subjects));
   AssertTrue(json_array_size(vectors) > 0);

   size_t i;
   json_t *vector;
   json_array_foreach(vectors, i, vector)
   {
      json_t *subjectDefinition = json_object_get(subjects, json_object_get_string_utf8(vector, "subject", ""));
      if (subjectDefinition == nullptr)
         FailVector(L"Evaluation", i, vector, L"unknown subject");

      StringBuffer error;
      AssessmentCondition *condition = AssessmentCondition::parse(json_object_get(vector, "condition"), &error);
      if (condition == nullptr)
         FailVector(L"Evaluation", i, vector, StringBuffer(L"condition rejected: ").append(error));

      TestSubject subject(subjectDefinition);
      json_t *evidence = json_array();
      ConditionOutcome outcome = condition->evaluate(subject, evidence);
      delete condition;

      const char *expectedResult = json_object_get_string_utf8(vector, "result", "");
      if (strcmp(ConditionResultName(outcome.result), expectedResult) != 0)
         FailVector(L"Evaluation", i, vector, StringBuffer(L"result is ").appendUtf8String(ConditionResultName(outcome.result)));

      const char *expectedReason = json_object_get_string_utf8(vector, "reason", "none");
      if (strcmp(AssessmentReasonName(outcome.reason), expectedReason) != 0)
         FailVector(L"Evaluation", i, vector, StringBuffer(L"reason is ").appendUtf8String(AssessmentReasonName(outcome.reason)));

      json_t *expectedEvidence = json_object_get(vector, "evidence");
      if ((expectedEvidence != nullptr) && !json_equal(expectedEvidence, evidence))
      {
         char *text = json_dumps(evidence, JSON_COMPACT);
         StringBuffer message(L"evidence is ");
         message.appendUtf8String(text);
         MemFree(text);
         FailVector(L"Evaluation", i, vector, message);
      }
      if (json_array_size(evidence) == 0)
         FailVector(L"Evaluation", i, vector, L"no evidence recorded");
      json_decref(evidence);
   }

   EndTest();
}

/**
 * Test rejection of invalid conditions
 */
static void TestInvalidConditions(json_t *root)
{
   StartTest(L"Rejection of invalid conditions");

   json_t *vectors = json_object_get(root, "invalid");
   AssertTrue(json_array_size(vectors) > 0);

   size_t i;
   json_t *vector;
   json_array_foreach(vectors, i, vector)
   {
      StringBuffer error;
      AssessmentCondition *condition = AssessmentCondition::parse(json_object_get(vector, "condition"), &error);
      if (condition != nullptr)
         FailVector(L"Invalid condition", i, vector, L"condition accepted");
      if (error.isEmpty())
         FailVector(L"Invalid condition", i, vector, L"no error message");
   }

   EndTest();
}

/**
 * Test selections and policy definitions
 */
static void TestPolicies(json_t *root)
{
   StartTest(L"Selections");

   json_t *subjects = json_object_get(root, "subjects");
   json_t *vectors = json_object_get(root, "selection");
   AssertTrue(json_array_size(vectors) > 0);

   size_t i;
   json_t *vector;
   json_array_foreach(vectors, i, vector)
   {
      json_t *subjectDefinition = json_object_get(subjects, json_object_get_string_utf8(vector, "subject", ""));
      if (subjectDefinition == nullptr)
         FailVector(L"Selection", i, vector, L"unknown subject");

      StringBuffer error;
      AssessmentSelection *selection = AssessmentSelection::parse(json_object_get(vector, "selection"), &error);
      if (selection == nullptr)
         FailVector(L"Selection", i, vector, StringBuffer(L"selection rejected: ").append(error));
      bool result = selection->matches(TestSubject(subjectDefinition));
      delete selection;
      if (result != json_is_true(json_object_get(vector, "result")))
         FailVector(L"Selection", i, vector, result ? L"object selected" : L"object not selected");
   }

   vectors = json_object_get(root, "invalidSelection");
   AssertTrue(json_array_size(vectors) > 0);
   json_array_foreach(vectors, i, vector)
   {
      StringBuffer error;
      AssessmentSelection *selection = AssessmentSelection::parse(json_object_get(vector, "selection"), &error);
      if (selection != nullptr)
         FailVector(L"Invalid selection", i, vector, L"selection accepted");
      if (error.isEmpty())
         FailVector(L"Invalid selection", i, vector, L"no error message");
   }

   EndTest();

   StartTest(L"Policy definitions");

   vectors = json_object_get(root, "policies");
   AssertTrue(json_array_size(vectors) > 0);
   json_array_foreach(vectors, i, vector)
   {
      StringBuffer error;
      PolicyDefinition *policy = PolicyDefinition::parse(json_object_get(vector, "policy"), &error);
      if (json_is_false(json_object_get(vector, "valid")))
      {
         if (policy != nullptr)
            FailVector(L"Policy", i, vector, L"policy accepted");
         if (error.isEmpty())
            FailVector(L"Policy", i, vector, L"no error message");
         continue;
      }
      if (policy == nullptr)
         FailVector(L"Policy", i, vector, StringBuffer(L"policy rejected: ").append(error));

      json_t *expected;
      const char *subjectName;
      json_object_foreach(json_object_get(vector, "results"), subjectName, expected)
      {
         json_t *subjectDefinition = json_object_get(subjects, subjectName);
         if (subjectDefinition == nullptr)
            FailVector(L"Policy", i, vector, L"unknown subject");
         TestSubject subject(subjectDefinition);
         const char *actual = "not-applicable";
         if (policy->isApplicable(subject))
         {
            json_t *evidence = json_array();
            actual = ConditionResultName(policy->check(subject, evidence).result);
            json_decref(evidence);
         }
         if (strcmp(actual, json_string_value(expected)) != 0)
            FailVector(L"Policy", i, vector, StringBuffer(L"result for subject ").appendUtf8String(subjectName).append(L" is ").appendUtf8String(actual));
      }
      if (strcmp(PolicySeverityName(policy->getSeverity()), json_object_get_string_utf8(json_object_get(vector, "policy"), "severity", "")) != 0)
         FailVector(L"Policy", i, vector, L"wrong severity");
      delete policy;
   }

   EndTest();
}

/**
 * Test configuration dialects
 */
static void TestConfigDialects(json_t *root)
{
   StartTest(L"Configuration dialects");

   static const ConfigDialect dialects[] = { ConfigDialect::NONE, ConfigDialect::INDENT, ConfigDialect::JUNOS, ConfigDialect::ROUTEROS, ConfigDialect::FLAT };

   json_t *vectors = json_object_get(root, "vectors");
   AssertTrue(json_array_size(vectors) > 0);

   size_t i;
   json_t *vector;
   json_array_foreach(vectors, i, vector)
   {
      String dialectName = json_object_get_string(vector, "dialect", L"");
      int dialectIndex = -1;
      for(int j = 0; j < 5; j++)
      {
         if (!wcscmp(ConfigDialectName(dialects[j]), dialectName))
            dialectIndex = j;
      }
      if (dialectIndex == -1)
         FailVector(L"Dialect", i, vector, L"unknown dialect");

      ParsedConfig config;
      ParseDeviceConfiguration(dialects[dialectIndex], json_object_get_string(vector, "config", L""), &config);

      json_t *actual = json_array();
      for(int j = 0; j < config.size(); j++)
      {
         json_t *line = json_object();
         json_object_set_new(line, "text", json_string_w(config.text(j)));
         if (config.parent(j) != -1)
         {
            json_t *block = json_array();
            for(int p = config.parent(j); p != -1; p = config.parent(p))
               json_array_insert_new(block, 0, json_string_w(config.text(p)));
            json_object_set_new(line, "block", block);
         }
         json_array_append_new(actual, line);
      }

      if (!json_equal(actual, json_object_get(vector, "lines")))
      {
         char *text = json_dumps(actual, JSON_COMPACT);
         StringBuffer message(L"parsed as ");
         message.appendUtf8String(text);
         MemFree(text);
         FailVector(L"Dialect", i, vector, message);
      }
      json_decref(actual);
   }

   EndTest();
}

/**
 * Load vector file from given directory
 */
static json_t *LoadVectors(const char *directory, const char *name)
{
   char path[MAX_PATH];
   snprintf(path, MAX_PATH, "%s" FS_PATH_SEPARATOR_A "%s", directory, name);
   json_error_t error;
   json_t *root = json_load_file(path, 0, &error);
   if (root == nullptr)
   {
      WriteToTerminalEx(L"Cannot load test vectors from %hs: %hs (line %d)\n", path, error.text, error.line);
      exit(1);
   }
   return root;
}

/**
 * main()
 */
int main(int argc, char *argv[])
{
   InitNetXMSProcess(true);

   char directory[MAX_PATH];
   if (argc > 1)
   {
      strlcpy(directory, argv[1], MAX_PATH);
   }
   else
   {
      wchar_t shared[MAX_PATH];
      GetNetXMSDirectory(nxDirShare, shared);
      wcslcat(shared, FS_PATH_SEPARATOR L"test-data", MAX_PATH);
      wchar_to_mb(shared, -1, directory, MAX_PATH);
   }

   json_t *root = LoadVectors(directory, "assess-config-dialects.json");
   TestConfigDialects(root);
   json_decref(root);

   root = LoadVectors(directory, "assess-conditions.json");
   TestEvaluation(root);
   TestInvalidConditions(root);
   TestPolicies(root);
   json_decref(root);
   return 0;
}
