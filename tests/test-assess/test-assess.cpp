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
** Runs condition evaluator, configuration dialect parsers, advisory record validation and advisory matching
** of the assessment module against assess-conditions.json, assess-config-dialects.json, assess-advisories.json,
** assess-matching.json, assess-rules.json and assess-enrichment.json, and tests building of advisory dataset. Directory with vector files is taken from
** the first argument, or is test-data under the NetXMS share directory where the build installs them.
**
**/

#include <nms_common.h>
#include <nms_util.h>
#include <testtools.h>
#include <netxms-version.h>
#include <evaluator.h>
#include <advisory.h>
#include <ingest.h>

NETXMS_EXECUTABLE_HEADER(test-assess)

/**
 * Assessment subject defined by test vectors file
 */
class TestSubject : public AssessmentSubject
{
private:
   json_t *m_definition;
   mutable int m_configurationReads;

public:
   TestSubject(json_t *definition)
   {
      m_definition = definition;
      m_configurationReads = 0;
   }

   int getConfigurationReadCount() const { return m_configurationReads; }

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
      m_configurationReads++;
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
      AssessmentCondition *condition = AssessmentCondition::parse(json_object_get(vector, "condition"), true, &error);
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
      AssessmentCondition *condition = AssessmentCondition::parse(json_object_get(vector, "condition"), true, &error);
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

   StartTest(L"Check of referenced firmware platforms");

