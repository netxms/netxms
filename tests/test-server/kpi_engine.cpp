/*
** NetXMS - Network Management System
** Copyright (C) 2003-2026 Raden Solutions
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
** File: kpi_engine.cpp
**
** Tests for KPI engine: engine cycle with direct computation provider, settlement, mirrored DCIs,
** recomputation, computation of history on request and checks of provider output.
**
**/

#include <nms_common.h>
#include <nms_util.h>
#include <nxcpapi.h>
#include <nms_core.h>
#include <nms_users.h>
#include <testtools.h>
#include <cmath>

#define TZ_RULE "EET-2EEST,M3.5.0/3,M10.5.0/4"

#define START_20260327  1774562400   // 2026-03-26 22:00:00 UTC
#define START_20260328  1774648800   // 2026-03-27 22:00:00 UTC
#define START_20260329  1774735200   // 2026-03-28 22:00:00 UTC, day of switch to daylight saving time (23 hours)
#define START_20260330  1774818000   // 2026-03-29 21:00:00 UTC
#define START_20260331  1774904400   // 2026-03-30 21:00:00 UTC

#define START_20260410  1775779200   // 2026-04-10 00:00:00 UTC

#define SAMPLE_INTERVAL 900

/**
 * Offset added by test provider to its result (changed to make the method nondeterministic)
 */
static double s_providerOffset = 0;

/**
 * Set to make test provider report that it could not compute the day
 */
static bool s_providerFails = false;

/**
 * Set to make test provider wait within computation until it is released
 */
static bool s_providerWaits = false;
static Condition s_providerEntered(true);
static Condition s_providerReleased(true);

/**
 * Test provider: result does not depend on input
 */
class TestProvider : public ComputationProvider
{
public:
   const wchar_t *id() const override { return L"test-engine"; }
   const wchar_t *version() const override { return L"1"; }
   const wchar_t *displayName() const override { return L"Test provider"; }
   bool isCommercial() const override { return false; }
   double coverageLevel() const override { return 0; }

   bool compute(const ComputationInput& input, ComputationOutput *output) override
   {
      if (s_providerWaits)
      {
         s_providerEntered.set();
         s_providerReleased.wait(120000);
      }
      if (s_providerFails)
      {
         Set(output, EnergyComponent::EDC_GROSS, 1);   // partial output must not be recorded
         return false;
      }
      Set(output, EnergyComponent::EDC_GROSS, 100 + s_providerOffset);
      Set(output, EnergyComponent::WIN, 5);
      Set(output, EnergyComponent::WIN_FRE, 7);    // exceeds water input
      Set(output, EnergyComponent::REUSE, INFINITY);
      output->components[static_cast<int>(EnergyComponent::EDC_GROSS)].attributes.methodId = 999999;   // replaced by the engine
      return true;
   }

   static void Set(ComputationOutput *output, EnergyComponent component, double value)
   {
      ComponentValue *c = &output->components[static_cast<int>(component)];
      c->value = value;
      c->attributes = SampleAttributes();
   }
};

/**
 * Create power domain of given type within facility
 */
static shared_ptr<PowerDomain> CreateDomain(const shared_ptr<Facility>& facility, const wchar_t *name, const char *type)
{
   json_t *attributes = json_pack("{s:s}", "domainType", type);
   AssertNotNull(attributes);
   shared_ptr<PowerDomain> domain = make_shared<PowerDomain>(name, attributes);
   json_decref(attributes);
   NetObjInsert(domain, true, false);
   AssertTrue(NetObj::linkObjects(facility, domain));
   return domain;
}

/**
 * Create energy counter DCI bound to given power domain
 */
static shared_ptr<DCItem> CreateCounter(const shared_ptr<Collector>& owner, const wchar_t *tag, uint32_t relatedObject)
{
   DCItem *dci = new DCItem(CreateUniqueId(IDG_ITEM), L"Dummy", DS_INTERNAL, DCI_DT_FLOAT, DC_POLLING_SCHEDULE_CUSTOM, L"900",
         DC_RETENTION_POLICY, nullptr, owner, tag, tag);
   dci->setUnitName(L"kWh");
   dci->setRelatedObject(relatedObject);
   dci->setStatus(ITEM_STATUS_DISABLED, false);
   AssertTrue(owner->addDCObject(dci));
   shared_ptr<DCObject> object = owner->getDCObjectById(dci->getId(), 0);
   AssertNotNull(object.get());
   return static_pointer_cast<DCItem>(object);
}

/**
 * Store history of energy counter with one sample every 15 minutes: counter grows by given increment per sample and
 * is replaced by a new one (restarts from zero) at given moment. Returns number of samples.
 */
static size_t StoreCounterHistory(const shared_ptr<DCItem>& dci, time_t from, time_t to, double increment, time_t replacedAt, double value = 1000)
{
   size_t count = 0;
   for(time_t t = from; t <= to; t += SAMPLE_INTERVAL)
   {
      if (t == replacedAt)
         value = 0;
      wchar_t buffer[64];
      nx_swprintf(buffer, 64, L"%.15g", value);
      bool updateStatus;
      AssertEquals(static_cast<int>(dci->processNewValue(Timestamp::fromTime(t), buffer, &updateStatus, true)), static_cast<int>(DCE_SUCCESS));
      value += increment;
      count++;
   }
   return count;
}

/**
 * Wait for background database writers to store expected number of samples within [from, to]
 */
static void WaitForSamples(const DCItem& dci, time_t from, time_t to, size_t expectedCount, std::vector<AttributedSample>& samples)
{
   for(int i = 0; i < 300; i++)
   {
      AssertTrue(ReadAttributedSamples(dci, Timestamp::fromTime(from), Timestamp::fromTime(to), samples));
      if (samples.size() == expectedCount)
         return;
      ThreadSleepMs(100);
   }
   AssertEquals(static_cast<int>(samples.size()), static_cast<int>(expectedCount));
}

/**
 * Wait for sample of mirrored DCI at given moment to get given value
 */
static void WaitForMirrorValue(const DCItem& dci, time_t timestamp, double expectedValue, AttributedSample *sample)
{
   std::vector<AttributedSample> samples;
   for(int i = 0; i < 300; i++)
   {
      AssertTrue(ReadAttributedSamples(dci, Timestamp::fromTime(timestamp), Timestamp::fromTime(timestamp), samples));
      if ((samples.size() == 1) && (fabs(samples[0].value - expectedValue) < 1e-6))
      {
         *sample = samples[0];
         return;
      }
      ThreadSleepMs(100);
   }
   AssertEquals(static_cast<int>(samples.size()), 1);
   AssertTrue(fabs(samples[0].value - expectedValue) < 1e-6);
}

/**
 * Set metering profile record
 */
static void SetProfile(const Facility& facility, const wchar_t *slotTag, SlotState state, int32_t expectedBindings)
{
   MeteringProfileRecord record;
   memset(&record, 0, sizeof(record));
   wcscpy(record.slotTag, slotTag);
   record.state = state;
   record.expectedBindings = expectedBindings;
   record.summingDomainType = -1;
   AssertEquals(SetMeteringProfileRecord(facility, record, nullptr), RCC_SUCCESS);
}

/**
 * Read record of given component for given day
 */
static KpiDailyRecord ReadRecord(uint32_t facilityId, int32_t day, EnergyComponent component)
{
   std::vector<KpiDailyRecord> records;
   AssertTrue(ReadKpiDailyRecords(facilityId, day, day, &records));
   AssertEquals(static_cast<int>(records.size()), ENERGY_COMPONENT_COUNT);
   return records[static_cast<int>(component)];
}

/**
 * Check value of a record
 */
static void AssertRecord(uint32_t facilityId, int32_t day, EnergyComponent component, double value, SampleQuality quality, KpiDayState state)
{
   KpiDailyRecord r = ReadRecord(facilityId, day, component);
   AssertEquals(static_cast<int>(r.attributes.quality), static_cast<int>(quality));
   AssertEquals(static_cast<int>(r.state), static_cast<int>(state));
   if (quality == SampleQuality::MISSING)
      AssertTrue(std::isnan(r.value));
   else
      AssertTrue(fabs(r.value - value) < 1e-6);
}

/**
 * Rename database table, to make reads of it fail
 */
static void RenameTable(const wchar_t *oldName, const wchar_t *newName)
{
   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
   bool success = DBRenameTable(hdb, oldName, newName);
   DBConnectionPoolReleaseConnection(hdb);
   AssertTrue(success);
}

/**
 * Get number of rows returned by a "SELECT count(*)" query
 */
static int CountRows(const wchar_t *query)
{
   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
   DB_RESULT hResult = DBSelect(hdb, query);
   AssertNotNull(hResult);
   int count = DBGetFieldLong(hResult, 0, 0);
   DBFreeResult(hResult);
   DBConnectionPoolReleaseConnection(hdb);
   return count;
}

/**
 * Wait until given number of events of given code from given facility, with message matching given pattern, is in event log;
 * returns number found
 */
static int WaitForEvents(uint32_t facilityId, uint32_t eventCode, const wchar_t *messagePattern, int expectedCount)
{
   StringBuffer query(L"SELECT count(*) FROM event_log WHERE event_source=");
   query.append(facilityId).append(L" AND event_code=").append(eventCode).append(L" AND event_message LIKE '").append(messagePattern).append(L"'");
   int count = 0;
   for(int i = 0; (i < 300) && (count < expectedCount); i++)
   {
      ThreadSleepMs(100);
      count = CountRows(query);
   }
   return count;
}

/**
 * Wait until alarm about missing component of given facility is present or absent
 */
static bool WaitForOutageAlarm(uint32_t facilityId, const wchar_t *component, bool present)
{
   wchar_t key[128];
   nx_swprintf(key, 128, L"KPI_COMPONENT_MISSING_0x%08X_%s", facilityId, component);
   for(int i = 0; i < 300; i++)
   {
      bool found = false;
      unique_ptr<ObjectArray<Alarm>> alarms(GetAlarms(facilityId));
      for(int j = 0; j < alarms->size(); j++)
         if (!wcsicmp(alarms->get(j)->getKey(), key))
            found = true;
      if (found == present)
         return true;
      ThreadSleepMs(100);
   }
   return false;
}

/**
 * Find mirrored DCI of facility by system tag
 */
static shared_ptr<DCItem> FindMirror(const Facility& facility, const wchar_t *systemTag)
{
   shared_ptr<DCObject> dci = facility.getDCObjectByFilter(
      [systemTag] (DCObject *object) -> bool { return !wcscmp(object->getSystemTag().cstr(), systemTag); });
   AssertNotNull(dci.get());
   AssertEquals(dci->getDataSource(), DS_COMPUTED);
   return static_pointer_cast<DCItem>(dci);
}

/**
 * Create facility in UTC with one PDU and IT energy metered at PDU level. All other slots are not declared.
 */
