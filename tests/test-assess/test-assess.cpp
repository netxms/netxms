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
      "{\"id\":\"CVE-2026-0001\",\"rev\":1,\"title\":\"First\",\"sources\":[{\"id\":\"s1\"}],\"cvss\":[{\"vector\":\"CVSS:3.1/AV:N\",\"score\":7.5}],\"affects\":["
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
      "{\"rev\":1}");

   AdvisoryImportReport report;
   AdvisoryDataset *dataset = BuildAdvisoryDataset(vendors, platforms, records, &report);
   AssertNotNull(dataset);

   AssertEquals(report.vendors.total, 4);
   AssertEquals(report.vendors.skipped, 2);
   AssertEquals(report.platforms.total, 4);
   AssertEquals(report.platforms.skipped, 1);
   AssertEquals(report.disabledPlatforms, 1);
   AssertEquals(report.records.total, 8);
   AssertEquals(report.records.skipped, 4);
   AssertEquals(report.unsupportedEntries, 1);
   AssertEquals(report.droppedMessages, 0);
   AssertEquals(report.messages.size(), 7);
   AssertEquals(report.messages.get(0), L"vendors.jsonl, line 4: duplicate vendor ID");
   AssertEquals(report.messages.get(1), L"vendors.jsonl, line 5: not a valid JSON document");
   AssertEquals(report.messages.get(2), L"platforms.jsonl, line 4: missing or unknown vendor");
   AssertEquals(report.messages.get(3), L"vulns.jsonl, line 5: record CVE-2026-0005: affects entry a1: missing or unknown platform");
   AssertEquals(report.messages.get(4), L"vulns.jsonl, line 6: not a valid JSON document");
   AssertEquals(report.messages.get(5), L"vulns.jsonl, line 7: record CVE-2026-0001: duplicate record ID");
   AssertEquals(report.messages.get(6), L"vulns.jsonl, line 8: missing or invalid record ID");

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

   // First record with a given ID is kept
   const VulnRecord *record = dataset->findRecord(L"CVE-2026-0001");
   AssertNotNull(record);
   AssertEquals(record->getRevision(), 1);
   AssertEquals(record->getTitle(), L"First");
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
   AssertEquals(json_object_get_int32(json, "records", 0), 8);
   AssertEquals(json_object_get_int32(json, "recordsSkipped", 0), 4);
   AssertEquals(static_cast<int32_t>(json_array_size(json_object_get(json, "messages"))), 7);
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
   SetContent(&content, "\n{\"rule_id\":\"acme:x\",\"rev\":1,\"vuln\":\"PLAIN\",\"aid\":\"a1\",\"effect\":\"require\",\"condition\":{\"attribute\":{\"name\":\"productCode\",\"op\":\"eq\",\"value\":\"X\"}}}\n  \nnot json\n");
   AdvisoryImportReport report2;
   SharedObjectArray<AdvisoryRule> imported2(0, 16);
   BuildAdvisoryRules(content, L"acme", dataset, &report2, &imported2);
   AssertEquals(report2.rules.total, 2);
   AssertEquals(report2.rules.skipped, 1);
   AssertEquals(imported2.size(), 1);
   AssertEquals(report2.messages.size(), 1);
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
      "{\"id\":\"CVE-5\"}");
   AdvisoryImportReport report;
   EnrichmentData *data = BuildEnrichmentData(content, &report);
   AssertNotNull(data);
   AssertEquals(report.enrichment.total, 7);
   AssertEquals(report.enrichment.skipped, 3);
   AssertEquals(report.messages.size(), 3);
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
   AssertEquals(json_object_get_int32(reportJson, "enrichment", -1), 7);
   AssertEquals(json_object_get_int32(reportJson, "enrichmentSkipped", -1), 3);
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
   return 0;
}