   vectors = json_object_get(root, "platformChecks");
   AssertTrue(json_array_size(vectors) > 0);
   json_array_foreach(vectors, i, vector)
   {
      StringBuffer error;
      bool parsed, valid = false;
      if (json_object_get(vector, "condition") != nullptr)
      {
         AssessmentCondition *condition = AssessmentCondition::parse(json_object_get(vector, "condition"), true, &error);
         parsed = (condition != nullptr);
         valid = parsed && condition->checkPlatforms(&error);
         delete condition;
      }
      else if (json_object_get(vector, "selection") != nullptr)
      {
         AssessmentSelection *selection = AssessmentSelection::parse(json_object_get(vector, "selection"), &error);
         parsed = (selection != nullptr);
         valid = parsed && selection->checkPlatforms(&error);
         delete selection;
      }
      else
      {
         PolicyDefinition *policy = PolicyDefinition::parse(json_object_get(vector, "policy"), &error);
         parsed = (policy != nullptr);
         valid = parsed && policy->checkPlatforms(&error);
         delete policy;
      }
      if (!parsed)
         FailVector(L"Platform check", i, vector, StringBuffer(L"definition rejected by parser: ").append(error));
      if (valid != json_is_true(json_object_get(vector, "valid")))
         FailVector(L"Platform check", i, vector, valid ? L"check passed" : StringBuffer(L"check failed: ").append(error).cstr());
      if (!valid && error.isEmpty())
         FailVector(L"Platform check", i, vector, L"no error message");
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
 * Test validation of vendors, firmware platforms and vulnerability records
 */
static void TestAdvisoryVectors(json_t *root)
{
   StartTest(L"Advisory vendors, platforms and records");

   AdvisoryDataset dataset;
   size_t i;
   json_t *vector;

   json_t *vectors = json_object_get(root, "vendors");
   AssertTrue(json_array_size(vectors) > 0);
   json_array_foreach(vectors, i, vector)
   {
      StringBuffer error;
      bool accepted = dataset.addVendor(json_object_get(vector, "vendor"), &error);
      if (accepted != json_is_true(json_object_get(vector, "valid")))
         FailVector(L"Vendor", i, vector, accepted ? L"vendor accepted" : StringBuffer(L"vendor rejected: ").append(error).cstr());
      if (!accepted && error.isEmpty())
         FailVector(L"Vendor", i, vector, L"no error message");
   }

   vectors = json_object_get(root, "platforms");
   AssertTrue(json_array_size(vectors) > 0);
   json_array_foreach(vectors, i, vector)
   {
      StringBuffer error;
      json_t *definition = json_object_get(vector, "platform");
      bool accepted = dataset.addPlatform(definition, &error);
      if (accepted != json_is_true(json_object_get(vector, "valid")))
         FailVector(L"Platform", i, vector, accepted ? L"platform accepted" : StringBuffer(L"platform rejected: ").append(error).cstr());
      if (!accepted && error.isEmpty())
         FailVector(L"Platform", i, vector, L"no error message");
      if (accepted)
      {
         const AdvisoryPlatform *platform = dataset.getPlatforms().get(String(json_object_get_string_utf8(definition, "id", ""), "utf8"));
         if ((platform == nullptr) || (platform->enabled != json_is_true(json_object_get(vector, "enabled"))))
            FailVector(L"Platform", i, vector, L"wrong state of platform");
      }
   }

   vectors = json_object_get(root, "records");
   AssertTrue(json_array_size(vectors) > 0);
   json_array_foreach(vectors, i, vector)
   {
      StringBuffer error;
      json_t *definition = json_object_get(vector, "record");
      int recordCount = dataset.getRecords().size();
      bool accepted = dataset.addRecord(definition, &error);
      if (accepted != json_is_true(json_object_get(vector, "valid")))
         FailVector(L"Record", i, vector, accepted ? L"record accepted" : StringBuffer(L"record rejected: ").append(error).cstr());
      if (!accepted)
      {
         if (error.isEmpty())
            FailVector(L"Record", i, vector, L"no error message");
         if (dataset.getRecords().size() != recordCount)
            FailVector(L"Record", i, vector, L"rejected record is in the dataset");
         continue;
      }

      const VulnRecord *record = dataset.findRecord(String(json_object_get_string_utf8(definition, "id", ""), "utf8"));
      if (record == nullptr)
         FailVector(L"Record", i, vector, L"accepted record is not in the dataset");
      if (record->getAffects().size() != json_object_get_int32(vector, "entries", -1))
         FailVector(L"Record", i, vector, L"wrong number of affects entries");
      if (record->getSkippedEntryCount() != json_object_get_int32(vector, "skippedEntries", 0))
         FailVector(L"Record", i, vector, L"wrong number of affects entries left out");
      if (record->getCvssScore() != json_object_get_int32(vector, "cvssScore", -1))
         FailVector(L"Record", i, vector, L"wrong CVSS score");
   }

   EndTest();
}

/**
 * Wrap text of bundle member into byte stream
 */
static void SetContent(ByteStream *stream, const char *text)
{
   stream->clear();
   stream->write(text, strlen(text));
}

/**
 * Test building of advisory dataset from content of bundle members
 */
static void TestAdvisoryDataset()
{
   StartTest(L"Advisory dataset");

   ByteStream vendors(0), platforms(0), records(0);
   SetContent(&vendors,
      "{\"id\":\"juniper\",\"name\":\"Juniper Networks\"}\n"
      "{\"id\":\"acme\",\"name\":\"Acme\"}\n"
      "\n"
      "{\"id\":\"acme\",\"name\":\"Acme again\"}\r\n"
      "{\"id\":\"broken\",\"name\":\n");
   SetContent(&platforms,
      "{\"id\":\"acme-os\",\"vendor\":\"acme\",\"name\":\"Acme OS\",\"scheme\":\"intdot\"}\n"
      "{\"id\":\"acme-future\",\"vendor\":\"acme\",\"name\":\"Acme Future\",\"scheme\":\"calver\"}\n"
      "{\"id\":\"ios\",\"vendor\":\"acme\",\"name\":\"Not that IOS\",\"scheme\":\"intdot\"}\n"
      "{\"id\":\"other-os\",\"vendor\":\"other\",\"name\":\"Other OS\",\"scheme\":\"intdot\"}\n");
   SetContent(&records,
      "{\"id\":\"CVE-2026-0001\",\"rev\":1,\"title\":\"First\",\"description\":\"First line\\nSecond line\",\"sources\":[{\"id\":\"s1\"}],\"cvss\":[{\"vector\":\"CVSS:3.1/AV:N\",\"score\":7.5}],\"affects\":["
         "{\"aid\":\"a1\",\"platform\":\"junos\",\"quality\":\"vendor-cna\",\"source\":\"s1\",\"ranges\":[{\"fixed\":\"21.4R3-S6\"}]},"
         "{\"aid\":\"a2\",\"platform\":\"acme-os\",\"quality\":\"nvd\",\"source\":\"s1\",\"versions\":[\"1.0\",\"1.1\"],\"conditional\":true},"
         "{\"aid\":\"a3\",\"platform\":\"acme-future\",\"quality\":\"nvd\",\"source\":\"s1\",\"versions\":[\"2026.10\"]},"
         "{\"aid\":\"a4\",\"platform\":\"junos\",\"quality\":\"nvd\",\"source\":\"s1\",\"versions\":[\"21.4R1\"],\"target\":\"module\"}]}\n"
      "{\"id\":\"CVE-2026-0002\",\"rev\":2,\"sources\":[{\"id\":\"s1\"}],\"affects\":["
         "{\"aid\":\"a1\",\"platform\":\"junos\",\"status\":\"not_affected\",\"quality\":\"curated\",\"source\":\"s1\",\"ranges\":[{\"introduced\":\"23.2R1\"}],"
            "\"models\":[{\"type\":\"snmp_oid\",\"prefix\":\".1.3.6.1.4.1.2636.1.1.1.2.25\"},{\"type\":\"cip\",\"vendor\":1,\"product_code\":165}]}]}\n"
      "{\"id\":\"CVE-2026-0003\",\"rev\":1,\"sources\":[{\"id\":\"s1\"}],\"withdrawn\":true,\"affects\":["
         "{\"aid\":\"a1\",\"platform\":\"junos\",\"quality\":\"vendor-cna\",\"source\":\"s1\",\"ranges\":[{}]}]}\n"
      "{\"id\":\"CVE-2026-0004\",\"rev\":1,\"sources\":[{\"id\":\"s1\"}],\"affects\":["
         "{\"aid\":\"a1\",\"platform\":\"ios\",\"quality\":\"vendor-csaf\",\"source\":\"s1\",\"ranges\":[{\"fixed\":\"17.9\"}]}]}\n"
      "{\"id\":\"CVE-2026-0005\",\"rev\":1,\"sources\":[{\"id\":\"s1\"}],\"affects\":["
         "{\"aid\":\"a1\",\"platform\":\"other-os\",\"quality\":\"vendor-csaf\",\"source\":\"s1\",\"versions\":[\"1.0\"]}]}\n"
      "this is not JSON\n"
      "{\"id\":\"CVE-2026-0001\",\"rev\":5,\"sources\":[{\"id\":\"s1\"}],\"withdrawn\":true}\n"
      "{\"rev\":1}\n"
      "{\"id\":\"cve-2026-0002\",\"rev\":7,\"sources\":[{\"id\":\"s1\"}],\"withdrawn\":true}\n"
      "{\"id\":\"CVE-2026-0006\",\"rev\":1,\"sources\":[{\"id\":\"s1\"}],\"affects\":["
         "{\"aid\":\"a1\",\"platform\":\"junos\",\"quality\":\"nvd\",\"source\":\"s1\",\"versions\":[\"21.4R1\"]},"
         "{\"aid\":\"A1\",\"platform\":\"junos\",\"quality\":\"nvd\",\"source\":\"s1\",\"versions\":[\"21.4R2\"]}]}");

   AdvisoryImportReport report;
   AdvisoryDataset *dataset = BuildAdvisoryDataset(vendors, platforms, records, &report);
   AssertNotNull(dataset);

   AssertEquals(report.vendors.total, 4);
   AssertEquals(report.vendors.skipped, 2);
   AssertEquals(report.platforms.total, 4);
   AssertEquals(report.platforms.skipped, 1);
   AssertEquals(report.disabledPlatforms, 1);
   AssertEquals(report.records.total, 10);
   AssertEquals(report.records.skipped, 6);
   AssertEquals(report.unsupportedEntries, 1);
   AssertEquals(report.droppedMessages, 0);
   AssertEquals(report.messages.size(), 9);
   AssertEquals(report.messages.get(0), L"vendors.jsonl, line 4: duplicate vendor ID");
   AssertEquals(report.messages.get(1), L"vendors.jsonl, line 5: not a valid JSON document");
   AssertEquals(report.messages.get(2), L"platforms.jsonl, line 4: missing or unknown vendor");
   AssertEquals(report.messages.get(3), L"vulns.jsonl, line 5: record CVE-2026-0005: affects entry a1: missing or unknown platform");
   AssertEquals(report.messages.get(4), L"vulns.jsonl, line 6: not a valid JSON document");
   AssertEquals(report.messages.get(5), L"vulns.jsonl, line 7: record CVE-2026-0001: duplicate record ID");
   AssertEquals(report.messages.get(6), L"vulns.jsonl, line 8: missing or invalid record ID");
   // IDs that differ only in case are duplicates, because database can have case insensitive collation
   AssertEquals(report.messages.get(7), L"vulns.jsonl, line 9: record cve-2026-0002: duplicate record ID");
   AssertEquals(report.messages.get(8), L"vulns.jsonl, line 10: record CVE-2026-0006: duplicate ID of affects entry (A1)");

   AssertEquals(dataset->getVendors().size(), 2);
   AssertEquals(dataset->getPlatforms().size(), 3);
   AssertEquals(dataset->getRecords().size(), 4);
   AssertEquals(dataset->getEntryCount(), 6);

   // Platform defined by the bundle replaces built-in platform with the same ID, so range on "ios" is accepted
   FirmwareVersionScheme scheme;
   bool enabled;
   AssertTrue(dataset->resolvePlatform(L"ios", &scheme, &enabled));
   AssertTrue(scheme == FirmwareVersionScheme::INTDOT);
   AssertTrue(enabled);
   AssertTrue(dataset->resolvePlatform(L"junos", &scheme, &enabled));
   AssertTrue(scheme == FirmwareVersionScheme::JUNOS);
   AssertTrue(dataset->resolvePlatform(L"acme-future", &scheme, &enabled));
   AssertFalse(enabled);
   AssertFalse(dataset->resolvePlatform(L"other-os", &scheme, &enabled));
   AssertNotNull(dataset->findRecord(L"CVE-2026-0004"));
   AssertNotNull(dataset->findRecord(L"CVE-2026-0002"));
   AssertNull(dataset->findRecord(L"cve-2026-0002"));
   AssertNull(dataset->findEntry(L"cve-2026-0002", L"a1"));

   // First record with a given ID is kept
   const VulnRecord *record = dataset->findRecord(L"CVE-2026-0001");
   AssertNotNull(record);
   AssertEquals(record->getRevision(), 1);
   AssertEquals(record->getTitle(), L"First");
   AssertTrue(!strcmp(record->getDescription(), "First line\nSecond line"));
   AssertEquals(record->getCvssScore(), 75);
   AssertEquals(record->getCvssVector(), L"CVSS:3.1/AV:N");
   AssertFalse(record->isWithdrawn());
   AssertEquals(record->getAffects().size(), 3);
   AssertEquals(record->getSkippedEntryCount(), 1);
   const AffectsEntry *entry = record->getAffects().get(1);
   AssertEquals(entry->aid.cstr(), L"a2");
   AssertEquals(entry->platform.cstr(), L"acme-os");
   AssertTrue(entry->quality == AdvisoryQuality::NVD);
   AssertTrue(entry->conditional);
   AssertFalse(entry->notAffected);
   AssertEquals(entry->versions.size(), 2);
   AssertEquals(entry->versions.get(1), L"1.1");
   AssertEquals(record->getAffects().get(0)->ranges.size(), 1);
   AssertEquals(record->getAffects().get(0)->ranges.get(0)->fixed.cstr(), L"21.4R3-S6");
   AssertTrue(record->getAffects().get(0)->ranges.get(0)->introduced.isEmpty());

   record = dataset->findRecord(L"CVE-2026-0002");
   AssertNotNull(record);
   AssertTrue(*record->getDescription() == 0);
   AssertEquals(record->getCvssScore(), -1);
   entry = record->getAffects().get(0);
   AssertTrue(entry->notAffected);
   AssertTrue(entry->quality == AdvisoryQuality::CURATED);
   AssertEquals(entry->models.size(), 2);
   AssertTrue(entry->models.get(0)->type == ModelMatcherType::SNMP_OID);
   AssertEquals(static_cast<uint32_t>(entry->models.get(0)->oidPrefix.length()), 12u);
   AssertTrue(entry->models.get(1)->type == ModelMatcherType::CIP);
   AssertEquals(entry->models.get(1)->cipVendor, 1);
   AssertEquals(entry->models.get(1)->cipDeviceType, -1);
   AssertEquals(entry->models.get(1)->cipProductCode, 165);

   // Index has entries on enabled platforms of records that are not withdrawn
   const StructArray<AffectsReference> *entries = dataset->getEntriesForPlatform(L"junos");
   AssertNotNull(entries);
   AssertEquals(entries->size(), 2);
   AssertEquals(entries->get(0)->record->getId(), L"CVE-2026-0001");
   AssertEquals(entries->get(0)->entry->aid.cstr(), L"a1");
   AssertEquals(entries->get(1)->record->getId(), L"CVE-2026-0002");
   AssertNotNull(dataset->getEntriesForPlatform(L"acme-os"));
   AssertEquals(dataset->getEntriesForPlatform(L"acme-os")->size(), 1);
   AssertEquals(dataset->getEntriesForPlatform(L"ios")->size(), 1);
   AssertNull(dataset->getEntriesForPlatform(L"acme-future"));
   AssertNull(dataset->getEntriesForPlatform(L"routeros"));
   AssertEquals(dataset->getIndexedPlatforms().size(), 3);

   json_t *json = report.toJson();
   AssertEquals(json_object_get_int32(json, "records", 0), 10);
   AssertEquals(json_object_get_int32(json, "recordsSkipped", 0), 6);
   AssertEquals(static_cast<int32_t>(json_array_size(json_object_get(json, "messages"))), 9);
   json_decref(json);
   delete dataset;

   // Only first messages are kept in the report
   StringBuffer manyRecords;
   for(int i = 0; i < 250; i++)
      manyRecords.append(L"{\"id\":\"CVE-2026-9999\"}\n");
   char *text = manyRecords.getUTF8String();
   SetContent(&records, text);
   MemFree(text);
   AdvisoryImportReport longReport;
   dataset = BuildAdvisoryDataset(vendors, platforms, records, &longReport);
   AssertEquals(longReport.records.total, 250);
   AssertEquals(longReport.records.skipped, 250);
   AssertEquals(longReport.messages.size(), 200);
   AssertEquals(longReport.droppedMessages, 53);
   AssertEquals(dataset->getRecords().size(), 0);
   delete dataset;

   // Empty members give empty dataset
   vendors.clear();
   platforms.clear();
   records.clear();
   AdvisoryImportReport emptyReport;
   dataset = BuildAdvisoryDataset(vendors, platforms, records, &emptyReport);
   AssertEquals(emptyReport.records.total, 0);
   AssertEquals(emptyReport.messages.size(), 0);
   AssertEquals(dataset->getRecords().size(), 0);
   delete dataset;

   EndTest();
}

/**
 * Test matching of firmware against affects entries of vulnerability records
 */
static void TestAdvisoryMatching(json_t *root)
{
   StartTest(L"Advisory matching");

   AdvisoryDataset dataset;
   size_t i, j;
   json_t *vector, *element;

   json_array_foreach(json_object_get(root, "vendors"), i, vector)
   {
      StringBuffer error;
      if (!dataset.addVendor(vector, &error))
         FailVector(L"Matching dataset vendor", i, vector, error);
   }
   json_array_foreach(json_object_get(root, "platforms"), i, vector)
   {
      StringBuffer error;
      if (!dataset.addPlatform(vector, &error))
         FailVector(L"Matching dataset platform", i, vector, error);
   }
   json_array_foreach(json_object_get(root, "records"), i, vector)
   {
      StringBuffer error;
      if (!dataset.addRecord(vector, &error))
         FailVector(L"Matching dataset record", i, vector, error);
   }
   AssertTrue(dataset.getRecords().size() > 0);

   static const char *strengthNames[] = { "none", "strong", "weak" };
   json_t *vectors = json_object_get(root, "vectors");
   AssertTrue(json_array_size(vectors) > 0);
   json_array_foreach(vectors, i, vector)
   {
      TestSubject subject(json_object_get(vector, "subject"));
      StructArray<AdvisoryMatch> matches(0, 16);
      MatchAdvisories(dataset, subject, &matches);

      // Actual matches as sorted list of "record/aid/model" strings, restricted to records the vector is about
      json_t *records = json_object_get(vector, "records");
      StringList actual;
      for(int k = 0; k < matches.size(); k++)
      {
         const AdvisoryMatch *m = matches.get(k);
         bool relevant = (json_array_size(records) == 0);
         json_array_foreach(records, j, element)
         {
            if (!wcscmp(String(json_string_value(element), "utf8"), m->record->getId()))
               relevant = true;
         }
         if (!relevant)
            continue;
         StringBuffer text;
         text.appendFormattedString(L"%s/%s/%hs", m->record->getId(), m->entry->aid.cstr(), strengthNames[static_cast<int>(m->modelMatch)]);
         actual.add(text);
      }
      actual.sort(true, true);

      StringList expected;
      json_array_foreach(json_object_get(vector, "matches"), j, element)
      {
         StringBuffer text;
         text.appendFormattedString(L"%hs/%hs/%hs", json_object_get_string_utf8(element, "record", ""), json_object_get_string_utf8(element, "aid", ""),
            json_object_get_string_utf8(element, "model", ""));
         expected.add(text);
      }
      expected.sort(true, true);

      bool same = (actual.size() == expected.size());
      for(int k = 0; same && (k < actual.size()); k++)
         same = !wcscmp(actual.get(k), expected.get(k));
      if (!same)
      {
         StringBuffer message(L"wrong matches:");
         for(int k = 0; k < actual.size(); k++)
            message.append(L" ").append(actual.get(k));
         if (actual.isEmpty())
            message.append(L" none");
         FailVector(L"Matching", i, vector, message);
      }
   }

   EndTest();
}

/**
 * Add record with single affects entry on given platform to dataset
 */
static void AddTestRecord(AdvisoryDataset *dataset, const char *id, int revision, const char *platform, const char *fixed, const char *quality = "vendor-cna",
      const char *models = "", bool withdrawn = false)
{
   char text[1024];
   snprintf(text, sizeof(text), "{\"id\":\"%s\",\"rev\":%d,\"sources\":[{\"id\":\"s1\"}],\"withdrawn\":%s,\"affects\":["
      "{\"aid\":\"a1\",\"platform\":\"%s\",\"quality\":\"%s\",\"source\":\"s1\",\"ranges\":[{\"fixed\":\"%s\"}]%s}]}",
      id, revision, withdrawn ? "true" : "false", platform, quality, fixed, models);
   json_error_t jsonError;
   json_t *json = json_loads(text, 0, &jsonError);
   AssertNotNull(json);
   StringBuffer error;
   AssertTrueEx(dataset->addRecord(json, &error), error.cstr());
   json_decref(json);
}

/**
 * Test what advisory findings are derived from: digests of platforms that tell when advisories for a platform
 * were changed, confidence of a match, severity and priority
 */
static void TestAdvisoryAssessment()
{
   StartTest(L"Advisory platform digests");

   AdvisoryDataset d1, d2, d3, d4, d5, d6;
   AddTestRecord(&d1, "CVE-1", 1, "junos", "21.4R3");
   AddTestRecord(&d1, "CVE-2", 1, "junos", "22.1R1");
   AddTestRecord(&d1, "CVE-3", 1, "routeros", "7.17");

   // Same records added in another order
   AddTestRecord(&d2, "CVE-3", 1, "routeros", "7.17");
   AddTestRecord(&d2, "CVE-2", 1, "junos", "22.1R1");
   AddTestRecord(&d2, "CVE-1", 1, "junos", "21.4R3");

   AssertNotNull(d1.getPlatformDigest(L"junos"));
   AssertNotNull(d1.getPlatformDigest(L"routeros"));
   AssertNull(d1.getPlatformDigest(L"aoscx"));
   AssertTrue(memcmp(d1.getPlatformDigest(L"junos"), d2.getPlatformDigest(L"junos"), SHA256_DIGEST_SIZE) == 0);
   AssertTrue(memcmp(d1.getPlatformDigest(L"routeros"), d2.getPlatformDigest(L"routeros"), SHA256_DIGEST_SIZE) == 0);
   AssertTrue(memcmp(d1.getPlatformDigest(L"junos"), d1.getPlatformDigest(L"routeros"), SHA256_DIGEST_SIZE) != 0);
   StringSet changed;
   d1.getChangedPlatforms(d2, &changed);
   AssertEquals(changed.size(), 0);

   // Record changed (only its revision), record added, platform added
   AddTestRecord(&d3, "CVE-1", 2, "junos", "21.4R3");
   AddTestRecord(&d3, "CVE-2", 1, "junos", "22.1R1");
   AddTestRecord(&d3, "CVE-3", 1, "routeros", "7.17");
   AddTestRecord(&d3, "CVE-4", 1, "aoscx", "10.13");
   d3.getChangedPlatforms(d1, &changed);
   AssertEquals(changed.size(), 2);
   AssertTrue(changed.contains(L"junos"));
   AssertTrue(changed.contains(L"aoscx"));
   changed.clear();
   d1.getChangedPlatforms(d3, &changed);   // the same seen from the other side
   AssertEquals(changed.size(), 2);
   AssertTrue(changed.contains(L"junos"));
   AssertTrue(changed.contains(L"aoscx"));

   // Record removed, record withdrawn (withdrawn record is not matched, so it is a change for its platform)
   AddTestRecord(&d4, "CVE-1", 1, "junos", "21.4R3");
   AddTestRecord(&d4, "CVE-2", 1, "junos", "22.1R1");
   changed.clear();
   d4.getChangedPlatforms(d1, &changed);
   AssertEquals(changed.size(), 1);
   AssertTrue(changed.contains(L"routeros"));

   AddTestRecord(&d5, "CVE-1", 1, "junos", "21.4R3");
   AddTestRecord(&d5, "CVE-2", 1, "junos", "22.1R1");
   AddTestRecord(&d5, "CVE-3", 1, "routeros", "7.17", "vendor-cna", "", true);
   AssertNull(d5.getPlatformDigest(L"routeros"));
   changed.clear();
   d5.getChangedPlatforms(d4, &changed);
   AssertEquals(changed.size(), 0);

   // Empty dataset against dataset with records
   changed.clear();
   d6.getChangedPlatforms(d1, &changed);
   AssertEquals(changed.size(), 2);
   changed.clear();
   d6.getChangedPlatforms(d6, &changed);
   AssertEquals(changed.size(), 0);
   EndTest();

   StartTest(L"Advisory confidence, severity and priority");
   AdvisoryDataset d;
   AddTestRecord(&d, "Q-CURATED", 1, "junos", "21.4R3", "curated");
   AddTestRecord(&d, "Q-CSAF", 1, "junos", "21.4R3", "vendor-csaf");
   AddTestRecord(&d, "Q-CNA", 1, "junos", "21.4R3", "vendor-cna");
   AddTestRecord(&d, "Q-THIRD", 1, "junos", "21.4R3", "third-party-cna");
   AddTestRecord(&d, "Q-NVD", 1, "junos", "21.4R3", "nvd");
   AddTestRecord(&d, "M-STRONG", 1, "junos", "21.4R3", "vendor-cna", ",\"models\":[{\"type\":\"product_code\",\"pattern\":\"EX*\"}]");
   AddTestRecord(&d, "M-WEAK", 1, "junos", "21.4R3", "vendor-cna", ",\"models\":[{\"type\":\"product_name\",\"pattern\":\"EX*\"}]");
   AddTestRecord(&d, "M-WEAK-THIRD", 1, "junos", "21.4R3", "third-party-cna", ",\"models\":[{\"type\":\"product_name\",\"pattern\":\"EX*\"}]");
   AddTestRecord(&d, "M-WEAK-NVD", 1, "junos", "21.4R3", "nvd", ",\"models\":[{\"type\":\"product_name\",\"pattern\":\"EX*\"}]");

   static const struct
   {
      const wchar_t *record;
      bool productCodeKnown;
      AdvisoryConfidence confidence;
   } expected[] =
   {
      { L"Q-CURATED", true, AdvisoryConfidence::EXACT },
      { L"Q-CSAF", true, AdvisoryConfidence::EXACT },
      { L"Q-CNA", true, AdvisoryConfidence::EXACT },
      { L"Q-THIRD", true, AdvisoryConfidence::PROBABLE },
      { L"Q-NVD", true, AdvisoryConfidence::POSSIBLE },
      { L"M-STRONG", true, AdvisoryConfidence::EXACT },
      { L"M-WEAK", true, AdvisoryConfidence::PROBABLE },
      { L"M-WEAK-THIRD", true, AdvisoryConfidence::PROBABLE },
      { L"M-WEAK-NVD", true, AdvisoryConfidence::POSSIBLE }
   };

   json_error_t jsonError;
   json_t *subjectDefinition = json_loads("{\"firmware\":[{\"platform\":\"junos\",\"version\":\"21.4R1\"}],\"attributes\":{\"productCode\":\"EX4300-48T\",\"productName\":\"EX4300\"}}", 0, &jsonError);
   AssertNotNull(subjectDefinition);
   TestSubject subject(subjectDefinition);
   StructArray<AdvisoryMatch> matches(0, 16);
   MatchAdvisories(d, subject, &matches);
   AssertEquals(matches.size(), 9);
   for(size_t i = 0; i < sizeof(expected) / sizeof(expected[0]); i++)
   {
      const AdvisoryMatch *match = nullptr;
      for(int j = 0; j < matches.size(); j++)
         if (!wcscmp(matches.get(j)->record->getId(), expected[i].record))
            match = matches.get(j);
      AssertNotNull(match);
      AssertEquals(static_cast<int32_t>(GetMatchConfidence(*match)), static_cast<int32_t>(expected[i].confidence));
   }
   json_decref(subjectDefinition);

   AssertEquals(AdvisoryConfidenceName(AdvisoryConfidence::EXACT), "exact");
   AssertEquals(AdvisoryConfidenceName(AdvisoryConfidence::PROBABLE), "probable");
   AssertEquals(AdvisoryConfidenceName(AdvisoryConfidence::POSSIBLE), "possible");

   // CVSS score (multiplied by 10) to severity: none, low, medium, high, critical; no score is medium
   AssertEquals(GetAdvisorySeverity(-1), 2);
   AssertEquals(GetAdvisorySeverity(0), 0);
   AssertEquals(GetAdvisorySeverity(1), 1);
   AssertEquals(GetAdvisorySeverity(39), 1);
   AssertEquals(GetAdvisorySeverity(40), 2);
   AssertEquals(GetAdvisorySeverity(69), 2);
   AssertEquals(GetAdvisorySeverity(70), 3);
   AssertEquals(GetAdvisorySeverity(89), 3);
   AssertEquals(GetAdvisorySeverity(90), 4);
   AssertEquals(GetAdvisorySeverity(100), 4);

   AssertEquals(GetAdvisoryPriority(100, AdvisoryConfidence::EXACT, nullptr), 500);
   AssertEquals(GetAdvisoryPriority(98, AdvisoryConfidence::EXACT, nullptr), 490);
   AssertEquals(GetAdvisoryPriority(98, AdvisoryConfidence::PROBABLE, nullptr), 392);
   AssertEquals(GetAdvisoryPriority(98, AdvisoryConfidence::POSSIBLE, nullptr), 245);
   AssertEquals(GetAdvisoryPriority(0, AdvisoryConfidence::EXACT, nullptr), 0);
   AssertEquals(GetAdvisoryPriority(-1, AdvisoryConfidence::EXACT, nullptr), 250);
   AssertEquals(GetAdvisoryPriority(-1, AdvisoryConfidence::POSSIBLE, nullptr), 125);
   AssertTrue(GetAdvisoryPriority(75, AdvisoryConfidence::EXACT, nullptr) > GetAdvisoryPriority(90, AdvisoryConfidence::PROBABLE, nullptr));
   EndTest();
}

/**
 * Test that stored configuration is read once for a subject, whatever number of conditions refer to it
 */
static void TestConfigurationReuse()
{
   StartTest(L"Reading of stored configuration");

   json_error_t jsonError;
   json_t *definition = json_loads("{\"firmware\":[{\"platform\":\"ios\",\"version\":\"15.2(7)E3\"}],\"attributes\":{},"
      "\"config\":{\"backupId\":1,\"timestamp\":1709287200,\"running\":\"hostname sw1\\nip http server\\n\",\"startup\":\"hostname sw1\\n\"}}", 0, &jsonError);
   AssertNotNull(definition);
   json_t *conditionJson = json_loads("{\"all\":[{\"config\":{\"line\":\"^ip http server$\"}},{\"config\":{\"line\":\"^hostname sw1$\"}},"
      "{\"config\":{\"line\":\"^ip http secure-server$\",\"present\":false}}]}", 0, &jsonError);
   AssertNotNull(conditionJson);
   json_t *startupConditionJson = json_loads("{\"config\":{\"source\":\"startup\",\"line\":\"^ip http server$\"}}", 0, &jsonError);
   AssertNotNull(startupConditionJson);

   StringBuffer error;
   AssessmentCondition *condition = AssessmentCondition::parse(conditionJson, false, &error);
   AssertNotNull(condition);
   AssessmentCondition *startupCondition = AssessmentCondition::parse(startupConditionJson, false, &error);
   AssertNotNull(startupCondition);

   TestSubject subject(definition);
   json_t *evidence = json_array();
   AssertTrue(condition->evaluate(subject, evidence).result == ConditionResult::MET);
   AssertEquals(subject.getConfigurationReadCount(), 1);
   AssertTrue(condition->evaluate(subject, evidence).result == ConditionResult::MET);
   AssertEquals(subject.getConfigurationReadCount(), 1);

   // Running and startup configuration are read separately, each once
   AssertTrue(startupCondition->evaluate(subject, evidence).result == ConditionResult::NOT_MET);
   AssertEquals(subject.getConfigurationReadCount(), 2);
   AssertTrue(startupCondition->evaluate(subject, evidence).result == ConditionResult::NOT_MET);
   AssertTrue(condition->evaluate(subject, evidence).result == ConditionResult::MET);
   AssertEquals(subject.getConfigurationReadCount(), 2);
   AssertEquals(static_cast<int>(json_array_size(evidence)), 11);

   // Subject without backup is asked once as well
   json_t *noBackup = json_loads("{\"firmware\":[{\"platform\":\"ios\",\"version\":\"15.2(7)E3\"}],\"attributes\":{}}", 0, &jsonError);
   TestSubject subject2(noBackup);
   ConditionOutcome outcome = condition->evaluate(subject2, evidence);
   AssertTrue((outcome.result == ConditionResult::UNKNOWN) && (outcome.reason == AssessmentReason::NO_BACKUP));
   AssertEquals(subject2.getConfigurationReadCount(), 1);

   json_decref(evidence);
   json_decref(noBackup);
   delete condition;
   delete startupCondition;
   json_decref(conditionJson);
   json_decref(startupConditionJson);
   json_decref(definition);
   EndTest();
}

/**
 * Parse rules listed in test vectors file; all of them have to be valid
 */
static void ParseTestRules(json_t *list, bool local, SharedObjectArray<AdvisoryRule> *rules)
{
   size_t i;
   json_t *element;
   json_array_foreach(list, i, element)
   {
      StringBuffer error;
      AdvisoryRule *rule = AdvisoryRule::parse(element, local ? AdvisoryRuleOrigin::LOCAL : AdvisoryRuleOrigin::BUNDLE, &error);
      if (rule == nullptr)
         FailVector(L"Rule set", i, element, error);
      rules->add(shared_ptr<AdvisoryRule>(rule));
   }
}

/**
 * Create rule for affects entry "a1" of given record from JSON text of its condition
 */
static shared_ptr<AdvisoryRule> CreateTestRule(const char *id, const char *recordId, const char *condition, bool local = false, bool enabled = true)
{
   char text[1024];
   snprintf(text, sizeof(text), "{\"rule_id\":\"%s\",\"rev\":1,\"vuln\":\"%s\",\"aid\":\"a1\",\"effect\":\"require\",\"enabled\":%s,\"condition\":%s}",
      id, recordId, enabled ? "true" : "false", condition);
   json_error_t jsonError;
   json_t *json = json_loads(text, 0, &jsonError);
   AssertNotNull(json);
   StringBuffer error;
   AdvisoryRule *rule = AdvisoryRule::parse(json, local ? AdvisoryRuleOrigin::LOCAL : AdvisoryRuleOrigin::BUNDLE, &error);
   json_decref(json);
   AssertNotNull(rule);
   return shared_ptr<AdvisoryRule>(rule);
}

/**
 * Get platforms with rules that differ between two rule sets as sorted, comma separated list
 */
static String GetChangedRulePlatforms(const AdvisoryRuleSet& s1, const AdvisoryRuleSet& s2)
{
   StringSet changed;
   s1.getChangedPlatforms(s2, &changed);
   StringList list;
   changed.forEach([&list] (const wchar_t *platform) { list.add(platform); return true; });
   list.sort(true, true);
   StringBuffer text;
   for(int i = 0; i < list.size(); i++)
   {
      if (i > 0)
         text.append(L",");
      text.append(list.get(i));
   }
   return text;
}

/**
 * Test advisory rules: validation of rule definitions, rules of a bundle, rule sets, results that rules give
 * to affects entries, and digests that tell when rules for a platform were changed
 */
static void TestAdvisoryRules(json_t *root)
{
   AdvisoryDataset dataset;
   size_t i, j, k;
   json_t *vector, *element, *scenario;

   json_array_foreach(json_object_get(root, "vendors"), i, vector)
   {
      StringBuffer error;
      if (!dataset.addVendor(vector, &error))
         FailVector(L"Rules dataset vendor", i, vector, error);
   }
   json_array_foreach(json_object_get(root, "platforms"), i, vector)
   {
      StringBuffer error;
      if (!dataset.addPlatform(vector, &error))
         FailVector(L"Rules dataset platform", i, vector, error);
   }
   json_array_foreach(json_object_get(root, "records"), i, vector)
   {
      StringBuffer error;
      if (!dataset.addRecord(vector, &error))
         FailVector(L"Rules dataset record", i, vector, error);
   }
   AssertTrue(dataset.getRecords().size() > 0);

   StartTest(L"Advisory rule definitions");
   json_t *vectors = json_object_get(root, "validation");
   AssertTrue(json_array_size(vectors) > 0);
   json_array_foreach(vectors, i, vector)
   {
      StringBuffer error;
      AdvisoryRule *rule = AdvisoryRule::parse(json_object_get(vector, "rule"), json_object_get_boolean(vector, "local", false) ? AdvisoryRuleOrigin::LOCAL : AdvisoryRuleOrigin::BUNDLE, &error);
      if (json_object_get_boolean(vector, "valid", false))
      {
         if (rule == nullptr)
            FailVector(L"Rule validation", i, vector, error);
         if (rule->isSupported() != json_object_get_boolean(vector, "supported", true))
            FailVector(L"Rule validation", i, vector, rule->isSupported() ? L"condition is accepted" : rule->getConditionError());
         if (!rule->isSupported() && (*rule->getConditionError() == 0))
            FailVector(L"Rule validation", i, vector, L"no reason for condition that is not supported");
         if (rule->isLocal() != json_object_get_boolean(vector, "local", false))
            FailVector(L"Rule validation", i, vector, L"wrong origin");
         if (rule->isEnabled() != json_object_get_boolean(json_object_get(vector, "rule"), "enabled", true))
            FailVector(L"Rule validation", i, vector, L"wrong enabled flag");
      }
      else
      {
         if (rule != nullptr)
            FailVector(L"Rule validation", i, vector, L"rule that is not valid was accepted");
         if (error.isEmpty())
            FailVector(L"Rule validation", i, vector, L"no error text");
      }
      delete rule;
   }

   // Local copy of bundle rule is used in place of that rule, but cannot refer to a script
   json_t *scriptRule = json_loads("{\"rule_id\":\"acme:PLAIN:a1:jweb\",\"rev\":1,\"vuln\":\"PLAIN\",\"aid\":\"a1\",\"effect\":\"require\",\"condition\":{\"nxsl\":\"Check-Feature\"}}", 0, nullptr);
   AssertNotNull(scriptRule);
   StringBuffer copyError;
   AdvisoryRule *copy = AdvisoryRule::parse(scriptRule, AdvisoryRuleOrigin::LOCAL_COPY, &copyError);
   json_decref(scriptRule);
   AssertNotNull(copy);
   AssertTrue(copy->isLocal());
   AssertFalse(copy->isSupported());
   delete copy;
   EndTest();

   StartTest(L"Advisory rules of a bundle");
   json_t *import = json_object_get(root, "import");
   ByteStream content(0);
   size_t ruleCount = json_array_size(json_object_get(import, "rules"));
   AssertTrue(ruleCount > 0);
   json_array_foreach(json_object_get(import, "rules"), i, element)
   {
      char *text = json_dumps(element, JSON_COMPACT);
      content.write(text, strlen(text));
      content.write("\n", 1);
      MemFree(text);
   }
   AdvisoryImportReport report;
   SharedObjectArray<AdvisoryRule> imported(0, 16);
   BuildAdvisoryRules(content, String(json_object_get_string_utf8(import, "publisher", ""), "utf8"), dataset, &report, &imported);
   StringBuffer actual, expected, actualUnsupported, expectedUnsupported;
   for(int n = 0; n < imported.size(); n++)
   {
      actual.append(imported.get(n)->getId()).append(L" ");
      if (!imported.get(n)->isSupported())
         actualUnsupported.append(imported.get(n)->getId()).append(L" ");
      AssertFalse(imported.get(n)->isLocal());
   }
   json_array_foreach(json_object_get(import, "accepted"), i, element)
      expected.appendUtf8String(json_string_value(element)).append(L" ");
   json_array_foreach(json_object_get(import, "unsupported"), i, element)
      expectedUnsupported.appendUtf8String(json_string_value(element)).append(L" ");
   AssertEquals(actual.cstr(), expected.cstr());
   AssertEquals(actualUnsupported.cstr(), expectedUnsupported.cstr());
   AssertEquals(report.rules.total, static_cast<int32_t>(ruleCount));
   AssertEquals(report.rules.skipped, static_cast<int32_t>(ruleCount) - imported.size());
   AssertEquals(report.unsupportedRules, static_cast<int32_t>(json_array_size(json_object_get(import, "unsupported"))));
   // One message for every rule that is left out and for every rule that is kept as not supported
   AssertEquals(report.messages.size(), report.rules.skipped + report.unsupportedRules);
   json_t *reportJson = report.toJson();
   AssertEquals(json_object_get_int32(reportJson, "rules", -1), report.rules.total);
   AssertEquals(json_object_get_int32(reportJson, "rulesSkipped", -1), report.rules.skipped);
   AssertEquals(json_object_get_int32(reportJson, "rulesUnsupported", -1), report.unsupportedRules);
   json_decref(reportJson);

   // Empty lines are not rules, line that is not JSON is a rule that is left out
   SetContent(&content, "\n{\"rule_id\":\"acme:x\",\"rev\":1,\"vuln\":\"PLAIN\",\"aid\":\"a1\",\"effect\":\"require\",\"condition\":{\"attribute\":{\"name\":\"productCode\",\"op\":\"eq\",\"value\":\"X\"}}}\n  \nnot json\n"
      "{\"rule_id\":\"acme:X\",\"rev\":1,\"vuln\":\"PLAIN\",\"aid\":\"a1\",\"effect\":\"require\",\"condition\":{\"attribute\":{\"name\":\"productCode\",\"op\":\"eq\",\"value\":\"X\"}}}\n");
   AdvisoryImportReport report2;
   SharedObjectArray<AdvisoryRule> imported2(0, 16);
   BuildAdvisoryRules(content, L"acme", dataset, &report2, &imported2);
   AssertEquals(report2.rules.total, 3);
   AssertEquals(report2.rules.skipped, 2);
   AssertEquals(imported2.size(), 1);
   AssertEquals(report2.messages.size(), 2);
   AssertTrue(wcsstr(report2.messages.get(1), L"rule acme:X: duplicate rule ID") != nullptr);
   EndTest();

   StartTest(L"Advisory rule sets and exposure");
   static const char *stateNames[] = { "active", "disabled", "replaced", "no-target" };
   static const char *resultNames[] = { "pass", "fail", "unknown" };   // By condition result: not met, met, unknown
   int vectorCount = 0;
   json_array_foreach(json_object_get(root, "evaluation"), k, scenario)
   {
      SharedObjectArray<AdvisoryRule> bundleRules(0, 16), localRules(0, 16);
      ParseTestRules(json_object_get(scenario, "bundle"), false, &bundleRules);
      ParseTestRules(json_object_get(scenario, "local"), true, &localRules);
      AdvisoryRuleSet rules(dataset, bundleRules, localRules);
      AssertEquals(rules.getMembers().size(), bundleRules.size() + localRules.size());

      int active = 0;
      for(int n = 0; n < rules.getMembers().size(); n++)
      {
         if (rules.getMembers().get(n)->state == AdvisoryRuleState::ACTIVE)
            active++;
         if (n > 0)
            AssertTrue(wcscmp(rules.getMembers().get(n - 1)->rule->getId(), rules.getMembers().get(n)->rule->getId()) <= 0);
      }
      AssertEquals(rules.getActiveCount(), active);

      json_array_foreach(json_object_get(scenario, "states"), i, vector)
      {
         String id(json_object_get_string_utf8(vector, "rule", ""), "utf8");
         bool local = !strcmp(json_object_get_string_utf8(vector, "origin", ""), "local");
         const AdvisoryRuleSetMember *member = nullptr;
         for(int n = 0; n < rules.getMembers().size(); n++)
         {
            const AdvisoryRuleSetMember *m = rules.getMembers().get(n);
            if (!wcscmp(m->rule->getId(), id) && (m->rule->isLocal() == local))
               member = m;
         }
         if (member == nullptr)
            FailVector(L"Rule state", i, vector, L"rule is not in the rule set");
         if (strcmp(stateNames[static_cast<int>(member->state)], json_object_get_string_utf8(vector, "state", "")))
         {
            StringBuffer message;
            message.appendFormattedString(L"wrong state (%hs)", stateNames[static_cast<int>(member->state)]);
            FailVector(L"Rule state", i, vector, message);
         }
      }

      json_array_foreach(json_object_get(scenario, "vectors"), i, vector)
      {
         vectorCount++;
         TestSubject subject(json_object_get(vector, "subject"));
         String recordId(json_object_get_string_utf8(vector, "record", ""), "utf8");
         String aid(json_object_get_string_utf8(vector, "aid", ""), "utf8");

         StructArray<AdvisoryMatch> matches(0, 16);
         MatchAdvisories(dataset, subject, &matches);
         const AdvisoryMatch *match = nullptr;
         for(int n = 0; n < matches.size(); n++)
         {
            if (!wcscmp(matches.get(n)->record->getId(), recordId) && !wcscmp(matches.get(n)->entry->aid, aid))
               match = matches.get(n);
         }
         if (match == nullptr)
            FailVector(L"Exposure", i, vector, L"affects entry does not match the subject");

         json_t *evidence = json_array();
         AdvisoryConfidence confidence;
         ConditionOutcome outcome = EvaluateExposure(*match, rules, subject, evidence, &confidence);

         StringBuffer got;
         got.appendFormattedString(L"%hs/%hs/%hs", resultNames[static_cast<int>(outcome.result)], AssessmentReasonName(outcome.reason), AdvisoryConfidenceName(confidence));
         StringBuffer want;
         want.appendFormattedString(L"%hs/%hs/%hs", json_object_get_string_utf8(vector, "result", ""), json_object_get_string_utf8(vector, "reason", "none"),
            json_object_get_string_utf8(vector, "confidence", ""));

         // Rules as they appear in evidence: element for the rule, then elements of its condition
         StringBuffer gotRules, wantRules;
         json_array_foreach(evidence, j, element)
         {
            if (!strcmp(json_object_get_string_utf8(element, "type", ""), "rule"))
               gotRules.appendFormattedString(L"%hs=%hs ", json_object_get_string_utf8(element, "rule", ""), json_object_get_string_utf8(element, "result", ""));
         }
         json_t *expectedRules = json_object_get(vector, "rules");
         json_array_foreach(expectedRules, j, element)
            wantRules.appendFormattedString(L"%hs=%hs ", json_object_get_string_utf8(element, "rule", ""), json_object_get_string_utf8(element, "result", ""));
         json_decref(evidence);

         if (!got.equals(want) || ((expectedRules != nullptr) && !gotRules.equals(wantRules)))
         {
            StringBuffer message;
            message.appendFormattedString(L"scenario %d: got %s with rules [ %s]", static_cast<int>(k), got.cstr(), gotRules.cstr());
            FailVector(L"Exposure", i, vector, message);
         }
      }
   }
   AssertTrue(vectorCount > 0);
   EndTest();

   StartTest(L"Advisory rule digests");
   static const char *c1 = "{\"attribute\":{\"name\":\"customAttribute:jweb\",\"op\":\"eq\",\"value\":\"on\"}}";
   static const char *c2 = "{\"attribute\":{\"name\":\"customAttribute:jweb\",\"op\":\"eq\",\"value\":\"off\"}}";
   SharedObjectArray<AdvisoryRule> none(0, 4), b1(0, 4), b1r(0, 4), b2(0, 4), b3(0, 4), b4(0, 4), b5(0, 4), l1(0, 4), l2(0, 4), l3(0, 4);
   b1.add(CreateTestRule("acme:1", "PLAIN", c1));
   b1.add(CreateTestRule("acme:2", "NVD", c1));
   b1.add(CreateTestRule("acme:3", "OTHER-PLATFORM", c1));
   b1r.add(CreateTestRule("acme:3", "OTHER-PLATFORM", c1));
   b1r.add(CreateTestRule("acme:2", "NVD", c1));
   b1r.add(CreateTestRule("acme:1", "PLAIN", c1));
   AdvisoryRuleSet empty, e2(dataset, none, none), s1(dataset, b1, none), s1r(dataset, b1r, none);
   AssertNull(empty.getPlatformDigest(L"junos"));
   AssertNull(e2.getPlatformDigest(L"junos"));
   AssertNull(empty.getRules(L"PLAIN", L"a1"));
   AssertEquals(GetChangedRulePlatforms(empty, e2).cstr(), L"");
   AssertNotNull(s1.getPlatformDigest(L"junos"));
   AssertNotNull(s1.getPlatformDigest(L"acme-os"));
   AssertNull(s1.getPlatformDigest(L"routeros"));
   AssertEquals(GetChangedRulePlatforms(s1, empty).cstr(), L"acme-os,junos");
   AssertEquals(GetChangedRulePlatforms(empty, s1).cstr(), L"acme-os,junos");

   // Order of rules does not matter
   AssertEquals(GetChangedRulePlatforms(s1, s1r).cstr(), L"");
   AssertTrue(memcmp(s1.getPlatformDigest(L"junos"), s1r.getPlatformDigest(L"junos"), SHA256_DIGEST_SIZE) == 0);

   // Condition of a rule changed
   b2.add(CreateTestRule("acme:1", "PLAIN", c2));
   b2.add(CreateTestRule("acme:2", "NVD", c1));
   b2.add(CreateTestRule("acme:3", "OTHER-PLATFORM", c1));
   AdvisoryRuleSet s2(dataset, b2, none);
   AssertEquals(GetChangedRulePlatforms(s2, s1).cstr(), L"junos");

   // Rule removed, rule disabled, rule moved to another entry on the same platform
   b3.add(CreateTestRule("acme:1", "PLAIN", c1));
   b3.add(CreateTestRule("acme:2", "NVD", c1));
   AdvisoryRuleSet s3(dataset, b3, none);
   AssertEquals(GetChangedRulePlatforms(s3, s1).cstr(), L"acme-os");
   AssertNull(s3.getPlatformDigest(L"acme-os"));
   b4.add(CreateTestRule("acme:1", "PLAIN", c1));
   b4.add(CreateTestRule("acme:2", "NVD", c1, false, false));
   b4.add(CreateTestRule("acme:3", "OTHER-PLATFORM", c1));
   AdvisoryRuleSet s4(dataset, b4, none);
   AssertEquals(GetChangedRulePlatforms(s4, s1).cstr(), L"junos");
   b5.add(CreateTestRule("acme:1", "CONDITIONAL", c1));
   b5.add(CreateTestRule("acme:2", "NVD", c1));
   b5.add(CreateTestRule("acme:3", "OTHER-PLATFORM", c1));
   AdvisoryRuleSet s5(dataset, b5, none);
   AssertEquals(GetChangedRulePlatforms(s5, s1).cstr(), L"junos");

   // Local rule that replaces rule of the bundle is a change even when it has the same content: local rule
   // can refer to scripts. Local rule that switches off a rule of the bundle is the same as no rule.
   l1.add(CreateTestRule("acme:3", "OTHER-PLATFORM", c1, true));
   AdvisoryRuleSet s6(dataset, b1, l1);
   AssertEquals(GetChangedRulePlatforms(s6, s1).cstr(), L"acme-os");
   l2.add(CreateTestRule("acme:3", "OTHER-PLATFORM", c1, true, false));
   AdvisoryRuleSet s7(dataset, b1, l2);
   AssertEquals(GetChangedRulePlatforms(s7, s1).cstr(), L"acme-os");
   AssertEquals(GetChangedRulePlatforms(s7, s3).cstr(), L"");

   // Rule without target changes nothing; it takes effect when the dataset gets its target
   l3.add(CreateTestRule("local:1", "FUTURE", c1, true));
   AdvisoryRuleSet s8(dataset, b1, l3);
   AssertEquals(GetChangedRulePlatforms(s8, s1).cstr(), L"");
   AssertEquals(s8.getActiveCount(), 3);
   AdvisoryDataset extended;
   json_array_foreach(json_object_get(root, "vendors"), i, vector)
   {
      StringBuffer error;
      AssertTrue(extended.addVendor(vector, &error));
   }
   json_array_foreach(json_object_get(root, "platforms"), i, vector)
   {
      StringBuffer error;
      AssertTrue(extended.addPlatform(vector, &error));
   }
   json_array_foreach(json_object_get(root, "records"), i, vector)
   {
      StringBuffer error;
      AssertTrue(extended.addRecord(vector, &error));
   }
   AddTestRecord(&extended, "FUTURE", 1, "routeros", "7.17");
   AdvisoryRuleSet s9(extended, b1, l3);
   AssertEquals(GetChangedRulePlatforms(s9, s8).cstr(), L"routeros");
   AssertEquals(s9.getActiveCount(), 4);
   AssertNotNull(s9.getRules(L"FUTURE", L"a1"));
   AssertEquals(s9.getRules(L"FUTURE", L"a1")->size(), 1);
   AssertNull(s9.getRules(L"FUTURE", L"a2"));
   EndTest();
}

/**
 * Test enrichment of vulnerabilities: validation of enrichment records, building of enrichment data from
 * bundle member, and priority of exposures
 */
static void TestEnrichment(json_t *root)
{
   size_t i;
   json_t *vector;

   StartTest(L"Enrichment records");
   json_t *vectors = json_object_get(root, "validation");
   AssertTrue(json_array_size(vectors) > 0);
   json_array_foreach(vectors, i, vector)
   {
      EnrichmentData data;
      StringBuffer error;
      bool accepted = data.add(json_object_get(vector, "record"), &error);
      if (!json_object_get_boolean(vector, "valid", false))
      {
         if (accepted)
            FailVector(L"Enrichment", i, vector, L"record that is not valid was accepted");
         if (error.isEmpty())
            FailVector(L"Enrichment", i, vector, L"no error text");
         AssertEquals(data.size(), 0);
         continue;
      }
      if (!accepted)
         FailVector(L"Enrichment", i, vector, error);

      const VulnEnrichment *e = data.find(String(json_object_get_string_utf8(json_object_get(vector, "record"), "id", ""), "utf8"));
      if (e == nullptr)
         FailVector(L"Enrichment", i, vector, L"enrichment is not found by ID of the record");
      StringBuffer got;
      got.appendFormattedString(L"%s/%s/%s/%s/%d/%d/%s", BooleanToString(e->kev), BooleanToString(e->kevRansomware), FormatAdvisoryDate(e->kevAdded).cstr(),
         FormatAdvisoryDate(e->kevDue).cstr(), e->epssScore, e->epssPercentile, FormatAdvisoryDate(e->epssDate).cstr());
      json_t *expect = json_object_get(vector, "expect");
      StringBuffer want;
      want.appendFormattedString(L"%s/%s/%hs/%hs/%d/%d/%hs", BooleanToString(json_object_get_boolean(expect, "kev", false)), BooleanToString(json_object_get_boolean(expect, "ransomware", false)),
         json_object_get_string_utf8(expect, "kevAdded", "?"), json_object_get_string_utf8(expect, "kevDue", "?"), json_object_get_int32(expect, "epssScore", -2),
         json_object_get_int32(expect, "epssPercentile", -2), json_object_get_string_utf8(expect, "epssDate", "?"));
      if (!got.equals(want))
      {
         StringBuffer message(L"got ");
         message.append(got);
         FailVector(L"Enrichment", i, vector, message);
      }
      AssertEquals(data.getKevCount(), e->kev ? 1 : 0);
   }
   EndTest();

   StartTest(L"Enrichment data");
   ByteStream content(0);
   SetContent(&content,
      "{\"id\":\"CVE-1\",\"kev\":{\"added\":\"2026-07-15\"},\"epss\":{\"score\":0.5}}\n"
      "\n"
      "{\"id\":\"CVE-2\",\"epss\":{\"score\":0.25}}\r\n"
      "{\"id\":\"CVE-3\",\"kev\":{\"added\":\"2026-07-16\",\"ransomware\":true}}\n"
      "{\"id\":\"CVE-2\",\"epss\":{\"score\":0.75}}\n"
      "{\"id\":\"CVE-4\",\"epss\":{\"score\":7}}\n"
      "not json\n"
      "{\"id\":\"CVE-5\"}\n"
      "{\"id\":\"cve-3\",\"epss\":{\"score\":0.5}}");
   AdvisoryImportReport report;
   EnrichmentData *data = BuildEnrichmentData(content, &report);
   AssertNotNull(data);
   AssertEquals(report.enrichment.total, 8);
   AssertEquals(report.enrichment.skipped, 4);
   AssertEquals(report.messages.size(), 4);
   AssertTrue(wcsstr(report.messages.get(3), L"duplicate enrichment of vulnerability cve-3") != nullptr);
   AssertTrue(wcsstr(report.messages.get(0), L"enrichment.jsonl, line 5") != nullptr);
   AssertTrue(wcsstr(report.messages.get(0), L"CVE-2") != nullptr);
   AssertEquals(data->size(), 4);
   AssertEquals(data->getKevCount(), 2);
   AssertNotNull(data->find(L"CVE-2"));
   AssertEquals(data->find(L"CVE-2")->epssScore, 25000);   // First record for the vulnerability is the one used
   AssertNull(data->find(L"CVE-4"));
   AssertNull(data->find(L"cve-1"));
   AssertTrue(data->find(L"CVE-3")->kevRansomware);
   AssertFalse(data->find(L"CVE-1")->kevRansomware);
   json_t *reportJson = report.toJson();
   AssertEquals(json_object_get_int32(reportJson, "enrichment", -1), 8);
   AssertEquals(json_object_get_int32(reportJson, "enrichmentSkipped", -1), 4);
   json_decref(reportJson);

   // What enrichment adds to priority tells if priority of findings has to be updated
   AssertEquals(GetEnrichmentPriority(nullptr), 0);
   AssertEquals(GetEnrichmentPriority(data->find(L"CVE-5")), 0);
   AssertEquals(GetEnrichmentPriority(data->find(L"CVE-1")), 400);
   AssertEquals(GetEnrichmentPriority(data->find(L"CVE-2")), 50);
   AssertEquals(GetEnrichmentPriority(data->find(L"CVE-3")), 300);
   delete data;

   SetContent(&content, "");
   AdvisoryImportReport emptyReport;
   data = BuildEnrichmentData(content, &emptyReport);
   AssertEquals(data->size(), 0);
   AssertEquals(emptyReport.enrichment.total, 0);
   delete data;
   EndTest();

   StartTest(L"Priority of exposures with enrichment");
   vectors = json_object_get(root, "priority");
   AssertTrue(json_array_size(vectors) > 0);
   json_array_foreach(vectors, i, vector)
   {
      json_t *cvss = json_object_get(vector, "cvss");
      int32_t cvssScore = json_is_number(cvss) ? static_cast<int32_t>(json_number_value(cvss) * 10 + 0.5) : -1;

      EnrichmentData enrichmentData;
      json_t *record = json_object();
      json_object_set_new(record, "id", json_string("CVE-TEST"));
      if (json_object_get_boolean(vector, "kev", false))
         json_object_set_new(record, "kev", json_pack("{s:s}", "added", "2026-07-15"));
      if (json_is_number(json_object_get(vector, "epss")))
         json_object_set_new(record, "epss", json_pack("{s:O}", "score", json_object_get(vector, "epss")));
      StringBuffer error;
      if (!enrichmentData.add(record, &error))
         FailVector(L"Priority", i, vector, error);
      json_decref(record);

      const char *confidenceName = json_object_get_string_utf8(vector, "confidence", "");
      AdvisoryConfidence confidence = !strcmp(confidenceName, "exact") ? AdvisoryConfidence::EXACT : (!strcmp(confidenceName, "probable") ? AdvisoryConfidence::PROBABLE : AdvisoryConfidence::POSSIBLE);
      AssertTrue(!strcmp(confidenceName, AdvisoryConfidenceName(confidence)));

      int32_t priority = GetAdvisoryPriority(cvssScore, confidence, enrichmentData.find(L"CVE-TEST"));
      if (priority != json_object_get_int32(vector, "priority", -1))
      {
         StringBuffer message;
         message.appendFormattedString(L"got %d", priority);
         FailVector(L"Priority", i, vector, message);
      }
      // Enrichment that adds nothing gives the same priority as no enrichment
      if (!json_object_get_boolean(vector, "kev", false) && !json_is_number(json_object_get(vector, "epss")) &&
          (GetAdvisoryPriority(cvssScore, confidence, nullptr) != priority))
         FailVector(L"Priority", i, vector, L"priority without enrichment differs");
   }
   EndTest();

   StartTest(L"Exposures reported by individual events");
   VulnEnrichment knownExploited, scoreOnly;
   memset(&knownExploited, 0, sizeof(VulnEnrichment));
   knownExploited.kev = true;
   memset(&scoreOnly, 0, sizeof(VulnEnrichment));
   scoreOnly.epssScore = EPSS_SCALE;

   // Severity at or above the threshold
   AssertTrue(IsReportableExposure(3, AdvisoryConfidence::EXACT, nullptr, 3));
   AssertTrue(IsReportableExposure(4, AdvisoryConfidence::PROBABLE, nullptr, 3));
   AssertFalse(IsReportableExposure(2, AdvisoryConfidence::EXACT, nullptr, 3));
   AssertTrue(IsReportableExposure(0, AdvisoryConfidence::EXACT, nullptr, 0));
   AssertTrue(IsReportableExposure(GetAdvisorySeverity(70), AdvisoryConfidence::EXACT, nullptr, 3));
   AssertFalse(IsReportableExposure(GetAdvisorySeverity(69), AdvisoryConfidence::EXACT, nullptr, 3));
   AssertFalse(IsReportableExposure(GetAdvisorySeverity(-1), AdvisoryConfidence::EXACT, nullptr, 3));
   AssertTrue(IsReportableExposure(GetAdvisorySeverity(-1), AdvisoryConfidence::EXACT, nullptr, 2));

   // Known exploited vulnerability is reported at any severity; high probability of exploitation alone is not enough
   AssertTrue(IsReportableExposure(0, AdvisoryConfidence::EXACT, &knownExploited, 4));
   AssertTrue(IsReportableExposure(1, AdvisoryConfidence::PROBABLE, &knownExploited, 4));
   AssertFalse(IsReportableExposure(2, AdvisoryConfidence::EXACT, &scoreOnly, 3));

   // Threshold above all severities leaves known exploited vulnerabilities only
   AssertFalse(IsReportableExposure(4, AdvisoryConfidence::EXACT, nullptr, EXPOSURE_THRESHOLD_KNOWN_EXPLOITED));
   AssertFalse(IsReportableExposure(4, AdvisoryConfidence::EXACT, &scoreOnly, EXPOSURE_THRESHOLD_KNOWN_EXPLOITED));
   AssertTrue(IsReportableExposure(4, AdvisoryConfidence::EXACT, &knownExploited, EXPOSURE_THRESHOLD_KNOWN_EXPLOITED));

   // Possible exposure is never reported
   AssertFalse(IsReportableExposure(4, AdvisoryConfidence::POSSIBLE, nullptr, 0));
   AssertFalse(IsReportableExposure(4, AdvisoryConfidence::POSSIBLE, &knownExploited, 0));
   EndTest();
}

/**
 * Compare versions and ranges with what a vector expects ("versions" and "ranges" of given object)
 */
static bool CheckVersionSet(const IngestVersionSet& set, json_t *expect, StringBuffer *got)
{
   json_t *actual = json_object();
   json_t *versions = json_array();
   for(const std::string& v : set.versions)
      json_array_append_new(versions, json_string(v.c_str()));
   json_t *ranges = json_array();
   for(const IngestRange& r : set.ranges)
   {
      json_t *range = json_object();
      if (!r.introduced.empty())
         json_object_set_new(range, "introduced", json_string(r.introduced.c_str()));
      if (!r.fixed.empty())
         json_object_set_new(range, "fixed", json_string(r.fixed.c_str()));
      if (!r.lastAffected.empty())
         json_object_set_new(range, "last_affected", json_string(r.lastAffected.c_str()));
      json_array_append_new(ranges, range);
   }
   json_object_set_new(actual, "versions", versions);
   json_object_set_new(actual, "ranges", ranges);

   json_t *expectVersions = json_object_get(expect, "versions");
   json_t *expectRanges = json_object_get(expect, "ranges");
   bool match = ((expectVersions != nullptr) ? (json_equal(versions, expectVersions) != 0) : (json_array_size(versions) == 0)) &&
                ((expectRanges != nullptr) ? (json_equal(ranges, expectRanges) != 0) : (json_array_size(ranges) == 0));
   if (!match)
   {
      char *text = json_dumps(actual, JSON_COMPACT);
      got->append(L"got ");
      got->appendUtf8String(text);
      MemFree(text);
   }
   json_decref(actual);
   return match;
}

/**
 * Compare list of strings with JSON array
 */
static bool CheckStringList(const std::vector<std::string>& list, json_t *expect)
{
   if (list.size() != json_array_size(expect))
      return false;
   for(size_t i = 0; i < list.size(); i++)
   {
      json_t *element = json_array_get(expect, i);
      if (!json_is_string(element) || (list[i] != json_string_value(element)))
         return false;
   }
   return true;
}

/**
 * Get version scheme of a vector
 */
static FirmwareVersionScheme GetVectorScheme(json_t *vector)
{
   FirmwareVersionScheme scheme = FirmwareVersionScheme::EXACT;
   AssertTrue(ParseFirmwareVersionSchemeName(String(json_object_get_string_utf8(vector, "scheme", ""), "utf8"), &scheme));
   return scheme;
}

/**
 * Test reading of versions as sources write them
 */
static void TestIngestVersions(json_t *root)
{
   size_t i;
   json_t *vector;

   StartTest(L"Ingest: version ranges");
   json_t *vectors = json_object_get(root, "ranges");
   AssertTrue(json_array_size(vectors) > 0);
   json_array_foreach(vectors, i, vector)
   {
      IngestVersionSet set;
      std::vector<std::string> fixedIn;
      std::string problem;
      bool success = AddVersionRange(GetVectorScheme(vector), json_object_get_string_utf8(vector, "lower", ""), json_object_get_string_utf8(vector, "upper", ""),
         json_object_get_boolean(vector, "inclusive", false), &set, &fixedIn, &problem);
      json_t *expect = json_object_get(vector, "ranges");
      if (json_is_null(expect))
      {
         if (success)
            FailVector(L"Ranges", i, vector, L"statement that cannot be converted was accepted");
         if (problem.empty() || !set.isEmpty() || !fixedIn.empty())
            FailVector(L"Ranges", i, vector, L"no problem description, or something was added");
         continue;
      }
      if (!success)
         FailVector(L"Ranges", i, vector, String(problem.c_str(), "utf8"));
      StringBuffer got;
      if (!CheckVersionSet(set, vector, &got))
         FailVector(L"Ranges", i, vector, got);
      if (!CheckStringList(fixedIn, json_object_get(vector, "fixed_in")))
         FailVector(L"Ranges", i, vector, L"wrong list of fixed versions");
   }
   EndTest();

   StartTest(L"Ingest: versions as text");
   vectors = json_object_get(root, "expressions");
   AssertTrue(json_array_size(vectors) > 0);
   json_array_foreach(vectors, i, vector)
   {
      IngestVersionSet set;
      std::string problem;
      bool success = AddVersionExpression(GetVectorScheme(vector), json_object_get_string_utf8(vector, "text", ""), &set, &problem);
      json_t *expect = json_object_get(vector, "expect");
      if (json_is_null(expect))
      {
         if (success)
            FailVector(L"Expressions", i, vector, L"statement that cannot be converted was accepted");
         if (problem.empty() || !set.isEmpty())
            FailVector(L"Expressions", i, vector, L"no problem description, or something was added");
         continue;
      }
      if (!success)
         FailVector(L"Expressions", i, vector, String(problem.c_str(), "utf8"));
      StringBuffer got;
      if (!CheckVersionSet(set, expect, &got))
         FailVector(L"Expressions", i, vector, got);
   }
   EndTest();

   StartTest(L"Ingest: version ranges of CSAF documents");
   vectors = json_object_get(root, "vers");
   AssertTrue(json_array_size(vectors) > 0);
   json_array_foreach(vectors, i, vector)
   {
      IngestVersionSet set;
      std::vector<std::string> fixedIn;
      std::string problem;
      bool success = AddVersConstraints(GetVectorScheme(vector), json_object_get_string_utf8(vector, "text", ""), &set, &fixedIn, &problem);
      json_t *expect = json_object_get(vector, "expect");
      if (json_is_null(expect))
      {
         if (success)
            FailVector(L"Vers", i, vector, L"statement that cannot be converted was accepted");
         if (problem.empty() || !set.isEmpty() || !fixedIn.empty())
            FailVector(L"Vers", i, vector, L"no problem description, or something was added");
         continue;
      }
      if (!success)
         FailVector(L"Vers", i, vector, String(problem.c_str(), "utf8"));
      StringBuffer got;
      if (!CheckVersionSet(set, expect, &got))
         FailVector(L"Vers", i, vector, got);
      if (!CheckStringList(fixedIn, json_object_get(vector, "fixed_in")))
         FailVector(L"Vers", i, vector, L"wrong list of fixed versions");
   }
   EndTest();

   StartTest(L"Ingest: product name next to version");
   vectors = json_object_get(root, "product_names");
   AssertTrue(json_array_size(vectors) > 0);
   json_array_foreach(vectors, i, vector)
   {
      std::string expression;
      bool success = RemoveProductName(GetVectorScheme(vector), json_object_get_string_utf8(vector, "text", ""), &expression);
      json_t *expect = json_object_get(vector, "expect");
      if (json_is_null(expect))
      {
         if (success)
            FailVector(L"Product names", i, vector, L"text with more than one version was accepted");
         continue;
      }
      if (!success || (expression != json_string_value(expect)))
      {
         StringBuffer message(L"got \"");
         message.appendUtf8String(expression.c_str());
         message.append(L"\"");
         FailVector(L"Product names", i, vector, message);
      }
   }
   EndTest();

   StartTest(L"Ingest: helpers");
   time_t t;
   AssertTrue(ParseSourceTimestamp("2026-01-12T00:52:04.028Z", &t));
   AssertTrue(FormatISO8601Timestamp(t) == "2026-01-12T00:52:04Z");
   AssertTrue(ParseSourceTimestamp("2026-03-05T08:15:59+02:00", &t));
   AssertTrue(FormatISO8601Timestamp(t) == "2026-03-05T06:15:59Z");
   AssertTrue(ParseSourceTimestamp("2026-03-05T08:15:59-01:30", &t));
   AssertTrue(FormatISO8601Timestamp(t) == "2026-03-05T09:45:59Z");
   AssertTrue(ParseSourceTimestamp("2026-09-01T21:18:41.973", &t));
   AssertTrue(FormatISO8601Timestamp(t) == "2026-09-01T21:18:41Z");
   AssertTrue(ParseSourceTimestamp("2026-09-01T21:18", &t));
   AssertTrue(FormatISO8601Timestamp(t) == "2026-09-01T21:18:00Z");
   AssertTrue(ParseSourceTimestamp("2026-09-01", &t));
   AssertTrue(FormatISO8601Timestamp(t) == "2026-09-01T00:00:00Z");
   AssertFalse(ParseSourceTimestamp("", &t));
   AssertFalse(ParseSourceTimestamp("01.09.2026", &t));
   AssertFalse(ParseSourceTimestamp("2026-13-01", &t));
   AssertFalse(ParseSourceTimestamp("2026-09-01T25:00:00Z", &t));
   AssertFalse(ParseSourceTimestamp("2026-09-01 and later", &t));

   AssertTrue(GetHardwareKey({ "SRX Series", "EX Series" }) == "ex-series+srx-series");
   AssertTrue(GetHardwareKey({ "EX Series", "SRX Series", "srx  series" }) == "ex-series+srx-series");
   AssertTrue(GetHardwareKey({ "MX Series with SPC3 (line card)" }) == "mx-series-with-spc3-line-card");
   AssertTrue(GetHardwareKey({ }) == "");
   std::string longKey = GetHardwareKey({ "PTX10001-36MR", "PTX10003 Series", "PTX10004", "PTX10008", "PTX10016" });
   AssertEquals(static_cast<int>(longKey.length()), 11);
   AssertTrue(longKey.compare(0, 3, "hw-") == 0);
   AssertTrue(longKey == GetHardwareKey({ "PTX10016", "PTX10008", "PTX10004", "PTX10003 Series", "PTX10001-36MR" }));
   AssertTrue(longKey != GetHardwareKey({ "PTX10016", "PTX10008", "PTX10004", "PTX10003 Series", "PTX10001-36MR", "PTX1000" }));

   AssertTrue(IsVersionPlaceholder("0"));
   AssertTrue(IsVersionPlaceholder(" N/A "));
   AssertTrue(IsVersionPlaceholder(""));
   AssertFalse(IsVersionPlaceholder("0.1"));
   AssertFalse(IsVersionPlaceholder("00"));
   EndTest();
}

/**
 * Split JSON Lines text into parsed records; returns false if a line is not a JSON document
 */
static bool ParseJsonLines(const std::string& text, json_t *records)
{
   size_t start = 0;
   while(start < text.length())
   {
      size_t end = text.find('\n', start);
      if (end == std::string::npos)
         end = text.length();
      json_error_t error;
      json_t *record = json_loadb(text.c_str() + start, end - start, JSON_REJECT_DUPLICATES, &error);
      if (record == nullptr)
         return false;
      json_array_append_new(records, record);
      start = end + 1;
   }
   return true;
}

/**
 * Test product map and conversion of source documents into vulnerability records
 */
static void TestIngestSources(json_t *root)
{
   StartTest(L"Ingest: built-in product map");
   ProductMap builtIn;
   std::string error;
   AssertTrue(builtIn.loadBuiltIn(&error));
   AssertTrue(builtIn.getProductCount() > 0);

   // Every platform of the registry is in the bundle, and the server takes all of them with their vendors
   size_t platformCount = GetFirmwarePlatforms().size();
   std::string vendorRecords = builtIn.getVendorRecords();
   std::string platformRecords = builtIn.getPlatformRecords();
   ByteStream vendorContent(0), platformContent(0), noRecords(0);
   SetContent(&vendorContent, vendorRecords.c_str());
   SetContent(&platformContent, platformRecords.c_str());
   AdvisoryImportReport mapReport;
   AdvisoryDataset *mapDataset = BuildAdvisoryDataset(vendorContent, platformContent, noRecords, &mapReport);
   AssertEquals(mapReport.platforms.total, static_cast<int32_t>(platformCount));
   AssertEquals(mapReport.platforms.skipped, 0);
   AssertEquals(mapReport.vendors.skipped, 0);
   AssertEquals(mapReport.disabledPlatforms, 0);
   AssertTrue(mapReport.vendors.total > 0);
   AssertEquals(mapReport.messages.size(), 0);
   AssertTrue(vendorRecords.find("\"cna\"") == std::string::npos);   // Element that is only for the tool
   delete mapDataset;

   bool ambiguous;
   const ProductMapping *mapping = builtIn.findByName("Juniper Networks", "Junos OS", &ambiguous);
   AssertNotNull(mapping);
   AssertTrue(mapping->platform == "junos");
   AssertTrue(mapping->scheme == FirmwareVersionScheme::JUNOS);
   AssertNotNull(builtIn.findByName("JUNIPER NETWORKS, INC.", " junos os ", &ambiguous));
   AssertTrue(builtIn.findByName("Juniper Networks", "Junos OS Evolved", &ambiguous)->platform == "junos-evo");
   AssertNull(builtIn.findByName("Juniper Networks", "Junos Space", &ambiguous));
   AssertFalse(ambiguous);
   AssertNull(builtIn.findByName("Someone else", "Junos OS", &ambiguous));
   AssertTrue(builtIn.findByName("Hewlett Packard Enterprise (HPE)", "HPE Integrated Lights-Out 5 (iLO 5)", &ambiguous)->platform == "ilo5");
   AssertNull(builtIn.findByName("HPE", "iLO 5 and iLO 6", &ambiguous));
   AssertTrue(ambiguous);
   AssertTrue(builtIn.findByCpe("cpe:2.3:o:juniper:junos:21.4:r3-s5:*:*:*:*:*:*")->platform == "junos");
   AssertTrue(builtIn.findByCpe("cpe:2.3:o:HPE:ArubaOS-CX:*:*:*:*:*:*:*:*")->platform == "aoscx");
   AssertNull(builtIn.findByCpe("cpe:2.3:o:juniper:junos_space:21.4:*:*:*:*:*:*:*"));
   AssertNull(builtIn.findByCpe("cpe:/o:juniper:junos:21.4"));
   AssertNull(builtIn.findByCpe("cpe:2.3:o:juniper"));
   AssertTrue(builtIn.isVendorCna("juniper", "Juniper"));
   AssertFalse(builtIn.isVendorCna("mikrotik", "mitre"));
   AssertFalse(builtIn.isVendorCna("nobody", "juniper"));

   // Product names given for a platform replace names it had; other platforms keep theirs
   json_error_t jsonError;
   json_t *extra = json_loads("{\"products\":[{\"platform\":\"junos\",\"names\":[\"JunOS Classic\"]}]}", 0, &jsonError);
   AssertNotNull(extra);
   AssertTrue(builtIn.load(extra, &error));
   json_decref(extra);
   AssertNull(builtIn.findByName("Juniper Networks", "Junos OS", &ambiguous));
   AssertTrue(builtIn.findByName("Juniper Networks", "junos classic", &ambiguous)->platform == "junos");
   AssertNull(builtIn.findByCpe("cpe:2.3:o:juniper:junos:21.4:r3-s5:*:*:*:*:*:*"));
   AssertNotNull(builtIn.findByName("Juniper Networks", "Junos OS Evolved", &ambiguous));

   static const char *invalidMaps[] =
   {
      "[]",
      "{\"vendors\":[{\"id\":\"acme\"}]}",
      "{\"vendors\":[{\"id\":\"acme\",\"name\":\"Acme\",\"aliases\":[1]}]}",
      "{\"platforms\":[{\"id\":\"acme-os\",\"vendor\":\"nobody\",\"scheme\":\"intdot\"}]}",
      "{\"platforms\":[{\"id\":\"acme-os\",\"vendor\":\"\",\"scheme\":\"roman\"}]}",
      "{\"products\":[{\"platform\":\"nothing\",\"names\":[\"x\"]}]}",
      "{\"products\":[{\"platform\":\"junos\",\"names\":\"x\"}]}",
      "{\"products\":[{\"platform\":\"junos\",\"names\":[\"x\"],\"hardware\":{\"MX\":[]}}]}",
      nullptr
   };
   for(int n = 0; invalidMaps[n] != nullptr; n++)
   {
      ProductMap map;
      AssertTrue(map.loadBuiltIn(&error));
      json_t *invalid = json_loads(invalidMaps[n], 0, &jsonError);
      AssertNotNull(invalid);
      error.clear();
      AssertFalse(map.load(invalid, &error));
      AssertFalse(error.empty());
      json_decref(invalid);
   }
   EndTest();

   StartTest(L"Ingest: source documents");
   size_t i;
   json_t *vector;
   json_t *vectors = json_object_get(root, "cases");
   AssertTrue(json_array_size(vectors) > 0);
   json_array_foreach(vectors, i, vector)
   {
      ProductMap map;
      AssertTrue(map.loadBuiltIn(&error));
      json_t *extraMap = json_object_get(vector, "map");
      if ((extraMap != nullptr) && !map.load(extraMap, &error))
         FailVector(L"Cases", i, vector, String(error.c_str(), "utf8"));

      // Order of sources is the order of the vector on the first pass and the opposite on the second: records should not depend on it
      json_t *sources = json_object_get(vector, "sources");
      std::string firstOutput;
      for(int pass = 0; pass < 2; pass++)
      {
         IngestCollector collector;
         for(size_t n = 0; n < json_array_size(sources); n++)
         {
            json_t *source = json_array_get(sources, (pass == 0) ? n : json_array_size(sources) - n - 1);
            const char *type = json_object_get_string_utf8(source, "type", "");
            json_t *document = json_object_get(source, "document");
            if (!strcmp(type, "cve5"))
               ImportCveRecord(document, map, &collector);
            else if (!strcmp(type, "csaf"))
               ImportCsafDocument(document, map, &collector);
            else if (!strcmp(type, "nvd"))
               ImportNvdRecords(document, map, &collector);
            else
               FailVector(L"Cases", i, vector, L"unknown source type");
         }

         std::string output = collector.getRecords();
         if (pass == 0)
            firstOutput = output;
         else if (output != firstOutput)
            FailVector(L"Cases", i, vector, L"records depend on the order of sources");

         json_t *records = json_array();
         if (!ParseJsonLines(output, records))
            FailVector(L"Cases", i, vector, L"output is not JSON Lines");
         json_t *expect = json_object_get(vector, "records");
         if (json_array_size(records) != json_array_size(expect))
         {
            StringBuffer message;
            message.appendFormattedString(L"%d records, expected %d: ", static_cast<int>(json_array_size(records)), static_cast<int>(json_array_size(expect)));
            message.appendUtf8String(output.c_str());
            FailVector(L"Cases", i, vector, message);
         }
         for(size_t n = 0; n < json_array_size(records); n++)
         {
            if (!json_equal(json_array_get(records, n), json_array_get(expect, n)))
            {
               char *text = json_dumps(json_array_get(records, n), JSON_COMPACT | JSON_SORT_KEYS);
               StringBuffer message(L"got ");
               message.appendUtf8String(text);
               MemFree(text);
               FailVector(L"Cases", i, vector, message);
            }
         }
         json_decref(records);

         int problems = collector.cve.problems + collector.csaf.problems + collector.nvd.problems;
         if (problems != json_object_get_int32(vector, "problems", 0))
         {
            StringBuffer message;
            message.appendFormattedString(L"%d statements not converted, expected %d", problems, json_object_get_int32(vector, "problems", 0));
            for(const std::string& m : collector.getMessages())
            {
               message.append(L"; ");
               message.appendUtf8String(m.c_str());
            }
            FailVector(L"Cases", i, vector, message);
         }
         if (static_cast<int>(collector.getMessages().size()) < problems)
            FailVector(L"Cases", i, vector, L"statement that was not converted is not in the messages");
         if (collector.cve.invalid + collector.csaf.invalid + collector.nvd.invalid != json_object_get_int32(vector, "invalid", 0))
            FailVector(L"Cases", i, vector, L"wrong number of documents that are not of expected format");

         // What the tool writes is what the server takes
         std::string vendors = map.getVendorRecords();
         std::string platforms = map.getPlatformRecords();
         ByteStream vendorMember(0), platformMember(0), recordMember(0);
         SetContent(&vendorMember, vendors.c_str());
         SetContent(&platformMember, platforms.c_str());
         SetContent(&recordMember, output.c_str());
         AdvisoryImportReport report;
         AdvisoryDataset *dataset = BuildAdvisoryDataset(vendorMember, platformMember, recordMember, &report);
         if ((report.records.skipped != 0) || (report.platforms.skipped != 0) || (report.vendors.skipped != 0) || (report.messages.size() != 0) ||
             (report.records.total != static_cast<int32_t>(json_array_size(expect))) || (report.unsupportedEntries != 0))
         {
            StringBuffer message(L"records are not accepted by the server: ");
            message.append((report.messages.size() > 0) ? report.messages.get(0) : L"(no message)");
            FailVector(L"Cases", i, vector, message);
         }
         delete dataset;
      }
   }
   EndTest();

   StartTest(L"Ingest: sources read again");
   ProductMap map;
   AssertTrue(map.loadBuiltIn(&error));
   IngestCollector collector;
   json_t *document = json_loads(
      "{\"dataType\":\"CVE_RECORD\",\"cveMetadata\":{\"cveId\":\"CVE-1999-90100\",\"assignerShortName\":\"juniper\",\"state\":\"PUBLISHED\",\"dateUpdated\":\"2026-01-01T00:00:00Z\"},"
      "\"containers\":{\"cna\":{\"title\":\"Old\",\"affected\":[{\"vendor\":\"Juniper Networks\",\"product\":\"Junos OS\",\"versions\":[{\"version\":\"0\",\"lessThan\":\"21.4R1\",\"status\":\"affected\"}]}]}}}",
      0, &jsonError);
   AssertNotNull(document);
   ImportCveRecord(document, map, &collector);
   json_object_set_new(json_object_get(json_object_get(document, "containers"), "cna"), "title", json_string("New"));
   ImportCveRecord(document, map, &collector);
   json_decref(document);
   AssertEquals(collector.cve.documents, 2);
   AssertEquals(static_cast<int>(collector.getRecordCount()), 1);
   AssertTrue(collector.hasRecord("CVE-1999-90100"));
   AssertFalse(collector.hasRecord("CVE-1999-90101"));
   std::string output = collector.getRecords();
   AssertTrue(output.find("\"title\":\"New\"") != std::string::npos);
   AssertTrue(output.find("\"s2\"") == std::string::npos);
   AssertTrue(output.find("\"rev\":29453760,") != std::string::npos);   // 2026-01-01T00:00:00Z in minutes

   // Long texts are cut without breaking a character; the limit on messages is kept
   IngestCollector limits;
   std::string longTitle(248, 'a');
   longTitle.append("\xD0\x9F\xD0\x9F\xD0\x9F");
   IngestContribution c;
   c.type = "cve5";
   c.ref = "CVE-1999-90102";
   c.title = longTitle;
   c.description = std::string(3998, 'b') + "\xD0\x9F\xD0\x9F\xD0\x9F";
   ProductMapping junos = *map.findByName("Juniper Networks", "Junos OS", &ambiguous);
   c.getEntry(&junos, std::string(), std::string(), false, IngestQuality::VENDOR_CNA)->affected.addRange("", "21.4R1", "");
   limits.add("CVE-1999-90102", std::move(c));
   output = limits.getRecords();
   AssertTrue(output.find(std::string(248, 'a') + "\xD0\x9F...\"") != std::string::npos);
   AssertTrue(output.find("\"" + std::string(3998, 'b') + "\xD0\x9F...\"") != std::string::npos);
   AssertTrue(output.find("\"rev\":1,") != std::string::npos);   // No source has time of change
   json_t *parsed = json_array();
   AssertTrue(ParseJsonLines(output, parsed));
   AssertEquals(static_cast<int>(json_array_size(parsed)), 1);
   json_decref(parsed);
   for(int n = 0; n < 1200; n++)
      limits.addMessage("message");
   AssertEquals(static_cast<int>(limits.getMessages().size()), 1000);
   AssertEquals(limits.getDroppedMessageCount(), 200);
   EndTest();
}

/**
 * Test conversion of enrichment sources
 */
static void TestIngestEnrichment(json_t *root)
{
   StartTest(L"Ingest: enrichment sources");
   size_t i;
   json_t *vector;
   json_t *vectors = json_object_get(root, "enrichment");
   AssertTrue(json_array_size(vectors) > 0);
   json_array_foreach(vectors, i, vector)
   {
      // Filter is a collector that has records with given IDs
      ProductMap map;
      std::string error;
      AssertTrue(map.loadBuiltIn(&error));
      bool ambiguous;
      ProductMapping junos = *map.findByName("Juniper Networks", "Junos OS", &ambiguous);
      IngestCollector filter;
      json_t *filterIds = json_object_get(vector, "filter");
      size_t n;
      json_t *element;
      json_array_foreach(filterIds, n, element)
      {
         IngestContribution c;
         c.type = "cve5";
         c.ref = json_string_value(element);
         c.getEntry(&junos, std::string(), std::string(), false, IngestQuality::VENDOR_CNA)->affected.addRange("", "21.4R1", "");
         filter.add(json_string_value(element), std::move(c));
      }

      EnrichmentCollector enrichment;
      bool success = true;
      int kevCount = 0, epssCount = 0;
      json_t *kev = json_object_get(vector, "kev");
      const char *epss = json_object_get_string_utf8(vector, "epss", nullptr);
      if (kev != nullptr)
         success = enrichment.addKevCatalog(kev, json_is_array(filterIds) ? &filter : nullptr, &kevCount, &error);
      if (success && (epss != nullptr))
         success = enrichment.addEpssScores(epss, strlen(epss), json_is_array(filterIds) ? &filter : nullptr, &epssCount, &error);

      if (json_object_get_boolean(vector, "error", false))
      {
         if (success)
            FailVector(L"Enrichment sources", i, vector, L"source that is not valid was accepted");
         if (error.empty())
            FailVector(L"Enrichment sources", i, vector, L"no error text");
         continue;
      }
      if (!success)
         FailVector(L"Enrichment sources", i, vector, String(error.c_str(), "utf8"));
      if ((kevCount != json_object_get_int32(vector, "kev_count", 0)) || (epssCount != json_object_get_int32(vector, "epss_count", 0)))
         FailVector(L"Enrichment sources", i, vector, L"wrong number of entries read");

      std::string output = enrichment.getRecords();
      json_t *records = json_array();
      if (!ParseJsonLines(output, records))
         FailVector(L"Enrichment sources", i, vector, L"output is not JSON Lines");
      if (!json_equal(records, json_object_get(vector, "records")))
      {
         StringBuffer message(L"got ");
         message.appendUtf8String(output.c_str());
         FailVector(L"Enrichment sources", i, vector, message);
      }
      AssertEquals(static_cast<int>(enrichment.size()), static_cast<int>(json_array_size(records)));
      json_decref(records);

      // What the tool writes is what the server takes
      ByteStream content(0);
      SetContent(&content, output.c_str());
      AdvisoryImportReport report;
      EnrichmentData *data = BuildEnrichmentData(content, &report);
      if ((report.enrichment.skipped != 0) || (report.enrichment.total != static_cast<int32_t>(enrichment.size())))
         FailVector(L"Enrichment sources", i, vector, L"records are not accepted by the server");
      delete data;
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

   // No built-in platform has configuration dialect "flat", so condition vectors use an imported one
   StructArray<FirmwarePlatform> imported;
   FirmwarePlatform flatPlatform = { L"test-flat-os", L"test-vendor", L"Test OS with flat configuration", FirmwareVersionScheme::INTDOT, ConfigDialect::FLAT };
   imported.add(flatPlatform);
   SetImportedFirmwarePlatforms(imported, nullptr);

   root = LoadVectors(directory, "assess-conditions.json");
   TestEvaluation(root);
   TestInvalidConditions(root);
   TestPolicies(root);
   json_decref(root);
   SetImportedFirmwarePlatforms(StructArray<FirmwarePlatform>(), nullptr);
   TestConfigurationReuse();

   root = LoadVectors(directory, "assess-advisories.json");
   TestAdvisoryVectors(root);
   json_decref(root);
   TestAdvisoryDataset();

   root = LoadVectors(directory, "assess-matching.json");
   TestAdvisoryMatching(root);
   json_decref(root);
   TestAdvisoryAssessment();

   root = LoadVectors(directory, "assess-rules.json");
   TestAdvisoryRules(root);
   json_decref(root);

   root = LoadVectors(directory, "assess-enrichment.json");
   TestEnrichment(root);
   json_decref(root);

   root = LoadVectors(directory, "assess-ingest.json");
   TestIngestVersions(root);
   TestIngestSources(root);
   TestIngestEnrichment(root);
   json_decref(root);
   return 0;
}