static shared_ptr<Facility> CreateOutageTestFacility(const wchar_t *name, shared_ptr<PowerDomain> *pdu, const char *providerId = "kpidirect")
{
   json_t *attributes = json_pack("{s:s}", "providerId", providerId);
   shared_ptr<Facility> facility = make_shared<Facility>(name, attributes);
   json_decref(attributes);
   NetObjInsert(facility, true, false);
   AssertEquals(facility->setTimeZone(L"UTC", L"UTC0"), RCC_SUCCESS);
   wchar_t pduName[64];
   nx_swprintf(pduName, 64, L"%s-pdu", name);
   *pdu = CreateDomain(facility, pduName, "PDU");
   SetProfile(*facility, L"eed.eit", SlotState::METERED, 1);
   return facility;
}

/**
 * Test events for metering outages
 */
static void TestMeteringOutageEvents()
{
   StartTest(L"KPI engine - metering outage events");

   shared_ptr<PowerDomain> pdu;
   shared_ptr<Facility> facility = CreateOutageTestFacility(L"kpi-outage-facility", &pdu);
   uint32_t id = facility->getId();
   shared_ptr<Collector> meter = make_shared<Collector>(L"kpi-outage-meter");
   NetObjInsert(meter, true, false);
   AssertTrue(NetObj::linkObjects(facility, meter));
   shared_ptr<DCItem> counter = CreateCounter(meter, L"eed.eit", pdu->getId());

   // History covers 2026-04-10 and 2026-04-11. First cycle computes days from 2026-04-06: outage that is already over is
   // reported once, slots that are not declared are not reported.
   std::vector<AttributedSample> samples;
   size_t count = StoreCounterHistory(counter, START_20260410 - 7200, START_20260410 + 2 * 86400 + 7200, 1, 0);
   WaitForSamples(*counter, START_20260410 - 7200, START_20260410 + 2 * 86400 + 7200, count, samples);
   RunKpiEngineCycle(START_20260410 + 2 * 86400 + 5400);
   AssertRecord(id, 20260409, EnergyComponent::EIT, 0, SampleQuality::MISSING, KpiDayState::PROVISIONAL);
   AssertRecord(id, 20260411, EnergyComponent::EIT, 96, SampleQuality::MEASURED, KpiDayState::PROVISIONAL);
   AssertRecord(id, 20260411, EnergyComponent::EDC_GROSS, 0, SampleQuality::MISSING, KpiDayState::PROVISIONAL);
   AssertEquals(WaitForEvents(id, EVENT_KPI_COMPONENT_RESTORED, L"Component EIT is no longer missing on day 20260410 (days lost: 4)", 1), 1);
   AssertEquals(WaitForEvents(id, EVENT_KPI_COMPONENT_MISSING, L"%", 1), 1);
   wchar_t pattern[256];
   nx_swprintf(pattern, 256, L"No value of component EIT for day 20260406: meter data is not usable: kpi-outage-meter / eed.eit _%u_: TOO_FEW_SAMPLES", counter->getId());
   AssertEquals(WaitForEvents(id, EVENT_KPI_COMPONENT_MISSING, pattern, 1), 1);
   AssertTrue(WaitForOutageAlarm(id, L"EIT", false));

   // Meter is silent for two days: one event and alarm
   RunKpiEngineCycle(START_20260410 + 3 * 86400 + 5400);
   AssertEquals(WaitForEvents(id, EVENT_KPI_COMPONENT_MISSING, L"No value of component EIT for day 20260412: %: UNCOVERED_TIME", 1), 1);
   AssertTrue(WaitForOutageAlarm(id, L"EIT", true));
   RunKpiEngineCycle(START_20260410 + 4 * 86400 + 5400);
   AssertRecord(id, 20260413, EnergyComponent::EIT, 0, SampleQuality::MISSING, KpiDayState::PROVISIONAL);

   // Late data from replaced meter: first day of the outage stays lost
   time_t from = START_20260410 + 2 * 86400 + 7200 + SAMPLE_INTERVAL;
   time_t to = START_20260410 + 4 * 86400 + 7200;
   count = StoreCounterHistory(counter, from, to, 1, 0, 0);
   WaitForSamples(*counter, from, to, count, samples);
   RunKpiEngineCycle(START_20260410 + 4 * 86400 + 5400);
   AssertRecord(id, 20260412, EnergyComponent::EIT, 0, SampleQuality::MISSING, KpiDayState::PROVISIONAL);
   AssertRecord(id, 20260413, EnergyComponent::EIT, 96, SampleQuality::MEASURED, KpiDayState::PROVISIONAL);
   AssertEquals(WaitForEvents(id, EVENT_KPI_COMPONENT_RESTORED, L"Component EIT is no longer missing on day 20260413 (days lost: 1)", 1), 1);
   AssertEquals(WaitForEvents(id, EVENT_KPI_COMPONENT_MISSING, L"%", 2), 2);
   AssertTrue(WaitForOutageAlarm(id, L"EIT", false));

   // Last recorded day gets a value by recomputation on request
   RunKpiEngineCycle(START_20260410 + 5 * 86400 + 5400);
   AssertEquals(WaitForEvents(id, EVENT_KPI_COMPONENT_MISSING, L"No value of component EIT for day 20260414: %", 1), 1);
   double value = static_cast<double>(count);
   from = to + SAMPLE_INTERVAL;
   to += 86400;
   count = StoreCounterHistory(counter, from, to, 1, 0, value);
   WaitForSamples(*counter, from, to, count, samples);
   AssertEquals(RecomputeKpiDays(*facility, 20260414, 20260414, L"Late data", nullptr), RCC_SUCCESS);
   AssertRecord(id, 20260414, EnergyComponent::EIT, 96, SampleQuality::MEASURED, KpiDayState::PROVISIONAL);
   AssertEquals(WaitForEvents(id, EVENT_KPI_COMPONENT_RESTORED, L"Component EIT is no longer missing on day 20260414 (days lost: 0)", 1), 1);
   AssertTrue(WaitForOutageAlarm(id, L"EIT", false));

   // Slot is not declared anymore
   RunKpiEngineCycle(START_20260410 + 6 * 86400 + 5400);
   AssertEquals(WaitForEvents(id, EVENT_KPI_COMPONENT_MISSING, L"No value of component EIT for day 20260415: %", 1), 1);
   SetProfile(*facility, L"eed.eit", SlotState::ABSENT, 0);
   RunKpiEngineCycle(START_20260410 + 6 * 86400 + 5400);
   AssertRecord(id, 20260415, EnergyComponent::EIT, 0, SampleQuality::MISSING, KpiDayState::PROVISIONAL);
   AssertEquals(WaitForEvents(id, EVENT_KPI_COMPONENT_RESTORED, L"%", 4), 4);
   AssertEquals(WaitForEvents(id, EVENT_KPI_COMPONENT_MISSING, L"%", 4), 4);

   // Computation of history reports only the state of the last recorded day
   facility = CreateOutageTestFacility(L"kpi-outage-history-facility", &pdu);
   id = facility->getId();
   int32_t computedDays;
   AssertEquals(ComputeKpiDays(*facility, 20260401, 20260410, &computedDays), RCC_SUCCESS);
   AssertEquals(computedDays, 10);
   AssertEquals(WaitForEvents(id, EVENT_KPI_COMPONENT_MISSING,
      L"No value of component EIT for day 20260410: number of bound meters differs from the metering profile (0 bound)", 1), 1);
   AssertEquals(ComputeKpiDays(*facility, 20260320, 20260331, &computedDays), RCC_SUCCESS);
   AssertEquals(computedDays, 12);
   AssertTrue(WaitForOutageAlarm(id, L"EIT", true));
   AssertEquals(WaitForEvents(id, EVENT_KPI_COMPONENT_MISSING, L"%", 1), 1);

   EndTest();
}

/**
 * Test provider that declares context slots and model parameters
 */
class DeclaringProvider : public ComputationProvider
{
private:
   const wchar_t *m_id;
   std::vector<const wchar_t*> m_slots;
   std::vector<ModelParameterDefinition> m_parameters;

public:
   DeclaringProvider(const wchar_t *id, const std::vector<const wchar_t*>& slots, const std::vector<ModelParameterDefinition>& parameters) :
      m_id(id), m_slots(slots), m_parameters(parameters) { }

   const wchar_t *id() const override { return m_id; }
   const wchar_t *version() const override { return L"1"; }
   const wchar_t *displayName() const override { return L"Declaring provider"; }
   bool isCommercial() const override { return false; }
   std::vector<const wchar_t*> contextSlots() const override { return m_slots; }
   std::vector<ModelParameterDefinition> modelParameters() const override { return m_parameters; }
   bool compute(const ComputationInput& input, ComputationOutput *output) override { return true; }
};

/**
 * Check that provider with given declarations is rejected
 */
static void CheckRejectedProvider(const std::vector<const wchar_t*>& slots, const std::vector<ModelParameterDefinition>& parameters)
{
   AssertFalse(RegisterComputationProvider(make_shared<DeclaringProvider>(L"test-rejected", slots, parameters)));
   AssertNull(FindComputationProvider(L"test-rejected").get());
}

/**
 * Find provider in KPI catalog
 */
static json_t *FindCatalogProvider(json_t *catalog, const char *id)
{
   size_t i;
   json_t *provider;
   json_array_foreach(json_object_get(catalog, "providers"), i, provider)
   {
      if (!strcmp(json_object_get_string_utf8(provider, "id", ""), id))
         return provider;
   }
   return nullptr;
}

/**
 * Test declaration of context slots and model parameters by computation providers
 */
