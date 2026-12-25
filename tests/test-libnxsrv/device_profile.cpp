/*
** NetXMS - Network Management System
** Copyright (C) 2003-2026 Raden Solutions
**
** Tests for device profiles of data driven network device driver
**/

#include <nms_common.h>
#include <nms_util.h>
#include <nxsrvapi.h>
#include <testtools.h>
#include <profile.h>
#include <math.h>
#include <string>

/**
 * Shared fragment used by test profiles
 */
static const char *s_fragment =
   "{"
   "  \"metrics\": [ { \"name\": \"Device.CPU.Usage\", \"walk\": \"1.3.6.1.2.1.25.3.3.1.2\", \"aggregate\": \"avg\" } ],"
   "  \"sensors\": [ { \"class\": \"Temperature\", \"id\": \"shared\", \"oid\": \"1.3.6.1.4.1.99999.9.1.2\" } ]"
   "}";

/**
 * Valid profile that uses all sections of the format
 */
static const char *s_validProfile =
   "{"
   "  \"name\": \"TEST-DEVICE\","
   "  \"vendor\": \"Test Vendor\","
   "  \"class\": \"switch\","
   "  \"description\": \"Profile for unit tests\","
   "  \"include\": [ \"test-fragment\" ],"
   "  \"match\": ["
   "    { \"sysObjectId\": [ \"1.3.6.1.4.1.99999.1\", \".1.3.6.1.4.1.99999.2.1.1\" ] },"
   "    { \"sysObjectId\": \"1.3.6.1.4.1.99999.3.7\", \"exact\": true },"
   "    { \"sysObjectId\": \"1.3.6.1.4.1.8072.3.2.10\", \"sysDescr\": \"^TestOS\" },"
   "    { \"probe\": [ \"1.3.6.1.4.1.99999.5.1.0\", { \"oid\": \"1.3.6.1.4.1.99999.5.2.0\", \"regex\": \"^T\" }, { \"subtree\": \"1.3.6.1.4.1.99999.6\" } ] }"
   "  ],"
   "  \"hardware\": {"
   "    \"productName\": ["
   "      { \"oid\": \"1.3.6.1.4.1.99999.1.1.0\", \"regex\": \"^Model: (\\\\S+)\" },"
   "      { \"sysObjectIdMap\": { \"1.3.6.1.4.1.99999.1\": \"Generic\", \"1.3.6.1.4.1.99999.1.5\": \"Model Five\" } },"
   "      { \"value\": \"Unknown model\" }"
   "    ],"
   "    \"productCode\": { \"oid\": \"1.3.6.1.4.1.99999.1.2.0\", \"map\": { \"1\": \"TD-100\", \"2\": \"TD-200\" } },"
   "    \"serialNumber\": { \"sysDescr\": \"S/N (\\\\w+)\" },"
   "    \"productVersion\": { \"walk\": \"1.3.6.1.4.1.99999.1.3.1.2\", \"pick\": \"index 2\", \"regex\": \"(\\\\d+)\\\\.(\\\\d+)\", \"format\": \"rev $1-$2\" }"
   "  },"
   "  \"firmware\": { \"name\": \"TestOS\", \"version\": { \"sysDescr\": \"Version ([0-9.]+)\" } },"
   "  \"interfaces\": {"
   "    \"physical\": [ { \"ifType\": [ 6, 117 ], \"name\": \"^port(\\\\d+)/(\\\\d+)$\", \"module\": 1, \"port\": 2 } ],"
   "    \"ignore\": [ { \"name\": \"^dummy\" } ]"
   "  },"
   "  \"metrics\": ["
   "    { \"name\": \"device.cpu.usage\", \"oid\": \"1.3.6.1.4.1.99999.2.1.0\", \"multiply\": -1, \"offset\": 100 },"
   "    { \"name\": \"Device.Memory.Usage\", \"free\": \"1.3.6.1.4.1.99999.2.2.0\", \"total\": { \"oid\": \"1.3.6.1.4.1.99999.2.3.0\", \"multiply\": 1024 } },"
   "    { \"name\": \"UPS.OnBattery\", \"oid\": \"1.3.6.1.4.1.99999.2.4.0\", \"map\": { \"5\": 1, \"*\": 0 } },"
   "    { \"name\": \"Vendor.Test.Label\", \"description\": \"Label\", \"type\": \"string\", \"oid\": \"1.3.6.1.4.1.99999.2.5.0\" }"
   "  ],"
   "  \"sensors\": ["
   "    { \"class\": \"Temperature\", \"oid\": \"1.3.6.1.4.1.99999.3.1.2\", \"divide\": 10, \"convert\": \"f-to-c\", \"skip\": [ -1, 32767 ], \"range\": [ -500, 2000 ],"
   "      \"description\": [ { \"oid\": \"1.3.6.1.4.1.99999.3.1.3\" }, { \"value\": \"Probe {index}\" } ], \"index\": \"^1\\\\.\","
   "      \"where\": [ { \"oid\": \"1.3.6.1.4.1.99999.3.1.4\", \"values\": [ 1, \"ok\" ] } ], \"high\": \"1.3.6.1.4.1.99999.3.1.5\", \"low\": 5 },"
   "    { \"class\": \"State\", \"id\": \"psu\", \"oid\": \"1.3.6.1.4.1.99999.4.1.2\", \"map\": { \"ok\": 0, \"2\": 1, \"3\": 2, \"*\": 3 } },"
   "    { \"class\": \"OpticalRxPower\", \"id\": \"sfp\", \"oid\": \"1.3.6.1.4.1.99999.4.2.2\", \"divide\": 1000, \"convert\": \"mw-to-dbm\", \"precision\": 2 }"
   "  ]"
   "}";

