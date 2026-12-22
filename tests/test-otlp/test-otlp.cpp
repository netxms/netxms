/*
** NetXMS - Network Management System
** Unit tests for the OTLP module
** Copyright (C) 2026 Raden Solutions
**
** This program is free software; you can redistribute it and/or modify
** it under the terms of the GNU Lesser General Public License as published by
** the Free Software Foundation; either version 3 of the License, or
** (at your option) any later version.
**
** This program is distributed in the hope that it will be useful,
** but WITHOUT ANY WARRANTY; without even the implied warranty of
** MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
** GNU General Public License for more details.
**
** You should have received a copy of the GNU Lesser General Public License
** along with this program; if not, write to the Free Software
** Foundation, Inc., 675 Mass Ave, Cambridge, MA 02139, USA.
**
** File: test-otlp.cpp
**
**/

#include <nms_common.h>
#include <nms_util.h>
#include <testtools.h>
#include <netxms-version.h>
#include <instance_key.h>
#include <set>

NETXMS_EXECUTABLE_HEADER(test-otlp)

typedef std::map<std::string, std::string> AttributeMap;

/**
 * Build instance key using given instance discovery data
 */
static String BuildKey(const wchar_t *discoveryData, const AttributeMap& attributes, const char *metricName = "m")
{
   OTLPDiscoveryConfig config;
   AssertTrue(ParseOTLPDiscoveryConfig(discoveryData, &config));
   return BuildInstanceKey(metricName, config, attributes);
}

/**
 * Test parsing of instance discovery data
 */
static void TestParseConfig()
{
   StartTest(L"Instance discovery configuration parser");

   OTLPDiscoveryConfig config;
   AssertFalse(ParseOTLPDiscoveryConfig(nullptr, &config));
   AssertFalse(ParseOTLPDiscoveryConfig(L"", &config));

   AssertTrue(ParseOTLPDiscoveryConfig(L"jvm.*", &config));
   AssertEquals(config.metricPattern, L"jvm.*");
   AssertTrue(config.keyAttributes.empty());
   AssertEquals(config.nameFormat, L"");

   AssertTrue(ParseOTLPDiscoveryConfig(L"jvm.*;pool.name, area ,,;%{pool.name} on %{area}", &config));
   AssertEquals(config.metricPattern, L"jvm.*");
   AssertEquals(static_cast<int32_t>(config.keyAttributes.size()), 2);
   AssertEquals(config.keyAttributes[0].c_str(), "pool.name");
   AssertEquals(config.keyAttributes[1].c_str(), "area");
   AssertEquals(config.nameFormat, L"%{pool.name} on %{area}");

   // Same structure can be reused
   AssertTrue(ParseOTLPDiscoveryConfig(L"*;;%{a}", &config));
   AssertTrue(config.keyAttributes.empty());
   AssertEquals(config.nameFormat, L"%{a}");

   EndTest();
}

/**
 * Test instance key format
 */
static void TestKeyFormat()
{
   StartTest(L"Instance key - format");

   // Configured key attributes
   AttributeMap attributes = { { "area", "heap" }, { "pool", "G1 Eden Space" }, { "other", "x" } };
   AssertEquals(BuildKey(L"*;area,pool", attributes, "jvm.memory.used"), L"jvm.memory.used:heap:G1 Eden Space");
   AssertEquals(BuildKey(L"*;pool,area", attributes, "jvm.memory.used"), L"jvm.memory.used:G1 Eden Space:heap");
   AssertEquals(BuildKey(L"*;area,missing,pool", attributes), L"m:heap::G1 Eden Space");
   AssertEquals(BuildKey(L"*;url", { { "url", "http://host:80/a?b=c" } }), L"m:http\\://host\\:80/a?b=c");
   AssertEquals(BuildKey(L"*;path", { { "path", "C:\\Temp" } }), L"m:C\\:\\\\Temp");
   AssertEquals(BuildKey(L"*;a", { { "a", "" } }), L"m:\\e");

   // All attributes
   AssertEquals(BuildKey(L"*", AttributeMap(), "jvm.threads.count"), L"jvm.threads.count");
   AssertEquals(BuildKey(L"*", { { "b", "2" }, { "a", "1" } }), L"m:a=1:b=2");
   AssertEquals(BuildKey(L"*", { { "a=b", "c=d:e" } }), L"m:a\\=b=c=d\\:e");
   AssertEquals(BuildKey(L"*", { { "a", "" } }), L"m:a=");

   // Separator in metric name
   AssertEquals(BuildKey(L"*;a", { { "a", "1" } }, "job:requests:rate"), L"job\\:requests\\:rate:1");

   // Non-ASCII characters
   AssertEquals(BuildKey(L"*;a", { { "a", "\xD0\x9F:\xD1\x80" } }), L"m:\x041F\\:\x0440");

   EndTest();
}

/**
 * Check that all given attribute sets produce distinct keys
 */
static void CheckDistinctKeys(const wchar_t *discoveryData, const std::vector<AttributeMap>& attributeSets)
{
   std::set<std::wstring> keys;
   for (const AttributeMap& attributes : attributeSets)
   {
      String key = BuildKey(discoveryData, attributes);
      AssertTrue(key.length() < MAX_INSTANCE_LEN);
      AssertTrueEx(keys.insert(key.cstr()).second, key.cstr());
   }
}