void TestKpiProviderDeclarations()
{
   StartTest(_T("KPI provider - declaration of additional inputs"));

   const ModelParameterDefinition linear = { L"loss.linear", L"", L"Linear loss coefficient", ModelParameterScope::POWER_DOMAIN };
   const ModelParameterDefinition base = { L"base_load", L"kW", L"Base load", ModelParameterScope::FACILITY };
   const std::vector<const wchar_t*> noSlots;
   const std::vector<ModelParameterDefinition> noParameters;

   CheckRejectedProvider({ L"no.such.slot" }, noParameters);
   CheckRejectedProvider({ L"eed.eit" }, noParameters);   // feeds a component
   CheckRejectedProvider({ L"cooling.energy" }, noParameters);   // part of metering profile
   CheckRejectedProvider({ L"env.temp.ambient" }, noParameters);   // deferred
   CheckRejectedProvider({ L"eed.ren" }, noParameters);   // retired
   CheckRejectedProvider({ L"power.feed", L"power.feed" }, noParameters);
   CheckRejectedProvider(noSlots, { linear, linear });
   CheckRejectedProvider(noSlots, { { L"", L"", L"", ModelParameterScope::FACILITY } });
   CheckRejectedProvider(noSlots, { { L"loss linear", L"", L"", ModelParameterScope::FACILITY } });
   CheckRejectedProvider(noSlots, { { L"a123456789b123456789c123456789d123456789e123456789f123456789g123", L"", L"", ModelParameterScope::FACILITY } });

   AssertTrue(RegisterComputationProvider(make_shared<DeclaringProvider>(L"test-declaring",
      std::vector<const wchar_t*>({ L"power.feed", L"env.temp.outdoor" }), std::vector<ModelParameterDefinition>({ linear, base }))));

   json_t *catalog = GetKpiCatalog();
   json_t *provider = FindCatalogProvider(catalog, "test-declaring");
   AssertNotNull(provider);
   json_t *slots = json_object_get(provider, "contextSlots");
   AssertEquals(json_array_size(slots), static_cast<size_t>(2));
   AssertEquals(json_string_value(json_array_get(slots, 1)), "env.temp.outdoor");
   json_t *parameters = json_object_get(provider, "modelParameters");
   AssertEquals(json_array_size(parameters), static_cast<size_t>(2));
   json_t *parameter = json_array_get(parameters, 0);
   AssertEquals(json_string_value(json_object_get(parameter, "name")), "loss.linear");
   AssertTrue(json_is_null(json_object_get(parameter, "unit")));
   AssertEquals(json_string_value(json_object_get(parameter, "scope")), "POWER_DOMAIN");
   parameter = json_array_get(parameters, 1);
   AssertEquals(json_string_value(json_object_get(parameter, "unit")), "kW");
   AssertEquals(json_string_value(json_object_get(parameter, "scope")), "FACILITY");

   provider = FindCatalogProvider(catalog, "kpidirect");
   AssertNotNull(provider);
   AssertEquals(json_array_size(json_object_get(provider, "contextSlots")), static_cast<size_t>(0));
   AssertEquals(json_array_size(json_object_get(provider, "modelParameters")), static_cast<size_t>(0));
   json_decref(catalog);

   EndTest();
}

/**
 * Test provider that uses context series and keeps last input
 */
class ContextProvider : public ComputationProvider
{
public:
   ComputationInput lastInput;
   int callCount = 0;

   const wchar_t *id() const override { return L"test-context"; }
   const wchar_t *version() const override { return L"1"; }
   const wchar_t *displayName() const override { return L"Context provider"; }
   bool isCommercial() const override { return false; }
   std::vector<const wchar_t*> contextSlots() const override { return { L"power.feed", L"env.temp.outdoor" }; }

   bool compute(const ComputationInput& input, ComputationOutput *output) override
   {
      lastInput = input;
      callCount++;
      return true;
   }
};

/**
 * Store one value of DCI for given moment
 */
static void StoreValue(const shared_ptr<DCItem>& dci, time_t timestamp, const wchar_t *value)
{
   bool updateStatus;
   AssertEquals(static_cast<int>(dci->processNewValue(Timestamp::fromTime(timestamp), value, &updateStatus, true)), static_cast<int>(DCE_SUCCESS));
}

/**
 * Test supply of context series to computation provider
 */
static void TestContextSeries()
{
   StartTest(L"KPI engine - context series");

   shared_ptr<ContextProvider> provider = make_shared<ContextProvider>();
   AssertTrue(RegisterComputationProvider(provider));

   shared_ptr<PowerDomain> pdu;
   shared_ptr<Facility> facility = CreateOutageTestFacility(L"kpi-context-facility", &pdu, "test-context");
   uint32_t id = facility->getId();
   shared_ptr<PowerDomain> ups = CreateDomain(facility, L"kpi-context-ups", "UPS");
   shared_ptr<Collector> meter = make_shared<Collector>(L"kpi-context-meter");
   NetObjInsert(meter, true, false);
   AssertTrue(NetObj::linkObjects(facility, meter));
   shared_ptr<DCItem> energy = CreateCounter(meter, L"eed.eit", pdu->getId());
   shared_ptr<DCItem> feed = CreateCounter(meter, L"power.feed", ups->getId());
   feed->setUnitName(L"W");
   shared_ptr<DCItem> output = CreateCounter(meter, L"power.out", ups->getId());
   output->setUnitName(L"kW");
   shared_ptr<DCItem> temperature = CreateCounter(meter, L"env.temp.outdoor", id);
   temperature->setUnitName(L"\x00B0" L"C");

   // Facility with the same outdoor temperature and provider that does not declare it
   shared_ptr<Facility> directFacility = CreateOutageTestFacility(L"kpi-context-direct-facility", &pdu);
   shared_ptr<DCItem> directTemperature = CreateCounter(meter, L"env.temp.outdoor", directFacility->getId());
   directTemperature->setUnitName(L"\x00B0" L"C");

   // Last day computed by the cycle is 2026-04-11
   time_t dayStart = START_20260410 + 86400, dayEnd = dayStart + 86400;
   time_t now = dayEnd + 5400;
   std::vector<AttributedSample> samples;
   shared_ptr<DCItem> items[] = { energy, feed, output, temperature };
   for(const shared_ptr<DCItem>& dci : items)
      StoreCounterHistory(dci, dayStart - 7200, dayEnd + 7200, 0, 0, (dci == temperature) ? -12.5 : 5000);
   for(const shared_ptr<DCItem>& dci : items)
      WaitForSamples(*dci, dayStart - 7200, dayEnd + 7200, 113, samples);

   RunKpiEngineCycle(now);
   const ComputationInput& input = provider->lastInput;
   AssertTrue(input.dayStart == dayStart);
   AssertEquals(static_cast<int>(input.series.size()), 1);
   AssertEquals(input.series[0].binding.dciId, energy->getId());
   AssertEquals(static_cast<int>(input.profile.size()), 1);
   AssertTrue(input.modelParameters.empty());

   // Only declared slots, with samples of the day and one hour around it
   AssertEquals(static_cast<int>(input.contextSeries.size()), 2);
   const ContextSeries *s = &input.contextSeries[0];
   AssertEquals(s->binding.dciId, feed->getId());
   AssertEquals(static_cast<int>(s->binding.component), -1);
   AssertTrue(s->binding.role == BindingRole::PRIMARY);
   AssertTrue(s->binding.unitFactor == 0.001);
   AssertEquals(s->binding.bindingObjectId, ups->getId());
   AssertEquals(s->domainType, static_cast<int32_t>(POWER_DOMAIN_UPS));
   AssertEquals(static_cast<int>(s->samples.size()), 105);
   s = &input.contextSeries[1];
   AssertEquals(s->binding.dciId, temperature->getId());
   AssertEquals(s->binding.bindingObjectId, id);
   AssertEquals(s->domainType, -1);
   AssertEquals(static_cast<int>(s->samples.size()), 105);
   AssertTrue(s->samples[0].value == -12.5);

   // Unchanged input is not computed again; late sample of undeclared slot does not change the input
   KpiDailyRecord record = ReadRecord(id, 20260411, EnergyComponent::EIT);
   KpiDailyRecord directRecord = ReadRecord(directFacility->getId(), 20260411, EnergyComponent::EIT);
   int callCount = provider->callCount;
   StoreValue(output, dayStart + 43260, L"1");
   WaitForSamples(*output, dayStart - 7200, dayEnd + 7200, 114, samples);
   RunKpiEngineCycle(now);
   AssertEquals(provider->callCount, callCount);

   // Late sample of declared slot does; it is outside of the margin of other days, so only one day is computed
   StoreValue(temperature, dayStart + 43260, L"-13");
   StoreValue(directTemperature, dayStart + 43260, L"-13");
   WaitForSamples(*temperature, dayStart - 7200, dayEnd + 7200, 114, samples);
   WaitForSamples(*directTemperature, dayStart - 7200, dayEnd + 7200, 1, samples);
   RunKpiEngineCycle(now);
   AssertEquals(provider->callCount, callCount + 1);
   AssertEquals(static_cast<int>(provider->lastInput.contextSeries[1].samples.size()), 106);
   AssertTrue(strcmp(ReadRecord(id, 20260411, EnergyComponent::EIT).inputDigest, record.inputDigest) != 0);
   AssertEquals(ReadRecord(directFacility->getId(), 20260411, EnergyComponent::EIT).inputDigest, directRecord.inputDigest);

   EndTest();
}

/**
 * Test provider that reports first model parameter as IT energy and keeps last input
 */
class ParameterProvider : public ComputationProvider
{
public:
   ComputationInput lastInput;
   int callCount = 0;

   const wchar_t *id() const override { return L"test-parameters"; }
   const wchar_t *version() const override { return L"1"; }
   const wchar_t *displayName() const override { return L"Parameter provider"; }
   bool isCommercial() const override { return false; }
   std::vector<const wchar_t*> contextSlots() const override { return { L"power.out" }; }
   std::vector<ModelParameterDefinition> modelParameters() const override
   {
      return {
         { L"site.base", L"kW", L"Base load", ModelParameterScope::FACILITY },
         { L"loss.b", L"", L"Linear loss", ModelParameterScope::POWER_DOMAIN },
         { L"loss.a", L"kW", L"Constant loss", ModelParameterScope::POWER_DOMAIN }
      };
   }

   bool compute(const ComputationInput& input, ComputationOutput *output) override
   {
      lastInput = input;
      callCount++;
      ComponentValue& eit = output->components[static_cast<int>(EnergyComponent::EIT)];
      if (!input.modelParameters.empty())
      {
         eit.value = input.modelParameters[0].values[0].value;
         eit.attributes.quality = SampleQuality::ESTIMATED;
         eit.attributes.completeness = 1;
         output->eitBasis.lowest = 0;
         output->eitBasis.share[0] = 1;
         return true;
      }

      ComputationDiagnostic d;
      d.component = static_cast<int16_t>(EnergyComponent::EIT);
      d.dciId = 0;
      d.code = ComputationDiagnosticCode::MODEL_PARAMETER_MISSING;
      d.from = 0;
      d.to = 0;
      d.detail = NAN;
      wcscpy(d.inputName, L"loss.a");
      output->diagnostics.push_back(d);
      d.component = static_cast<int16_t>(EnergyComponent::EDC_GROSS);
      d.code = ComputationDiagnosticCode::CONTEXT_INPUT_MISSING;
      wcscpy(d.inputName, L"power.out");
      output->diagnostics.push_back(d);
      return true;
   }
};

/**
 * Add set of model parameters for test provider
 */
static uint32_t AddParameters(const Facility& facility, uint32_t objectId, int32_t effectiveFrom, const std::vector<ModelParameterValue>& values, uint32_t *id)
{
   StringBuffer errorText;
   uint32_t rcc = AddModelParameterSet(facility, L"test-parameters", objectId, effectiveFrom, values, L" fit ", nullptr, id, &errorText);
   AssertTrue(errorText.isEmpty() == (rcc == RCC_SUCCESS));
   return rcc;
}

/**
 * Describe sets of model parameters in force on given day as "object:set ID" list
 */