/**
 * Create profile from JSON text. Fragment "test-fragment" is available to the profile.
 */
static DeviceProfile *CreateProfile(const char *text, StringBuffer *error)
{
   json_error_t jsonError;
   json_t *json = json_loads(text, 0, &jsonError);
   AssertNotNull(json);
   json_t *fragment = json_loads(s_fragment, 0, &jsonError);
   AssertNotNull(fragment);
   DeviceProfile *profile = DeviceProfile::createFromJson(json,
      [fragment] (const char *name) -> json_t*
      {
         return !strcmp(name, "test-fragment") ? fragment : nullptr;
      }, error);
   json_decref(fragment);
   json_decref(json);
   return profile;
}

/**
 * Check that profile with given body (elements after mandatory ones) is rejected with error message containing given text
 */
static void AssertRejected(const char *header, const char *body, const wchar_t *expectedError)
{
   std::string text("{ ");
   text.append(header);
   text.append(body);
   text.append(" }");
   StringBuffer error;
   DeviceProfile *profile = CreateProfile(text.c_str(), &error);
   if ((profile != nullptr) || (wcsstr(error, expectedError) == nullptr))
      _tprintf(_T("\nProfile: %hs\nExpected error: %s\nActual error: %s\n"), text.c_str(), expectedError, error.cstr());
   AssertNull(profile);
   AssertNotNull(wcsstr(error, expectedError));
}

/**
 * Check floating point value
 */
static inline bool IsClose(double v1, double v2)
{
   return fabs(v1 - v2) < 0.0001;
}

/**
 * Test parsing and validation of device profiles
 */