/**
 * Test that distinct attribute sets produce distinct instance keys
 */
static void TestKeyUniqueness()
{
   StartTest(L"Instance key - uniqueness");

   // All combinations of values built from special characters, including empty value and missing attribute
   static const char *values[] = { nullptr, "", ":", "\\", "\\:", ":\\", "\\e", "e", "x", "x:", ":x", "x:y", "x\\", "=", "a=", "\\#" };
   std::vector<AttributeMap> attributeSets;
   for (const char *a : values)
   {
      for (const char *b : values)
      {
         AttributeMap attributes;
         if (a != nullptr)
            attributes["a"] = a;
         if (b != nullptr)
            attributes["b"] = b;
         attributeSets.push_back(attributes);
      }
   }
   CheckDistinctKeys(L"*;a,b", attributeSets);
   CheckDistinctKeys(L"*", attributeSets);

   // Attribute names are part of the key when all attributes are used
   CheckDistinctKeys(L"*", { { { "a", "1" } }, { { "b", "1" } }, { { "a=1", "" } }, { { "a", "1=" } }, { { "a:b", "1" } }, { { "a", "b=1" } } });

   EndTest();
}

/**
 * Test instance key for long attribute values
 */
static void TestLongKeys()
{
   StartTest(L"Instance key - long values");

   // Longer than 255 characters but still fits
   std::string value(300, 'x');
   CheckDistinctKeys(L"*;a", { { { "a", value + "1" } }, { { "a", value + "2" } }, { { "a", value } } });
   AssertEquals(static_cast<int32_t>(BuildKey(L"*;a", { { "a", value } }).length()), 302);

   // Longest key that fits ("m:" + value) is used as is
   String key = BuildKey(L"*;a", { { "a", std::string(MAX_INSTANCE_LEN - 3, 'x') } });
   AssertEquals(static_cast<int32_t>(key.length()), MAX_INSTANCE_LEN - 1);
   AssertFalse(key.contains(L"\\#"));

   // Longer keys are shortened to the same length using hash
   value = std::string(5000, 'x');
   String shortKey = BuildKey(L"*;a", { { "a", value } });
   AssertEquals(static_cast<int32_t>(shortKey.length()), MAX_INSTANCE_LEN - 1);
   AssertEquals(static_cast<int32_t>(shortKey.find(L"\\#")), MAX_INSTANCE_LEN - 1 - 66);
   AssertEquals(BuildKey(L"*;a", { { "a", value } }), shortKey);
   CheckDistinctKeys(L"*;a", { { { "a", value + "1" } }, { { "a", value + "2" } }, { { "a", value } }, { { "a", std::string(MAX_INSTANCE_LEN - 2, 'x') } } });

   EndTest();
}

/**
 * Test instance name formatting
 */
static void TestInstanceName()
{
   StartTest(L"Instance name");

   AttributeMap attributes = { { "a", "%{b}" }, { "b", "%{a}" }, { "url", "http://host:80" }, { "empty", "" } };
   AssertEquals(FormatInstanceName(nullptr, attributes, L"key"), L"key");
   AssertEquals(FormatInstanceName(L"", attributes, L"key"), L"key");
   AssertEquals(FormatInstanceName(L"no placeholders", attributes, L"key"), L"no placeholders");
   AssertEquals(FormatInstanceName(L"at %{url}.", attributes, L"key"), L"at http://host:80.");
   AssertEquals(FormatInstanceName(L"%{a}-%{b}-%{a}", attributes, L"key"), L"%{b}-%{a}-%{b}");
   AssertEquals(FormatInstanceName(L"[%{missing}]", attributes, L"key"), L"[]");
   AssertEquals(FormatInstanceName(L"%{missing}%{empty}", attributes, L"key"), L"key");
   AssertEquals(FormatInstanceName(L"100% %{url", attributes, L"key"), L"100% %{url");
   AssertEquals(FormatInstanceName(L"%{n}", { { "n", "\xD0\x9F" } }, L"key"), L"\x041F");

   EndTest();
}

/**
 * Check formatting of floating point number
 */
static void CheckDouble(double value, const char *expected)
{
   char buffer[32];
   FormatDoubleExact(value, buffer, sizeof(buffer));
   AssertEquals(buffer, expected);
   AssertTrue(strtod(buffer, nullptr) == value);
}

/**
 * Test formatting of floating point numbers
 */
static void TestFormatDouble()
{
   StartTest(L"Floating point number formatting");

   CheckDouble(0, "0");
   CheckDouble(5, "5");
   CheckDouble(0.005, "0.005");
   CheckDouble(2.5, "2.5");
   CheckDouble(-0.1, "-0.1");
   CheckDouble(1234567, "1234567");
   CheckDouble(1234568, "1234568");
   CheckDouble(10000000, "10000000");
   CheckDouble(0.0000001, "1e-07");
   CheckDouble(0.1 + 0.2, "0.30000000000000004");
   CheckDouble(-1.7976931348623157e308, "-1.7976931348623157e+308");   // longest possible output

   EndTest();
}

/**
 * main()
 */
int main(int argc, char *argv[])
{
   InitNetXMSProcess(true);

   TestParseConfig();
   TestKeyFormat();
   TestKeyUniqueness();
   TestLongKeys();
   TestInstanceName();
   TestFormatDouble();

   InitiateProcessShutdown();
   return 0;
}