static StringBuffer ParametersInForce(uint32_t facilityId, int32_t day)
{
   std::vector<ModelParameterSetRecord> sets;
   AssertTrue(LoadModelParameterSets(facilityId, &sets));
   StringBuffer text;
   for(const ModelParameterSetRecord *r : GetModelParameterSetsInForce(sets, L"test-parameters", day))
      text.append(r->objectId).append(L':').append(r->id).append(L' ');
   return text;
}

/**
 * Test storage of model parameters and their supply to computation provider
 */
static void TestModelParameters()
{
   StartTest(L"KPI model parameters - validation");

   shared_ptr<ParameterProvider> provider = make_shared<ParameterProvider>();
   AssertTrue(RegisterComputationProvider(provider));
   shared_ptr<PowerDomain> pdu, otherPdu;
   shared_ptr<Facility> facility = CreateOutageTestFacility(L"kpi-parameter-facility", &pdu, "test-parameters");
   shared_ptr<Facility> otherFacility = CreateOutageTestFacility(L"kpi-parameter-other-facility", &otherPdu);
   shared_ptr<PowerDomain> ups = CreateDomain(facility, L"kpi-parameter-ups", "UPS");
   uint32_t id = facility->getId(), upsId = ups->getId(), setId = 0;

   const std::vector<ModelParameterValue> none;
   const std::vector<ModelParameterValue> domainValues = { { L"loss.b", 0.1000000000001 }, { L"loss.a", 5e-9 } };   // not in order of names
   const std::vector<ModelParameterValue> siteValues = { { L"site.base", 12 } };

   AssertEquals(AddParameters(*facility, upsId, 20260230, domainValues, &setId), RCC_INVALID_ARGUMENT);
   AssertEquals(AddParameters(*facility, upsId, 0, domainValues, &setId), RCC_INVALID_ARGUMENT);
   AssertEquals(AddParameters(*facility, upsId, 20260411, { { L"loss.a", 1 } }, &setId), RCC_INVALID_ARGUMENT);   // incomplete
   AssertEquals(AddParameters(*facility, upsId, 20260411, { { L"loss.a", 1 }, { L"loss.a", 1 }, { L"loss.b", 1 } }, &setId), RCC_INVALID_ARGUMENT);
   AssertEquals(AddParameters(*facility, upsId, 20260411, { { L"loss.a", NAN }, { L"loss.b", 1 } }, &setId), RCC_INVALID_ARGUMENT);
   AssertEquals(AddParameters(*facility, upsId, 20260411, { { L"loss.a", INFINITY }, { L"loss.b", 1 } }, &setId), RCC_INVALID_ARGUMENT);
   AssertEquals(AddParameters(*facility, upsId, 20260411, { { L"loss.a", 1 }, { L"loss.b", 1 }, { L"loss.c", 1 } }, &setId), RCC_INVALID_ARGUMENT);   // unknown
   AssertEquals(AddParameters(*facility, upsId, 20260411, { { L"loss.a", 1 }, { L"loss.b", 1 }, { L"site.base", 1 } }, &setId), RCC_INVALID_ARGUMENT);   // facility scope
   AssertEquals(AddParameters(*facility, 0, 20260411, domainValues, &setId), RCC_INVALID_ARGUMENT);   // no value of facility parameter
   AssertEquals(AddParameters(*facility, 0, 20260411, { { L"loss.a", 1 }, { L"site.base", 1 } }, &setId), RCC_INVALID_ARGUMENT);   // part of domain parameters
   AssertEquals(AddParameters(*facility, otherPdu->getId(), 20260411, domainValues, &setId), RCC_INVALID_ARGUMENT);   // other facility
   AssertEquals(AddParameters(*facility, id, 20260411, domainValues, &setId), RCC_INVALID_ARGUMENT);   // not a power domain
   AssertEquals(AddParameters(*facility, upsId, 20260411, none, &setId), RCC_INVALID_ARGUMENT);   // nothing to end
   AssertEquals(AddModelParameterSet(*facility, L"no-such-provider", upsId, 20260411, domainValues, L"fit", nullptr, &setId), RCC_INVALID_ARGUMENT);
   AssertEquals(AddModelParameterSet(*facility, L"kpidirect", upsId, 20260411, domainValues, L"fit", nullptr, &setId), RCC_INVALID_ARGUMENT);   // declares none
   AssertEquals(AddModelParameterSet(*facility, L"test-parameters", upsId, 20260411, domainValues, L"  ", nullptr, &setId), RCC_INVALID_ARGUMENT);
   StringBuffer longText;
   for(int i = 0; i < 1024; i++)
      longText.append(L'x');
   AssertEquals(AddModelParameterSet(*facility, L"test-parameters", upsId, 20260411, domainValues, longText, nullptr, &setId), RCC_INVALID_ARGUMENT);
   std::vector<ModelParameterSetRecord> sets;
   AssertTrue(LoadModelParameterSets(id, &sets));
   AssertTrue(sets.empty());

   EndTest();

   StartTest(L"KPI model parameters - storage");

   uint32_t first, second, site, end, corrected, other;
   AssertEquals(AddParameters(*facility, upsId, 20260411, domainValues, &first), RCC_SUCCESS);
   AssertEquals(AddParameters(*facility, upsId, 20260411, domainValues, &setId), RCC_INVALID_ARGUMENT);   // same effective day
   AssertEquals(AddParameters(*facility, upsId, 20260601, { { L"loss.a", 1 }, { L"loss.b", 2 } }, &second), RCC_SUCCESS);
   AssertEquals(AddParameters(*facility, 0, 20260501, siteValues, &site), RCC_SUCCESS);
   AssertEquals(AddParameters(*facility, upsId, 20260701, none, &end), RCC_SUCCESS);
   AssertEquals(AddParameters(*facility, upsId, 20260702, none, &setId), RCC_INVALID_ARGUMENT);   // already ended

   AssertTrue(LoadModelParameterSets(id, &sets));
   AssertEquals(static_cast<int>(sets.size()), 4);
   AssertEquals(sets[0].id, first);
   AssertEquals(sets[0].facilityId, id);
   AssertEquals(sets[0].providerId, L"test-parameters");
   AssertEquals(sets[0].objectId, upsId);
   AssertEquals(sets[0].effectiveFrom, 20260411);
   AssertEquals(sets[0].justification, L"fit");   // trimmed
   AssertEquals(sets[0].supersededBy, static_cast<uint32_t>(0));
   AssertTrue(sets[0].createdAt > 0);
   AssertEquals(static_cast<int>(sets[0].values.size()), 2);
   AssertEquals(sets[0].values[0].name, L"loss.a");   // ordered by name, values are not rounded
   AssertTrue(sets[0].values[0].value == 5e-9);
   AssertTrue(sets[0].values[1].value == 0.1000000000001);
   AssertTrue(sets[3].values.empty());

   StringBuffer expected;
   AssertTrue(ParametersInForce(id, 20260410).isEmpty());
   expected.append(upsId).append(L':').append(first).append(L' ');
   AssertEquals(ParametersInForce(id, 20260411), expected);
   expected.append(L"0:").append(site).append(L' ');
   AssertEquals(ParametersInForce(id, 20260531), expected);
   expected.clear();
   expected.append(upsId).append(L':').append(second).append(L" 0:").append(site).append(L' ');
   AssertEquals(ParametersInForce(id, 20260630), expected);
   expected.clear();
   expected.append(L"0:").append(site).append(L' ');
   AssertEquals(ParametersInForce(id, 20260701), expected);

   // Correction: provider and object stay the same, superseded set is kept with its values
   StringBuffer errorText;
   AssertEquals(SupersedeModelParameterSet(*facility, 0, 20260601, domainValues, L"x", nullptr, &corrected, &errorText), RCC_INVALID_ARGUMENT);
   AssertEquals(SupersedeModelParameterSet(*otherFacility, second, 20260601, domainValues, L"x", nullptr, &corrected, &errorText), RCC_INVALID_ARGUMENT);
   AssertEquals(SupersedeModelParameterSet(*facility, second, 20260411, domainValues, L"x", nullptr, &corrected, &errorText), RCC_INVALID_ARGUMENT);   // day of the first set
   AssertEquals(SupersedeModelParameterSet(*facility, second, 20260601, siteValues, L"x", nullptr, &corrected, &errorText), RCC_INVALID_ARGUMENT);
   AssertEquals(SupersedeModelParameterSet(*facility, second, 20260615, domainValues, L"typo", nullptr, &corrected, &errorText), RCC_SUCCESS);
   AssertEquals(SupersedeModelParameterSet(*facility, second, 20260616, domainValues, L"typo", nullptr, &setId, &errorText), RCC_INVALID_ARGUMENT);   // already superseded
   AssertTrue(LoadModelParameterSets(id, &sets));
   AssertEquals(static_cast<int>(sets.size()), 5);
   AssertEquals(sets[1].supersededBy, corrected);
   AssertEquals(static_cast<int>(sets[1].values.size()), 2);
   AssertEquals(sets[4].objectId, upsId);
   AssertEquals(sets[4].providerId, L"test-parameters");
   expected.clear();
   expected.append(upsId).append(L':').append(first).append(L" 0:").append(site).append(L' ');
   AssertEquals(ParametersInForce(id, 20260614), expected);

   // Sets of other facility and other provider are separate
   AssertTrue(LoadModelParameterSets(otherFacility->getId(), &sets));
   AssertTrue(sets.empty());
   AssertEquals(AddParameters(*otherFacility, otherPdu->getId(), 20260411, domainValues, &other), RCC_SUCCESS);
   AssertTrue(LoadModelParameterSets(otherFacility->getId(), &sets));
   AssertTrue(GetModelParameterSetsInForce(sets, L"kpidirect", 20260601).empty());

   EndTest();

   StartTest(L"KPI model parameters - provider input");

   // Parameters of the first UPS set are in force from 2026-04-11, last day computed by this cycle
   time_t now = START_20260410 + 2 * 86400 + 5400;
   RunKpiEngineCycle(now);
   const ComputationInput& input = provider->lastInput;
   AssertTrue(input.dayStart == START_20260410 + 86400);
   AssertEquals(static_cast<int>(input.modelParameters.size()), 1);
   AssertEquals(input.modelParameters[0].objectId, upsId);
   AssertEquals(static_cast<int>(input.modelParameters[0].values.size()), 2);
   AssertEquals(input.modelParameters[0].values[0].name, L"loss.a");
   AssertTrue(input.modelParameters[0].values[0].value == 5e-9);
   AssertRecord(id, 20260411, EnergyComponent::EIT, 5e-9, SampleQuality::ESTIMATED, KpiDayState::PROVISIONAL);

   // Day before that has diagnostics with names of missing inputs
   AssertRecord(id, 20260410, EnergyComponent::EIT, 0, SampleQuality::MISSING, KpiDayState::PROVISIONAL);
   std::vector<ComputationDiagnostic> diagnostics;
   AssertTrue(ReadKpiDailyDiagnostics(id, 20260410, &diagnostics));
   AssertEquals(static_cast<int>(diagnostics.size()), 2);
   AssertTrue(diagnostics[0].code == ComputationDiagnosticCode::MODEL_PARAMETER_MISSING);
   AssertEquals(diagnostics[0].inputName, L"loss.a");
   AssertTrue(std::isnan(diagnostics[0].detail));
   AssertTrue(diagnostics[1].code == ComputationDiagnosticCode::CONTEXT_INPUT_MISSING);
   AssertEquals(diagnostics[1].inputName, L"power.out");
   AssertEquals(WaitForEvents(id, EVENT_KPI_COMPONENT_MISSING, L"No value of component EIT for day 20260406: model parameter loss.a is not declared for the day%", 1), 1);

   // Unchanged parameters: no computation. Correction of the set in force: only the day it covers is computed again
   int callCount = provider->callCount;
   RunKpiEngineCycle(now);
   AssertEquals(provider->callCount, callCount);
   AssertEquals(SupersedeModelParameterSet(*facility, first, 20260411, { { L"loss.a", 7 }, { L"loss.b", 0 } }, L"new fit", nullptr, &setId, &errorText), RCC_SUCCESS);
   RunKpiEngineCycle(now);
   AssertEquals(provider->callCount, callCount + 1);
   AssertRecord(id, 20260411, EnergyComponent::EIT, 7, SampleQuality::ESTIMATED, KpiDayState::PROVISIONAL);

   // Set of an object that left the facility is not used
   NetObj::unlinkObjects(facility.get(), ups.get());
   RunKpiEngineCycle(now);
   AssertEquals(provider->callCount, callCount + 2);
   AssertRecord(id, 20260411, EnergyComponent::EIT, 0, SampleQuality::MISSING, KpiDayState::PROVISIONAL);
   AssertTrue(NetObj::linkObjects(facility, ups));

   // Days are not computed when parameters cannot be read
   RenameTable(L"kpi_model_parameter_values", L"kpi_model_parameter_values_x");
   callCount = provider->callCount;
   RunKpiEngineCycle(now);
   AssertEquals(provider->callCount, callCount);
   RenameTable(L"kpi_model_parameter_values_x", L"kpi_model_parameter_values");
   RunKpiEngineCycle(now);
   AssertRecord(id, 20260411, EnergyComponent::EIT, 7, SampleQuality::ESTIMATED, KpiDayState::PROVISIONAL);

   EndTest();

   StartTest(L"KPI model parameters - gap map");

   time_t from = START_20260410 + 86400;
   json_t *map = BuildGapMap(*facility, from, from + 86400, 0);
   AssertNotNull(map);
   json_t *parameters = json_object_get(map, "modelParameters");
   AssertEquals(static_cast<int>(json_array_size(parameters)), 3);
   json_t *parameter = json_array_get(parameters, 0);
   AssertEquals(json_string_value(json_object_get(parameter, "name")), "site.base");
   AssertEquals(json_string_value(json_object_get(parameter, "scope")), "FACILITY");
   AssertTrue(json_is_true(json_object_get(parameter, "missing")));
   AssertEquals(static_cast<int>(json_array_size(json_object_get(parameter, "values"))), 0);
   parameter = json_array_get(parameters, 2);
   AssertEquals(json_string_value(json_object_get(parameter, "name")), "loss.a");
   AssertTrue(json_is_false(json_object_get(parameter, "missing")));
   json_t *value = json_array_get(json_object_get(parameter, "values"), 0);
   AssertEquals(static_cast<uint32_t>(json_integer_value(json_object_get(value, "objectId"))), upsId);
   AssertEquals(json_string_value(json_object_get(value, "objectName")), "kpi-parameter-ups");
   AssertTrue(json_real_value(json_object_get(value, "value")) == 7);

   // Declared context slot is listed without bindings, other context slots are not
   bool slotFound = false;
   size_t i;
   json_t *slot;
   json_array_foreach(json_object_get(map, "slots"), i, slot)
   {
      const char *tag = json_string_value(json_object_get(slot, "tag"));
      AssertTrue(strcmp(tag, "power.feed") != 0);
      bool required = !strcmp(tag, "power.out");
      AssertTrue(json_is_true(json_object_get(slot, "requiredByProvider")) == required);
      if (required)
      {
         slotFound = true;
         AssertEquals(static_cast<int>(json_integer_value(json_object_get(slot, "primaryBindings"))), 0);
      }
   }
   AssertTrue(slotFound);
   json_decref(map);

   // Provider that declares nothing
   map = BuildGapMap(*otherFacility, from, from + 86400, 0);
   AssertNotNull(map);
   AssertEquals(static_cast<int>(json_array_size(json_object_get(map, "modelParameters"))), 0);
   json_decref(map);

   EndTest();
}