static void TestProfileParsing()
{
   StartTest(L"Device profile - valid profile");
   StringBuffer error;
   DeviceProfile *profile = CreateProfile(s_validProfile, &error);
   if (profile == nullptr)
      _tprintf(_T("\nUnexpected error: %s\n"), error.cstr());
   AssertNotNull(profile);
   AssertEquals(profile->getName(), L"TEST-DEVICE");
   AssertEquals(profile->getVendor(), L"Test Vendor");
   AssertEquals(profile->getDeviceClass(), L"switch");
   AssertEquals(profile->getMatchBlocks().size(), 4);
   AssertEquals(profile->getProductName().size(), 3);
   AssertEquals(profile->getMetrics().size(), 5);   // 4 own and one from fragment
   AssertEquals(profile->getMetrics().get(0)->name.cstr(), L"Device.CPU.Usage");   // canonical character case
   AssertTrue(profile->getMetrics().get(4)->mode == ScalarMode::AGGREGATE);
   AssertTrue(profile->getMetrics().get(1)->mode == ScalarMode::MEMORY);
   AssertTrue(profile->getMetrics().get(3)->dataType == DCI_DT_STRING);
   AssertEquals(profile->getSensors().size(), 4);   // 3 own and one from fragment
   AssertEquals(profile->getSensors().get(3)->id.cstr(), L"shared");
   AssertEquals(profile->getSensors().get(0)->descriptions.size(), 2);
   AssertEquals(profile->getSensors().get(0)->filters.size(), 1);
   AssertTrue(profile->getSensors().get(0)->high.defined && !profile->getSensors().get(0)->high.constant);
   AssertTrue(profile->getSensors().get(0)->low.defined && profile->getSensors().get(0)->low.constant);
   AssertEquals(profile->getPhysicalPortRules().size(), 1);
   AssertEquals(profile->getPhysicalPortRules().get(0)->portGroup, 2);
   AssertEquals(profile->getIgnoredInterfaceRules().size(), 1);
   AssertTrue(profile->isUnconditional());
   EndTest();

   StartTest(L"Device profile - priority");
   AssertEquals(profile->getPriority(SNMP_ObjectId({ 1, 3, 6, 1, 4, 1, 99999, 1, 5 })), 108);        // prefix of 8 elements
   AssertEquals(profile->getPriority(SNMP_ObjectId({ 1, 3, 6, 1, 4, 1, 99999, 2, 1, 1, 4 })), 110);  // prefix of 10 elements
   AssertEquals(profile->getPriority(SNMP_ObjectId({ 1, 3, 6, 1, 4, 1, 99999, 3, 7 })), 110);        // exact match, 9 elements
   AssertEquals(profile->getPriority(SNMP_ObjectId({ 1, 3, 6, 1, 4, 1, 99999, 3, 7, 1 })), 0);
   AssertEquals(profile->getPriority(SNMP_ObjectId({ 1, 3, 6, 1, 4, 1, 99999, 2 })), 0);
   AssertEquals(profile->getPriority(SNMP_ObjectId({ 1, 3, 6, 1, 4, 1, 8072, 3, 2, 10 })), SHARED_OID_PRIORITY);
   AssertEquals(profile->getPriority(SNMP_ObjectId({ 1, 3, 6, 1, 4, 1, 8072, 3, 2, 8 })), 0);
   AssertEquals(profile->getPriority(SNMP_ObjectId()), SHARED_OID_PRIORITY);
   AssertEquals(profile->getPriority(SNMP_ObjectId({ 0, 0 })), SHARED_OID_PRIORITY);
   AssertEquals(profile->getPriority(SNMP_ObjectId({ 0, 0, 0, 0 })), SHARED_OID_PRIORITY);
   AssertEquals(profile->getPriority(SNMP_ObjectId({ 0, 10, 43, 6, 1, 4, 1 })), 0);
   AssertEquals(profile->getPriority(SNMP_ObjectId({ 1, 3, 6, 1, 4, 1, 9, 1, 1 })), 0);
   AssertTrue(IsSharedObjectId(SNMP_ObjectId({ 1, 3, 6, 1, 4, 1, 8072, 3, 2, 10 })));
   AssertTrue(IsSharedObjectId(SNMP_ObjectId({ 1, 3, 6, 1, 2, 1, 33 })));
   AssertTrue(IsSharedObjectId(SNMP_ObjectId({ 1, 3, 6, 1, 4, 1, 311, 1, 1, 3, 1, 2 })));
   AssertFalse(IsSharedObjectId(SNMP_ObjectId({ 1, 3, 6, 1, 4, 1, 99999 })));
   EndTest();

   StartTest(L"Device profile - string value sources");
   StringBuffer value;
   const ValueSourceList& productName = profile->getProductName();
   AssertTrue(productName.get(0)->process(L"  \"Model: TD-500 rev B\"\r\n", &value));
   AssertEquals(value.cstr(), L"TD-500");
   AssertFalse(productName.get(0)->process(L"no model here", &value));
   AssertEquals(productName.get(1)->lookupSysOid(SNMP_ObjectId({ 1, 3, 6, 1, 4, 1, 99999, 1, 5, 2 })), L"Model Five");
   AssertEquals(productName.get(1)->lookupSysOid(SNMP_ObjectId({ 1, 3, 6, 1, 4, 1, 99999, 1, 6 })), L"Generic");
   AssertNull(productName.get(1)->lookupSysOid(SNMP_ObjectId({ 1, 3, 6, 1, 4, 1, 99999, 2 })));
   AssertTrue(productName.get(2)->type == ValueSourceType::LITERAL);
   AssertTrue(profile->getProductCode().get(0)->process(L" 2 ", &value));
   AssertEquals(value.cstr(), L"TD-200");
   AssertFalse(profile->getProductCode().get(0)->process(L"3", &value));
   AssertTrue(profile->getSerialNumber().get(0)->process(L"TestOS Version 1.2.3, S/N AB12345 (c) Test Vendor", &value));
   AssertEquals(value.cstr(), L"AB12345");
   AssertEquals(profile->getProductVersion().get(0)->walkRow, 2);
   AssertTrue(profile->getProductVersion().get(0)->process(L"HW 4.07", &value));
   AssertEquals(value.cstr(), L"rev 4-07");
   AssertTrue(profile->getFirmwareVersion().get(0)->process(L"TestOS Version 1.2.3, S/N AB12345", &value));
   AssertEquals(value.cstr(), L"1.2.3");

   value = L"\t 'quoted \x01 text' \n";
   CleanupStringValue(&value);
   AssertEquals(value.cstr(), L"quoted   text");
   EndTest();

   StartTest(L"Device profile - numeric transformation");
   double n;
   const NumericTransform *cpu = &profile->getMetrics().get(0)->transform;
   AssertTrue(cpu->apply(L"96", &n));
   AssertTrue(IsClose(n, 4));
   AssertFalse(cpu->apply(L"n/a", &n));

   const NumericTransform *onBattery = &profile->getMetrics().get(2)->transform;
   AssertTrue(onBattery->apply(L"5", &n));
   AssertTrue(IsClose(n, 1));
   AssertTrue(onBattery->apply(L"3", &n));
   AssertTrue(IsClose(n, 0));

   const NumericTransform *temperature = &profile->getSensors().get(0)->transform;
   AssertTrue(temperature->apply(L"770", &n));   // 77.0 F
   AssertTrue(IsClose(n, 25));
   AssertTrue(temperature->apply(L" 77.0 F", &n));   // text with unit
   AssertTrue(IsClose(n, -13.5));
   AssertFalse(temperature->apply(L"-1", &n));       // skip value
   AssertFalse(temperature->apply(L"32767", &n));    // skip value
   AssertFalse(temperature->apply(L"5000", &n));     // out of range
   AssertFalse(temperature->apply(L"", &n));

   const NumericTransform *state = &profile->getSensors().get(1)->transform;
   AssertTrue(state->apply(L"OK", &n));    // map keys are not case sensitive
   AssertTrue(IsClose(n, 0));
   AssertTrue(state->apply(L"3", &n));
   AssertTrue(IsClose(n, 2));
   AssertTrue(state->apply(L"failed", &n));
   AssertTrue(IsClose(n, 3));

   const NumericTransform *rxPower = &profile->getSensors().get(2)->transform;
   AssertTrue(rxPower->apply(L"500", &n));   // 0.5 mW
   AssertTrue(IsClose(n, -3.0103));
   AssertFalse(rxPower->apply(L"0", &n));    // no signal

   AssertTrue(IsClose(ApplyUnitConversion(300.15, UnitConversion::K_TO_C), 27));
   AssertTrue(IsClose(ApplyUnitConversion(-10, UnitConversion::DBM_TO_MW), 0.1));
   AssertTrue(IsClose(GetEntitySensorMultiplier(9, 0), 1));       // units
   AssertTrue(IsClose(GetEntitySensorMultiplier(8, 0), 0.001));   // milli
   AssertTrue(IsClose(GetEntitySensorMultiplier(9, 2), 0.01));    // two decimal places
   AssertTrue(IsClose(GetEntitySensorMultiplier(10, 1), 100));    // kilo with one decimal place

   AssertTrue(ComputeMemoryValue(MemoryValue::USAGE, true, 250, false, 0, true, 1000, &n));
   AssertTrue(IsClose(n, 25));
   AssertTrue(ComputeMemoryValue(MemoryValue::USAGE, false, 0, true, 250, true, 1000, &n));
   AssertTrue(IsClose(n, 75));
   AssertTrue(ComputeMemoryValue(MemoryValue::TOTAL, true, 300, true, 700, false, 0, &n));
   AssertTrue(IsClose(n, 1000));
   AssertTrue(ComputeMemoryValue(MemoryValue::USED, false, 0, true, 250, true, 1000, &n));
   AssertTrue(IsClose(n, 750));
   AssertFalse(ComputeMemoryValue(MemoryValue::USAGE, true, 0, true, 0, false, 0, &n));
   AssertFalse(ComputeMemoryValue(MemoryValue::USAGE, true, 10, false, 0, false, 0, &n));

   wchar_t buffer[64];
   FormatMetricValue(41.2, DCI_DT_FLOAT, -1, buffer, 64);
   AssertEquals(buffer, L"41.2");
   FormatMetricValue(60.0, DCI_DT_FLOAT, -1, buffer, 64);
   AssertEquals(buffer, L"60");
   FormatMetricValue(-3.0103, DCI_DT_FLOAT, 2, buffer, 64);
   AssertEquals(buffer, L"-3.01");
   FormatMetricValue(-0.0001, DCI_DT_FLOAT, -1, buffer, 64);
   AssertEquals(buffer, L"0");
   FormatMetricValue(1319.6, DCI_DT_UINT, -1, buffer, 64);
   AssertEquals(buffer, L"1320");
   FormatMetricValue(8190976000.0, DCI_DT_UINT64, -1, buffer, 64);
   AssertEquals(buffer, L"8190976000");
   EndTest();

   delete profile;

   StartTest(L"Device profile - sensor metric names");
   wchar_t sensorClass[64], instance[64];
   int limit;
   AssertTrue(ParseSensorMetricName(L"Sensor.Temperature(1.2)", sensorClass, 64, instance, 64, &limit));
   AssertEquals(sensorClass, L"Temperature");
   AssertEquals(instance, L"1.2");
   AssertEquals(limit, 0);
   AssertTrue(ParseSensorMetricName(L"Sensor.Limit.High(Temperature,probe.1.2)", sensorClass, 64, instance, 64, &limit));
   AssertEquals(sensorClass, L"Temperature");
   AssertEquals(instance, L"probe.1.2");
   AssertEquals(limit, 1);
   AssertTrue(ParseSensorMetricName(L"Sensor.Limit.Low(Voltage, 7)", sensorClass, 64, instance, 64, &limit));
   AssertEquals(sensorClass, L"Voltage");
   AssertEquals(instance, L"7");
   AssertEquals(limit, -1);
   AssertFalse(ParseSensorMetricName(L"Device.CPU.Usage", sensorClass, 64, instance, 64, &limit));
   AssertFalse(ParseSensorMetricName(L"Sensor.Temperature", sensorClass, 64, instance, 64, &limit));
   AssertFalse(ParseSensorMetricName(L"Sensor.Temperature()", sensorClass, 64, instance, 64, &limit));
   AssertFalse(ParseSensorMetricName(L"Sensor.Limit.High(1.2)", sensorClass, 64, instance, 64, &limit));
   AssertNotNull(FindSensorClass(L"opticalrxpower"));
   AssertNull(FindSensorClass(L"Pressure"));
   AssertNotNull(FindScalarMetricClass(L"UPS.Battery.Charge"));
   AssertNull(FindScalarMetricClass(L"UPS.Battery"));
   EndTest();

   StartTest(L"Device profile - validation");
   static const char *header = "\"name\": \"T1\", \"vendor\": \"V\", \"class\": \"ups\", \"match\": { \"sysObjectId\": \"1.3.6.1.4.1.99999\" }";
   static const char *noMatch = "\"name\": \"T1\", \"vendor\": \"V\", \"class\": \"ups\"";
   static const char *noName = "\"vendor\": \"V\", \"class\": \"ups\", \"match\": { \"sysObjectId\": \"1.3.6.1.4.1.99999\" }";
   static const char *noClass = "\"name\": \"T1\", \"vendor\": \"V\", \"match\": { \"sysObjectId\": \"1.3.6.1.4.1.99999\" }";

   error.clear();
   profile = CreateProfile((std::string("{ ") + header + " }").c_str(), &error);
   AssertNotNull(profile);   // minimal profile is valid
   AssertEquals(profile->getPriority(SNMP_ObjectId({ 1, 3, 6, 1, 4, 1, 99999, 1 })), 107);
   delete profile;

   AssertRejected(noName, "", L"field \"name\" is missing");
   AssertRejected(noName, ", \"name\": \"lower-case\"", L"uppercase Latin letters");
   AssertRejected(noName, ", \"name\": \"NAME-THAT-IS-LONGER-THAN-32-CHARACTERS\"", L"longer than 32");
   AssertRejected(noClass, ", \"class\": \"toaster\"", L"unknown device class");
   AssertRejected(header, ", \"colour\": \"red\"", L"unknown field \"colour\"");
   AssertRejected(noMatch, "", L"match");
   AssertRejected(noMatch, ", \"match\": { \"sysObjectId\": \"1.3.6.1.4.1.8072.3.2.10\" }", L"requires \"sysDescr\" or \"probe\"");
   AssertRejected(noMatch, ", \"match\": { \"sysObjectId\": \"1.3.6.1.2.1.33\" }", L"requires \"sysDescr\" or \"probe\"");
   AssertRejected(noMatch, ", \"match\": { \"exact\": true }", L"requires \"sysDescr\" or \"probe\"");
   AssertRejected(noMatch, ", \"match\": { \"sysObjectId\": \"0.0\", \"sysDescr\": \"UPS\" }", L"omit \"sysObjectId\"");
   AssertRejected(noMatch, ", \"match\": { \"sysObjectId\": \"1.3.6.1.4.1.x\" }", L"invalid OID");
   AssertRejected(noMatch, ", \"match\": { \"sysObjectId\": \"1.3.6.1.4.1.99999\", \"sysDescr\": \"(unclosed\" }", L"invalid regular expression");
   AssertRejected(noMatch, ", \"match\": { \"sysObjectId\": \"1.3.6.1.4.1.99999\", \"sysdescr\": \"x\" }", L"unknown field \"sysdescr\"");
   AssertRejected(header, ", \"hardware\": { \"productName\": \"1.3.6.1.4.1.99999.1.0\" }", L"hardware.productName: JSON object expected");
   AssertRejected(header, ", \"hardware\": { \"productName\": { \"oid\": \"1.3.6.1.4.1.99999.1.0\", \"value\": \"x\" } }", L"exactly one of");
   AssertRejected(header, ", \"hardware\": { \"model\": { \"value\": \"x\" } }", L"unknown field \"model\"");
   AssertRejected(header, ", \"firmware\": { \"name\": \"OS\" }", L"\"version\" is missing");
   AssertRejected(header, ", \"firmware\": { \"version\": { \"value\": \"1\" }, \"platform\": \"no-such-platform\" }", L"not registered");
   AssertRejected(header, ", \"metrics\": [ { \"name\": \"Device.Cpu\", \"oid\": \"1.3.6.1.4.1.99999.1.0\" } ]", L"metrics[0]: unknown metric");
   AssertRejected(header, ", \"metrics\": [ { \"name\": \"Vendor.X\", \"oid\": \"1.3.6.1.4.1.99999.1.0\" } ]", L"\"description\" is mandatory");
   AssertRejected(header, ", \"metrics\": [ { \"name\": \"Device.CPU.Usage\" } ]", L"exactly one of");
   AssertRejected(header, ", \"metrics\": [ { \"name\": \"Device.CPU.Usage\", \"walk\": \"1.3.6.1.4.1.99999.1\" } ]", L"\"aggregate\"");
   AssertRejected(header, ", \"metrics\": [ { \"name\": \"Device.CPU.Usage\", \"oid\": \"1.3.6.1.4.1.99999.1.0\", \"divide\": 0 } ]", L"\"divide\" cannot be 0");
   AssertRejected(header, ", \"metrics\": [ { \"name\": \"Device.CPU.Usage\", \"oid\": \"1.3.6.1.4.1.99999.1.0\", \"devide\": 10 } ]", L"unknown field \"devide\"");
   AssertRejected(header, ", \"metrics\": [ { \"name\": \"Device.CPU.Usage\", \"used\": \"1.3.6.1.4.1.99999.1.0\", \"total\": \"1.3.6.1.4.1.99999.2.0\" } ]", L"only for metrics Device.Memory");
   AssertRejected(header, ", \"metrics\": [ { \"name\": \"Device.Memory.Usage\", \"used\": \"1.3.6.1.4.1.99999.1.0\" } ]", L"at least two");
   AssertRejected(header, ", \"sensors\": [ { \"class\": \"Pressure\", \"oid\": \"1.3.6.1.4.1.99999.1.1\" } ]", L"sensors[0]: unknown sensor class");
   AssertRejected(header, ", \"sensors\": [ { \"class\": \"State\", \"oid\": \"1.3.6.1.4.1.99999.1.1\" } ]", L"\"map\" is mandatory");
   AssertRejected(header, ", \"sensors\": [ { \"class\": \"Voltage\", \"id\": \"Bad_Id\", \"oid\": \"1.3.6.1.4.1.99999.1.1\" } ]", L"lowercase letters");
   AssertRejected(header, ", \"sensors\": [ { \"class\": \"Voltage\", \"oid\": \"1.3.6.1.4.1.99999.1.1\" }, { \"class\": \"Voltage\", \"oid\": \"1.3.6.1.4.1.99999.1.2\" } ]", L"sensors[1]: another sensor table of class Voltage");
   AssertRejected(header, ", \"sensors\": [ { \"class\": \"Voltage\", \"oid\": \"1.3.6.1.4.1.99999.1.1\", \"convert\": \"c-to-f\" } ]", L"\"convert\" should be one of");
   AssertRejected(header, ", \"sensors\": [ { \"class\": \"Temperature\", \"id\": \"shared\", \"oid\": \"1.3.6.1.4.1.99999.1.1\" } ], \"include\": [ \"test-fragment\" ]", L"include/test-fragment.json: sensors[0]: another sensor table");
   AssertRejected(header, ", \"include\": [ \"no-such-fragment\" ]", L"shared fragment \"no-such-fragment\" not found");
   AssertRejected(header, ", \"interfaces\": { \"physical\": [ { \"port\": 1 } ] }", L"at least one of \"ifType\" and \"name\"");
   AssertRejected(header, ", \"interfaces\": { \"ignore\": [ { \"name\": \"^lo\", \"port\": 1 } ] }", L"unknown field \"port\"");
   EndTest();
}

/**
 * Test device profiles
 */
void TestDeviceProfiles()
{
   TestProfileParsing();
}
