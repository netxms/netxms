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
** Runs condition evaluator of the assessment module against assess-conditions.json. The vectors file is taken
** from the first argument, or from test-data/assess-conditions.json under the NetXMS share directory where
** the build installs it.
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
         fw.role = FirmwareRole::MAIN;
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
 * main()
 */
int main(int argc, char *argv[])
{
   InitNetXMSProcess(true);

   char path[MAX_PATH];
   if (argc > 1)
   {
      strlcpy(path, argv[1], MAX_PATH);
   }
   else
   {
      wchar_t shared[MAX_PATH];
      GetNetXMSDirectory(nxDirShare, shared);
      wcslcat(shared, FS_PATH_SEPARATOR L"test-data" FS_PATH_SEPARATOR L"assess-conditions.json", MAX_PATH);
      wchar_to_mb(shared, -1, path, MAX_PATH);
   }

   json_error_t error;
   json_t *root = json_load_file(path, 0, &error);
   if (root == nullptr)
   {
      WriteToTerminalEx(L"Cannot load test vectors from %hs: %hs (line %d)\n", path, error.text, error.line);
      return 1;
   }

   TestEvaluation(root);
   TestInvalidConditions(root);

   json_decref(root);
   return 0;
}