/**
 * Test KPI engine
 */
void TestKpiEngine()
{
   // Cycles of this test are run for fixed moments, cycle started by the scheduler for current time would compute other days
   AssertTrue(DeleteScheduledTaskByHandlerId(L"System.KPIEngineCycle"));

   uint32_t directMethodId;
   AssertNotNull(FindComputationProvider(L"kpidirect", &directMethodId).get());
   AssertTrue(RegisterComputationProvider(make_shared<TestProvider>()));
   uint32_t testMethodId;
   AssertNotNull(FindComputationProvider(L"test-engine", &testMethodId).get());

   // Facility computed by direct provider: grid entry and PDU with energy counters
   json_t *attributes = json_pack("{s:s}", "providerId", "kpidirect");
   shared_ptr<Facility> facility = make_shared<Facility>(L"kpi-engine-facility", attributes);
   json_decref(attributes);
   NetObjInsert(facility, true, false);
   uint32_t id = facility->getId();

   shared_ptr<PowerDomain> grid = CreateDomain(facility, L"kpi-engine-grid", "GRID_ENTRY");
   shared_ptr<PowerDomain> pdu = CreateDomain(facility, L"kpi-engine-pdu", "PDU");
   shared_ptr<Collector> meter = make_shared<Collector>(L"kpi-engine-meter");
   NetObjInsert(meter, true, false);
   AssertTrue(NetObj::linkObjects(facility, meter));
   shared_ptr<DCItem> gridCounter = CreateCounter(meter, L"eed.edc", grid->getId());
   shared_ptr<DCItem> pduCounter = CreateCounter(meter, L"eed.eit", pdu->getId());

   SetProfile(*facility, L"eed.edc", SlotState::METERED, 1);
   SetProfile(*facility, L"eed.eit", SlotState::METERED, 1);
   SetProfile(*facility, L"eed.edc_bg", SlotState::NOT_APPLICABLE, 0);
   SetProfile(*facility, L"eed.res_os", SlotState::NOT_APPLICABLE, 0);
   SetProfile(*facility, L"eed.reuse_upgrade", SlotState::NOT_APPLICABLE, 0);
   SetProfile(*facility, L"eed.win", SlotState::NOT_APPLICABLE, 0);
   SetProfile(*facility, L"eed.win_fre", SlotState::NOT_APPLICABLE, 0);
   SetProfile(*facility, L"eed.reuse", SlotState::NOT_APPLICABLE, 0);

   // History from two hours before 2026-03-27 to two hours after 2026-03-30: 10 kW at grid entry, 6 kW at PDU;
   // PDU meter is replaced at noon of 2026-03-30
   std::vector<AttributedSample> samples;
   size_t count = StoreCounterHistory(gridCounter, START_20260327 - 7200, START_20260331 + 7200, 2.5, 0);
   WaitForSamples(*gridCounter, START_20260327 - 7200, START_20260331 + 7200, count, samples);
   count = StoreCounterHistory(pduCounter, START_20260327 - 7200, START_20260331 + 7200, 1.5, START_20260330 + 12 * 3600);
   WaitForSamples(*pduCounter, START_20260327 - 7200, START_20260331 + 7200, count, samples);

   // Facility computed by test provider
   attributes = json_pack("{s:s}", "providerId", "test-engine");
   shared_ptr<Facility> testFacility = make_shared<Facility>(L"kpi-engine-test-facility", attributes);
   json_decref(attributes);
   NetObjInsert(testFacility, true, false);
   uint32_t testId = testFacility->getId();

   time_t now = START_20260331 + 3600;

   StartTest(L"KPI engine - facility without time zone");
   KpiEngineStatus status;
   AssertTrue(GetKpiEngineStatus(*facility, &status));
   AssertTrue(status.enabled);
   AssertEquals(static_cast<int>(status.skipReason), static_cast<int>(KpiSkipReason::TIME_ZONE_UNAVAILABLE));
   RunKpiEngineCycle(now);
   std::vector<KpiDailyRecord> records;
   AssertTrue(ReadKpiDailyRecords(id, 0, 99991231, &records));
   AssertTrue(records.empty());
   int32_t computedDays;
   AssertEquals(ComputeKpiDays(*facility, 20260328, 20260328, &computedDays), RCC_INCOMPATIBLE_OPERATION);
   EndTest();

   AssertEquals(facility->setTimeZone(L"Europe/Riga", L"" TZ_RULE), RCC_SUCCESS);
   AssertEquals(testFacility->setTimeZone(L"UTC", L"UTC0"), RCC_SUCCESS);

   StartTest(L"KPI engine - first cycle");
   RunKpiEngineCycle(now);
   AssertTrue(ReadKpiDailyRecords(id, 0, 99991231, &records));
   AssertEquals(static_cast<int>(records.size()), 6 * ENERGY_COMPONENT_COUNT);   // settlement lag + 1 days
   AssertEquals(records.front().day, 20260325);
   AssertEquals(records.back().day, 20260330);

   // Days without samples: settled when settlement point is reached
   AssertRecord(id, 20260325, EnergyComponent::EDC_GROSS, 0, SampleQuality::MISSING, KpiDayState::SETTLED);
   AssertRecord(id, 20260326, EnergyComponent::EDC_GROSS, 0, SampleQuality::MISSING, KpiDayState::PROVISIONAL);
   AssertRecord(id, 20260326, EnergyComponent::HU, 0, SampleQuality::MEASURED, KpiDayState::PROVISIONAL);

   // Day of 24 hours and day of 23 hours by time zone of the facility
   AssertRecord(id, 20260328, EnergyComponent::EDC_GROSS, 240, SampleQuality::MEASURED, KpiDayState::PROVISIONAL);
   AssertRecord(id, 20260328, EnergyComponent::EIT, 144, SampleQuality::MEASURED, KpiDayState::PROVISIONAL);
   AssertRecord(id, 20260328, EnergyComponent::WIN, 0, SampleQuality::MEASURED, KpiDayState::PROVISIONAL);
   AssertRecord(id, 20260329, EnergyComponent::EDC_GROSS, 230, SampleQuality::MEASURED, KpiDayState::PROVISIONAL);
   AssertRecord(id, 20260329, EnergyComponent::EIT, 138, SampleQuality::MEASURED, KpiDayState::PROVISIONAL);

   KpiDailyRecord eit = ReadRecord(id, 20260328, EnergyComponent::EIT);
   AssertEquals(eit.attributes.methodId, directMethodId);
   AssertEquals(static_cast<int>(eit.basis.lowest), 2);
   AssertTrue(fabs(eit.basis.share[2] - 1) < 1e-6);
   AssertEquals(static_cast<int>(strlen(eit.inputDigest)), 64);

   // Meter replacement is reported by the provider
   std::vector<ComputationDiagnostic> diagnostics;
   AssertTrue(ReadKpiDailyDiagnostics(id, 20260330, &diagnostics));
   bool decreaseReported = false;
   for(const ComputationDiagnostic& d : diagnostics)
      if ((d.code == ComputationDiagnosticCode::COUNTER_DECREASE) && (d.dciId == pduCounter->getId()))
         decreaseReported = true;
   AssertTrue(decreaseReported);
   AssertRecord(id, 20260330, EnergyComponent::EDC_GROSS, 240, SampleQuality::MEASURED, KpiDayState::PROVISIONAL);

   AssertTrue(GetKpiEngineStatus(*facility, &status));
   AssertEquals(static_cast<int>(status.skipReason), static_cast<int>(KpiSkipReason::NONE));
   AssertEquals(status.methodId, directMethodId);
   AssertEquals(status.lastComputedDay, 20260330);
   AssertEquals(status.lastSettledDay, 20260325);
   AssertEquals(status.provisionalDays, 5);
   EndTest();

   StartTest(L"KPI engine - mirrored DCIs");
   static const wchar_t *mirrorTags[] = { L"kpi.component.eit", L"kpi.component.edc_gross", L"kpi.component.edc_bg", L"kpi.component.res_os",
      L"kpi.component.hu", L"kpi.component.win", L"kpi.component.win_fre", L"kpi.component.reuse" };
   for(int i = 0; i < ENERGY_COMPONENT_COUNT; i++)
      FindMirror(*facility, mirrorTags[i]);
   shared_ptr<DCItem> grossMirror = FindMirror(*facility, L"kpi.component.edc_gross");
   shared_ptr<DCItem> eitMirror = FindMirror(*facility, L"kpi.component.eit");
   AssertTrue(!wcscmp(grossMirror->getName().cstr(), L"KPI.Component.EDC_GROSS"));
   AssertEquals(grossMirror->getEffectiveRetentionTime(), 3660);

   // One sample per day with a value, at the start of the facility-local day
   WaitForSamples(*grossMirror, START_20260327 - 5 * 86400, START_20260331, 4, samples);
   AttributedSample sample;
   WaitForMirrorValue(*grossMirror, START_20260328, 240, &sample);
   AssertEquals(sample.attributes.methodId, directMethodId);
   AssertEquals(static_cast<int>(sample.attributes.quality), static_cast<int>(SampleQuality::MEASURED));
   WaitForMirrorValue(*grossMirror, START_20260329, 230, &sample);
   WaitForMirrorValue(*eitMirror, START_20260329, 138, &sample);
   EndTest();

   StartTest(L"KPI engine - unchanged input");
   time_t computedAt = eit.computedAt;
   ThreadSleepMs(1100);
   RunKpiEngineCycle(now);
   AssertEquals(static_cast<int64_t>(ReadRecord(id, 20260328, EnergyComponent::EIT).computedAt), static_cast<int64_t>(computedAt));
   EndTest();

   StartTest(L"KPI engine - proxy declaration and settlement");
   uint32_t proxyId;
   AssertEquals(AddProxyDeclaration(*facility, L"eed.eit", ProxyKind::ADD, 24, 20260326, 0, L"Unmetered network room", nullptr, &proxyId), RCC_SUCCESS);
   RunKpiEngineCycle(now);
   AssertRecord(id, 20260327, EnergyComponent::EIT, 168, SampleQuality::PROXY, KpiDayState::PROVISIONAL);
   AssertRecord(id, 20260328, EnergyComponent::EIT, 168, SampleQuality::PROXY, KpiDayState::PROVISIONAL);
   AssertTrue(strcmp(ReadRecord(id, 20260328, EnergyComponent::EIT).inputDigest, eit.inputDigest) != 0);
   WaitForMirrorValue(*eitMirror, START_20260328, 168, &sample);
   AssertEquals(static_cast<int>(sample.attributes.quality), static_cast<int>(SampleQuality::PROXY));

   // Two days later: days up to 2026-03-27 reach their settlement point, two more days are computable
   now += 2 * 86400;
   RunKpiEngineCycle(now);
   AssertRecord(id, 20260327, EnergyComponent::EIT, 168, SampleQuality::PROXY, KpiDayState::SETTLED);
   AssertRecord(id, 20260328, EnergyComponent::EIT, 168, SampleQuality::PROXY, KpiDayState::PROVISIONAL);
   AssertTrue(GetKpiEngineStatus(*facility, &status));
   AssertEquals(status.lastComputedDay, 20260401);
   AssertEquals(status.lastSettledDay, 20260327);

   // Superseded proxy changes provisional days only
   uint32_t newProxyId;
   AssertEquals(SupersedeProxyDeclaration(*facility, proxyId, 48, 20260326, 0, L"Corrected estimate", nullptr, &newProxyId), RCC_SUCCESS);
   RunKpiEngineCycle(now);
   AssertRecord(id, 20260327, EnergyComponent::EIT, 168, SampleQuality::PROXY, KpiDayState::SETTLED);
   AssertRecord(id, 20260328, EnergyComponent::EIT, 192, SampleQuality::PROXY, KpiDayState::PROVISIONAL);
   WaitForMirrorValue(*eitMirror, START_20260328, 192, &sample);
   EndTest();

   StartTest(L"KPI engine - recomputation of settled day");
   wchar_t query[256];
   nx_swprintf(query, 256, L"SELECT count(*) FROM audit_log WHERE object_id=%u AND message LIKE 'Daily KPI records%%'", id);
   AssertEquals(CountRows(query), 0);
   AssertEquals(RecomputeKpiDays(*facility, 20260327, 20260327, L"  ", nullptr), RCC_INVALID_ARGUMENT);
   AssertEquals(RecomputeKpiDays(*facility, 20260327, 20260326, L"Wrong order", nullptr), RCC_INVALID_ARGUMENT);
   AssertEquals(CountRows(query), 0);
   AssertEquals(RecomputeKpiDays(*facility, 20260327, 20260327, L"Proxy corrected", nullptr), RCC_SUCCESS);
   AssertRecord(id, 20260327, EnergyComponent::EIT, 192, SampleQuality::PROXY, KpiDayState::SETTLED);
   AssertRecord(id, 20260327, EnergyComponent::EDC_GROSS, 240, SampleQuality::MEASURED, KpiDayState::SETTLED);
   int auditRecordCount = 0;   // audit log is written in background
   for(int i = 0; (i < 300) && (auditRecordCount == 0); i++)
   {
      ThreadSleepMs(100);
      auditRecordCount = CountRows(query);
   }
   AssertEquals(auditRecordCount, 1);
   WaitForMirrorValue(*eitMirror, START_20260327, 192, &sample);

   // Sample of mirrored DCI is replaced when day is written, also when the day is written again at once
   AssertEquals(RecomputeKpiDays(*facility, 20260327, 20260327, L"Repeated", nullptr), RCC_SUCCESS);
   AssertEquals(RecomputeKpiDays(*facility, 20260327, 20260327, L"Repeated", nullptr), RCC_SUCCESS);
   AssertTrue(ReadAttributedSamples(*eitMirror, Timestamp::fromTime(START_20260327), Timestamp::fromTime(START_20260327), samples));
   AssertEquals(static_cast<int>(samples.size()), 1);
   AssertTrue(fabs(samples[0].value - 192) < 1e-6);
   EndTest();

   StartTest(L"KPI engine - computation of history on request");
   AssertEquals(ComputeKpiDays(*facility, 20260320, 20260328, &computedDays), RCC_SUCCESS);
   AssertEquals(computedDays, 5);   // days 20..24; existing records are not touched
   AssertRecord(id, 20260320, EnergyComponent::EIT, 0, SampleQuality::MISSING, KpiDayState::SETTLED);
   AssertRecord(id, 20260328, EnergyComponent::EIT, 192, SampleQuality::PROXY, KpiDayState::PROVISIONAL);
   AssertEquals(ComputeKpiDays(*facility, 20260320, 20260328, &computedDays), RCC_SUCCESS);
   AssertEquals(computedDays, 0);
   AssertEquals(ComputeKpiDays(*facility, 20260320, 20260230, &computedDays), RCC_INVALID_ARGUMENT);
   EndTest();

   StartTest(L"KPI engine - derivation and gap map");
   KpiWindow window;
   AssertTrue(DeriveKpiWindow(*facility, 20260328, 20260329, nullptr, &window));
   AssertEquals(static_cast<int>(window.kpis[static_cast<int>(KpiId::PUE)].undefined), static_cast<int>(Undefined::NONE));
   AssertTrue(fabs(window.kpis[static_cast<int>(KpiId::PUE)].value - 470.0 / 376.0) < 1e-6);   // (240 + 230) / (192 + 184): daily proxy quantity is per 24 hours, second day has 23

   json_t *map = BuildGapMap(*facility, START_20260328, START_20260330, 0);
   AssertNotNull(map);
   json_t *engine = json_object_get(map, "engine");
   AssertTrue(json_is_true(json_object_get(engine, "enabled")));
   AssertTrue(!strcmp(json_string_value(json_object_get(engine, "providerId")), "kpidirect"));
   AssertTrue(json_is_null(json_object_get(engine, "skipReason")));
   AssertEquals(json_string_value(json_object_get(engine, "lastSettledDay")), "2026-03-27");
   json_t *days = json_object_get(map, "days");
   AssertEquals(static_cast<int>(json_array_size(days)), 2);
   AssertTrue(!strcmp(json_string_value(json_object_get(json_array_get(days, 0), "state")), "PROVISIONAL"));
   AssertTrue(!strcmp(json_string_value(json_object_get(json_object_get(json_array_get(days, 0), "components"), "EIT")), "PROXY"));
   json_t *dataPoints = json_object_get(json_object_get(map, "definitionSet"), "dataPoints");
   AssertTrue(json_array_size(dataPoints) > 0);
   json_t *edcPoint = json_array_get(dataPoints, 0);
   AssertEquals(json_string_value(json_object_get(edcPoint, "id")), "E_DC");
   AssertEquals(json_string_value(json_object_get(edcPoint, "deductedSlot")), "eed.reuse_upgrade");
   AssertTrue(json_is_true(json_object_get(edcPoint, "satisfied")));
   json_decref(map);

   // Total energy is not satisfied by its own meters while heat upgrade energy is not declared
   SetProfile(*facility, L"eed.reuse_upgrade", SlotState::ABSENT, 0);
   map = BuildGapMap(*facility, START_20260328, START_20260330, 0);
   AssertNotNull(map);
   dataPoints = json_object_get(json_object_get(map, "definitionSet"), "dataPoints");
   AssertTrue(json_is_false(json_object_get(json_array_get(dataPoints, 0), "satisfied")));
   AssertTrue(json_is_true(json_object_get(json_array_get(dataPoints, 1), "satisfied")));
   json_decref(map);
   SetProfile(*facility, L"eed.reuse_upgrade", SlotState::NOT_APPLICABLE, 0);
   EndTest();

   StartTest(L"KPI engine - documents for clients");
   json_t *document = nullptr;
   AssertEquals(GetKpiStatusDocument(*facility, &document), RCC_SUCCESS);
   AssertEquals(json_string_value(json_object_get(document, "providerId")), "kpidirect");
   AssertEquals(json_string_value(json_object_get(document, "lastSettledDay")), "2026-03-27");
   AssertEquals(json_string_value(json_object_get(document, "firstDay")), "2026-03-20");
   json_t *snapshotStates = json_object_get(document, "snapshots");
   AssertTrue(json_array_size(snapshotStates) >= 1);
   AssertEquals(static_cast<int>(json_integer_value(json_object_get(json_array_get(snapshotStates, 0), "year"))), 2026);
   AssertEquals(json_string_value(json_object_get(json_array_get(snapshotStates, 0), "status")), "BLOCKED");
   json_decref(document);

   int32_t dayFrom, dayTo;
   AssertEquals(GetKpiDayRange(*facility, "2026-03-28", "2026-03-29", &dayFrom, &dayTo), RCC_SUCCESS);
   AssertEquals(dayFrom, 20260328);
   AssertEquals(dayTo, 20260329);
   AssertEquals(GetKpiDayRange(*facility, "2026-03-29", "2026-03-28", &dayFrom, &dayTo), RCC_INVALID_ARGUMENT);
   AssertEquals(GetKpiDayRange(*facility, "2026-03-28", "20260329", &dayFrom, &dayTo), RCC_INVALID_ARGUMENT);
   AssertEquals(GetKpiDayRange(*facility, "2000-01-01", "2026-03-29", &dayFrom, &dayTo), RCC_INVALID_ARGUMENT);   // longer than maximum window
   AssertEquals(GetKpiDayRange(*facility, nullptr, "2026-03-29", &dayFrom, &dayTo), RCC_SUCCESS);
   AssertEquals(dayFrom, 20260101);

   // Day of wrong type is never replaced by default one, and there are no default days for computation
   static const struct { const char *request; bool window; bool computation; } dayRequests[] =
   {
      { "{\"from\":\"2026-03-28\",\"to\":\"2026-03-29\"}", true, true },
      { "{\"from\":null,\"to\":\"2026-03-29\"}", true, false },
      { "{\"to\":\"2026-03-29\"}", true, false },
      { "{\"from\":\"\",\"to\":\"2026-03-29\"}", true, false },
      { "{\"from\":20260328,\"to\":20260329}", false, false },
      { "{\"from\":\"2026-03-28\",\"to\":20260329}", false, false },
      { "{\"from\":\"2026-03-29\",\"to\":\"2026-03-28\"}", false, false }
   };
   for(const auto& r : dayRequests)
   {
      json_t *request = json_loads(r.request, 0, nullptr);
      AssertNotNull(request);
      StringBuffer reason;
      AssertEquals(GetKpiDayRangeFromJson(*facility, request, &dayFrom, &dayTo, &reason), r.window ? RCC_SUCCESS : RCC_INVALID_ARGUMENT);
      AssertEquals(reason.isEmpty(), r.window);
      if (r.window)
         AssertEquals(dayTo, 20260329);
      reason.clear();
      AssertEquals(GetKpiComputationRangeFromJson(*facility, request, &dayFrom, &dayTo, &reason), r.computation ? RCC_SUCCESS : RCC_INVALID_ARGUMENT);
      AssertEquals(reason.isEmpty(), r.computation);
      json_decref(request);
   }
   AssertEquals(GetKpiDayRangeFromJson(*facility, nullptr, &dayFrom, &dayTo, nullptr), RCC_SUCCESS);
   AssertEquals(GetKpiComputationRangeFromJson(*facility, nullptr, &dayFrom, &dayTo, nullptr), RCC_INVALID_ARGUMENT);

   AssertEquals(GetKpiDailyRecordsDocument(*facility, 20260328, 20260329, true, &document), RCC_SUCCESS);
   AssertEquals(static_cast<int>(json_array_size(document)), 2);
   json_t *day = json_array_get(document, 0);
   AssertEquals(json_string_value(json_object_get(day, "day")), "2026-03-28");
   AssertEquals(json_string_value(json_object_get(day, "state")), "PROVISIONAL");
   AssertEquals(json_string_value(json_object_get(json_object_get(json_object_get(day, "components"), "EIT"), "quality")), "PROXY");
   AssertTrue(json_is_array(json_object_get(day, "diagnostics")));
   json_decref(document);
   AssertEquals(GetKpiDailyRecordsDocument(*facility, 20260328, 20260329, false, &document), RCC_SUCCESS);
   AssertNull(json_object_get(json_array_get(document, 0), "diagnostics"));
   json_decref(document);

   AssertEquals(DeriveKpiWindowDocument(*facility, 20260328, 20260329, L"", &document), RCC_SUCCESS);
   AssertEquals(json_string_value(json_object_get(document, "dayFrom")), "2026-03-28");
   AssertEquals(json_string_value(json_object_get(document, "setId")), "EED-2026");
   AssertTrue(fabs(json_real_value(json_object_get(json_object_get(json_object_get(document, "kpis"), "PUE"), "value")) - 470.0 / 376.0) < 1e-6);
   AssertTrue(json_is_array(json_object_get(document, "ledger")));
   json_decref(document);
   AssertEquals(DeriveKpiWindowDocument(*facility, 20260328, 20260329, L"NO-SUCH-SET", &document), RCC_INVALID_ARGUMENT);

   AssertEquals(GetKpiGapMapDocument(*facility, 20260328, 20260329, 0, &document), RCC_SUCCESS);
   json_t *eitSlot = nullptr;
   json_t *slots = json_object_get(document, "slots");
   for(size_t i = 0; i < json_array_size(slots); i++)
      if (!strcmp(json_string_value(json_object_get(json_array_get(slots, i), "tag")), "eed.eit"))
         eitSlot = json_array_get(slots, i);
   AssertNotNull(eitSlot);
   json_t *binding = json_array_get(json_object_get(eitSlot, "bindings"), 0);
   AssertEquals(json_string_value(json_object_get(binding, "ownerName")), "kpi-engine-meter");
   AssertEquals(json_string_value(json_object_get(binding, "bindingObjectName")), "kpi-engine-pdu");
   AssertNotNull(json_string_value(json_object_get(binding, "dciName")));
   AssertTrue(json_is_object(json_object_get(binding, "samples")));
   json_decref(document);
   AssertEquals(GetKpiGapMapDocument(*facility, 20990101, 20990102, 0, &document), RCC_INVALID_ARGUMENT);   // in the future
   EndTest();

   StartTest(L"KPI engine - NXSL access");
   NXSL_CompilationDiagnostic diag;
   NXSL_VM *vm = NXSLCompileAndCreateVM(
      L"s = $object.kpiStatus;\n"
      L"r = $object.kpiRecords(\"2026-03-28\", \"2026-03-29\");\n"
      L"w = $object.deriveKpi(\"2026-03-28\", \"2026-03-29\");\n"
      L"invalid = $object.deriveKpi(\"2026-03-29\", \"2026-03-28\");\n"
      L"return s.providerId .. \"|\" .. s.lastSettledDay .. \"|\" .. r.size .. \"|\" .. r.get(0).components.EIT.quality .. \"|\" .. w.setId .. \"|\" ..\n"
      L"   ((abs(w.kpis.PUE.value - 1.25) < 0.01) ? \"ok\" : \"bad\") .. \"|\" .. ((invalid == null) ? \"null\" : \"value\") .. \"|\" .. $object.deriveKpi(\"2026-03-28\", \"2026-03-29\", \"EED-2026\").setVersion;",
      new NXSL_ServerEnv(), &diag);
   if (vm == nullptr)
      WriteToTerminalEx(L"\n   Compilation error: %s\n", diag.errorText.cstr());
   AssertNotNull(vm);
   SetupServerScriptVM(vm, facility, shared_ptr<DCObjectInfo>());
   bool success = vm->run();
   if (!success)
      WriteToTerminalEx(L"\n   Script error: %s\n", vm->getErrorText());
   AssertTrue(success);
   AssertEquals(vm->getResult()->getValueAsCString(), L"kpidirect|2026-03-27|2|PROXY|EED-2026|ok|null|2");
   delete vm;
   EndTest();

   StartTest(L"KPI engine - gap map for user without access to bound objects");
   uint32_t userId;
   AssertEquals(CreateNewUser(L"kpi-gapmap-user", false, &userId), static_cast<uint32_t>(RCC_SUCCESS));
   AssertFalse(meter->checkAccessRights(userId, OBJECT_ACCESS_READ));
   AssertEquals(GetKpiGapMapDocument(*facility, 20260328, 20260329, userId, &document), RCC_SUCCESS);
   slots = json_object_get(document, "slots");
   for(size_t i = 0; i < json_array_size(slots); i++)
      if (!strcmp(json_string_value(json_object_get(json_array_get(slots, i), "tag")), "eed.eit"))
         eitSlot = json_array_get(slots, i);
   binding = json_array_get(json_object_get(eitSlot, "bindings"), 0);
   AssertEquals(static_cast<uint32_t>(json_integer_value(json_object_get(binding, "ownerId"))), meter->getId());
   AssertEquals(static_cast<uint32_t>(json_integer_value(json_object_get(binding, "bindingObjectId"))), pdu->getId());
   AssertTrue(json_is_null(json_object_get(binding, "ownerName")));
   AssertTrue(json_is_null(json_object_get(binding, "bindingObjectName")));
   AssertTrue(json_is_null(json_object_get(binding, "dciName")));
   AssertTrue(json_is_null(json_object_get(binding, "samples")));
   AssertTrue(json_is_null(json_object_get(binding, "warnings")));
   json_decref(document);
   AssertEquals(DeleteUserDatabaseObject(userId), static_cast<uint32_t>(RCC_SUCCESS));
   EndTest();

   StartTest(L"KPI engine - rebuild of mirrored DCIs");
   AssertEquals(ResyncKpiDcis(*facility), RCC_SUCCESS);
   WaitForMirrorValue(*eitMirror, START_20260327, 192, &sample);
   WaitForMirrorValue(*grossMirror, START_20260329, 230, &sample);
   AssertEquals(static_cast<int>(sample.attributes.quality), static_cast<int>(SampleQuality::MEASURED));
   EndTest();

   StartTest(L"KPI engine - checks of provider output");
   AssertTrue(ReadKpiDailyRecords(testId, 0, 99991231, &records));
   AssertTrue(!records.empty());
   int32_t testDay = records.front().day;
   KpiDailyRecord gross = ReadRecord(testId, testDay, EnergyComponent::EDC_GROSS);
   AssertTrue(fabs(gross.value - 100) < 1e-6);
   AssertEquals(gross.attributes.methodId, testMethodId);   // method ID set by provider is replaced
   AssertRecord(testId, testDay, EnergyComponent::REUSE, 0, SampleQuality::MISSING, KpiDayState::SETTLED);     // value is not finite
   AssertRecord(testId, testDay, EnergyComponent::EIT, 0, SampleQuality::MISSING, KpiDayState::SETTLED);       // not set by provider
   AssertRecord(testId, testDay, EnergyComponent::WIN_FRE, 7, SampleQuality::MEASURED, KpiDayState::SETTLED);  // stored as returned
   AssertRecord(testId, testDay, EnergyComponent::WIN, 5, SampleQuality::MEASURED, KpiDayState::SETTLED);
   EndTest();

   StartTest(L"KPI engine - nondeterministic method");
   wchar_t eventQuery[256];
   nx_swprintf(eventQuery, 256, L"SELECT count(*) FROM event_log WHERE event_source=%u AND event_code=%d", testId, EVENT_KPI_NONDETERMINISTIC_METHOD);
   AssertEquals(RecomputeKpiDays(*testFacility, testDay, testDay, L"Check of determinism", nullptr), RCC_SUCCESS);
   s_providerOffset = 1;
   AssertEquals(RecomputeKpiDays(*testFacility, testDay, testDay, L"Check of determinism", nullptr), RCC_SUCCESS);
   s_providerOffset = 0;
   AssertRecord(testId, testDay, EnergyComponent::EDC_GROSS, 100, SampleQuality::MEASURED, KpiDayState::SETTLED);   // stored record is kept
   int eventCount = 0;
   for(int i = 0; (i < 300) && (eventCount == 0); i++)
   {
      ThreadSleepMs(100);
      eventCount = CountRows(eventQuery);
   }
   AssertEquals(eventCount, 1);
   EndTest();

   // Day the provider could not compute is neither recorded nor settled, stored records are kept, and the day is
   // computed in the next cycle
   StartTest(L"KPI engine - provider failure");
   AssertTrue(GetKpiEngineStatus(*testFacility, &status));
   int32_t lastComputedDay = status.lastComputedDay;
   AssertTrue(ReadKpiDailyRecords(testId, 0, 99991231, &records));
   size_t testRecordCount = records.size();
   s_providerFails = true;
   RunKpiEngineCycle(now + 86400);
   AssertTrue(ReadKpiDailyRecords(testId, 0, 99991231, &records));
   AssertEquals(records.size(), testRecordCount);
   AssertEquals(RecomputeKpiDays(*testFacility, testDay, testDay, L"Provider failure", nullptr), RCC_INTERNAL_ERROR);
   AssertRecord(testId, testDay, EnergyComponent::EDC_GROSS, 100, SampleQuality::MEASURED, KpiDayState::SETTLED);
   int32_t nextDay = AddDaysToKpiDay(lastComputedDay, 1);
   AssertEquals(ComputeKpiDays(*testFacility, nextDay, nextDay, &computedDays), RCC_INTERNAL_ERROR);
   AssertEquals(computedDays, 0);
   AssertTrue(ReadKpiDailyRecords(testId, 0, 99991231, &records));
   AssertEquals(records.size(), testRecordCount);
   s_providerFails = false;
   RunKpiEngineCycle(now + 86400);
   AssertTrue(GetKpiEngineStatus(*testFacility, &status));
   AssertTrue(status.lastComputedDay > lastComputedDay);
   AssertRecord(testId, nextDay, EnergyComponent::EDC_GROSS, 100, SampleQuality::MEASURED, KpiDayState::PROVISIONAL);
   AssertTrue(ReadKpiDailyRecords(testId, 0, 99991231, &records));
   EndTest();

   StartTest(L"KPI engine - facility in design");
   AssertEquals(SetFacilityDeclaration(*testFacility, L"entryIntoOperation", 20260101, L"DESIGN:2027", nullptr), RCC_SUCCESS);
   AssertTrue(GetKpiEngineStatus(*testFacility, &status));
   AssertEquals(static_cast<int>(status.skipReason), static_cast<int>(KpiSkipReason::FACILITY_IN_DESIGN));
   int recordCount = static_cast<int>(records.size());
   RunKpiEngineCycle(now + 86400);
   AssertTrue(ReadKpiDailyRecords(testId, 0, 99991231, &records));
   AssertEquals(static_cast<int>(records.size()), recordCount);
   AssertEquals(RecomputeKpiDays(*testFacility, testDay, testDay, L"Facility in design", nullptr), RCC_INCOMPATIBLE_OPERATION);
   EndTest();

   // Day 2026-03-29 reaches its settlement point two days later. Resolved without metering profile, every slot
   // would be absent and the day would be computed again as MISSING and settled.
   StartTest(L"KPI engine - metering profile cannot be read");
   AssertRecord(id, 20260329, EnergyComponent::EDC_GROSS, 230, SampleQuality::MEASURED, KpiDayState::PROVISIONAL);
   RenameTable(L"kpi_metering_profiles", L"kpi_metering_profiles_hidden");
   BindingSet bindings;
   AssertFalse(ResolveFacilityBindings(*facility, &bindings));
   RunKpiEngineCycle(now + 2 * 86400);
   AssertRecord(id, 20260329, EnergyComponent::EDC_GROSS, 230, SampleQuality::MEASURED, KpiDayState::PROVISIONAL);
   AssertEquals(ComputeKpiDays(*facility, 20260320, 20260328, &computedDays), RCC_DB_FAILURE);
   AssertEquals(RecomputeKpiDays(*facility, 20260329, 20260329, L"Profile cannot be read", nullptr), RCC_DB_FAILURE);
   AssertNull(BuildGapMap(*facility, START_20260328, START_20260330, 0));
   RenameTable(L"kpi_metering_profiles_hidden", L"kpi_metering_profiles");
   RunKpiEngineCycle(now + 2 * 86400);
   AssertRecord(id, 20260329, EnergyComponent::EDC_GROSS, 230, SampleQuality::MEASURED, KpiDayState::SETTLED);
   EndTest();

   // Declaration that cannot be read must not be taken as absent (no clipping, facility not in design)
   StartTest(L"KPI engine - declarations cannot be read");
   AssertRecord(id, 20260330, EnergyComponent::EDC_GROSS, 240, SampleQuality::MEASURED, KpiDayState::PROVISIONAL);
   RenameTable(L"kpi_facility_declarations", L"kpi_facility_declarations_hidden");
   int32_t clipDay;
   AssertFalse(GetFacilityClipDay(*facility, 20260330, &clipDay));
   AssertFalse(GetKpiEngineStatus(*facility, &status));
   RunKpiEngineCycle(now + 3 * 86400);
   AssertRecord(id, 20260330, EnergyComponent::EDC_GROSS, 240, SampleQuality::MEASURED, KpiDayState::PROVISIONAL);
   AssertEquals(ResyncKpiDcis(*facility), RCC_DB_FAILURE);
   AssertFalse(DeriveKpiWindow(*facility, 20260328, 20260329, nullptr, &window));
   AssertNull(BuildGapMap(*facility, START_20260328, START_20260330, 0));
   RenameTable(L"kpi_facility_declarations_hidden", L"kpi_facility_declarations");
   RunKpiEngineCycle(now + 3 * 86400);
   AssertRecord(id, 20260330, EnergyComponent::EDC_GROSS, 240, SampleQuality::MEASURED, KpiDayState::SETTLED);
   AssertTrue(GetKpiEngineStatus(*facility, &status));
   EndTest();

   // Long computation for one facility does not stop processing of other facilities, and requests for the facility
   // being computed are rejected
   StartTest(L"KPI engine - computation in progress");
   AssertEquals(SetFacilityDeclaration(*testFacility, L"entryIntoOperation", 20260101, L"2026-01-01", nullptr), RCC_SUCCESS);
   AssertTrue(GetKpiEngineStatus(*facility, &status));
   lastComputedDay = status.lastComputedDay;
   s_providerWaits = true;
   uint32_t recomputeResult = RCC_INTERNAL_ERROR, freezeResult = RCC_INTERNAL_ERROR, snapshotId;
   THREAD recomputeThread = ThreadCreateEx([testFacility, testDay, &recomputeResult] () -> void
      {
         recomputeResult = RecomputeKpiDays(*testFacility, testDay, testDay, L"Long computation", nullptr);
      });
   AssertTrue(s_providerEntered.wait(30000));
   THREAD freezeThread = ThreadCreateEx([testFacility, &freezeResult, &snapshotId] () -> void
      {
         freezeResult = FreezeKpiSnapshot(*testFacility, 2026, nullptr, nullptr, &snapshotId);
      });
   RunKpiEngineCycle(now + 4 * 86400);
   AssertTrue(GetKpiEngineStatus(*facility, &status));
   AssertTrue(status.lastComputedDay > lastComputedDay);
   AssertEquals(RecomputeKpiDays(*facility, 20260327, 20260327, L"Other facility", nullptr), RCC_SUCCESS);
   AssertEquals(ComputeKpiDays(*testFacility, testDay, testDay, &computedDays), RCC_OPERATION_IN_PROGRESS);
   ThreadJoin(freezeThread);
   AssertEquals(freezeResult, RCC_OPERATION_IN_PROGRESS);
   s_providerWaits = false;
   s_providerReleased.set();
   ThreadJoin(recomputeThread);
   AssertEquals(recomputeResult, RCC_SUCCESS);
   AssertEquals(ComputeKpiDays(*testFacility, testDay, testDay, &computedDays), RCC_SUCCESS);
   EndTest();

   TestMeteringOutageEvents();
   TestContextSeries();
   TestModelParameters();
}

/**
 * Test interruption of KPI computation by server shutdown. Should be called after all other tests.
 */
void TestKpiEngineShutdown()
{
   StartTest(L"KPI engine - shutdown during computation");
   shared_ptr<NetObj> facility = FindObjectByName(L"kpi-engine-facility", OBJECT_FACILITY);
   AssertNotNull(facility.get());
   AssertEquals(RecomputeKpiDays(static_cast<Facility&>(*facility), 20260327, 20260327, L"Before shutdown", nullptr), RCC_SUCCESS);
   InitiateProcessShutdown();
   AssertEquals(RecomputeKpiDays(static_cast<Facility&>(*facility), 20260327, 20260327, L"After shutdown", nullptr), RCC_OPERATION_CANCELLED);
   EndTest();
}
