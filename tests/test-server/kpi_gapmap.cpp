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
** File: kpi_gapmap.cpp
**
**/

#include <nms_common.h>
#include <nms_util.h>
#include <nxcpapi.h>
#include <nms_core.h>
#include <testtools.h>
#include <cmath>

/**
 * Get facility-local day ("YYYY-MM-DD") from element of JSON object as YYYYMMDD; 0 if element is not a valid day
 */
static int32_t JsonDay(json_t *json, const char *key)
{
   int32_t day;
   return KpiDayFromJson(json, key, &day) ? day : 0;
}

/**
 * Create tagged DCI on given object, bound to given spatial object
 */
static shared_ptr<DCItem> CreateItem(const shared_ptr<Collector>& owner, const wchar_t *tag, const wchar_t *unit, uint32_t relatedObject)
{
   DCItem *dci = new DCItem(CreateUniqueId(IDG_ITEM), L"Dummy", DS_INTERNAL, DCI_DT_FLOAT, DC_POLLING_SCHEDULE_DEFAULT, nullptr,
         DC_RETENTION_POLICY, nullptr, owner, tag, tag);
   dci->setUnitName(unit);
   dci->setRelatedObject(relatedObject);
   dci->setStatus(ITEM_STATUS_DISABLED, false);
   AssertTrue(owner->addDCObject(dci));
   shared_ptr<DCObject> object = owner->getDCObjectById(dci->getId(), 0);
   AssertNotNull(object.get());
   return static_pointer_cast<DCItem>(object);
}

/**
 * Store collected value of DCI
 */
static void StoreValue(const shared_ptr<DCItem>& dci, time_t timestamp, double value)
{
   wchar_t buffer[64];
   nx_swprintf(buffer, 64, L"%.15g", value);
   bool updateStatus;
   AssertEquals(static_cast<int>(dci->processNewValue(Timestamp::fromTime(timestamp), buffer, &updateStatus, true)), static_cast<int>(DCE_SUCCESS));
}

/**
 * Find slot in gap map
 */
static json_t *FindSlot(json_t *map, const char *tag)
{
   json_t *slots = json_object_get(map, "slots");
   size_t i;
   json_t *slot;
   json_array_foreach(slots, i, slot)
   {
      if (!strcmp(json_string_value(json_object_get(slot, "tag")), tag))
         return slot;
   }
   return nullptr;
}

/**
 * Check if array of strings contains given string
 */
static bool Contains(json_t *array, const char *value)
{
   size_t i;
   json_t *element;
   json_array_foreach(array, i, element)
   {
      if (!strcmp(json_string_value(element), value))
         return true;
   }
   return false;
}

/**
 * Test gap map
 */
void TestKpiGapMap()
{
   StartTest(L"KPI gap map - content");

   shared_ptr<Facility> facility = make_shared<Facility>(L"kpi-gap-facility");
   NetObjInsert(facility, true, false);

   json_t *attributes = json_loads("{ \"domainType\": \"PDU\", \"ratedPower\": 1000 }", 0, nullptr);
   AssertNotNull(attributes);
   shared_ptr<PowerDomain> pdu = make_shared<PowerDomain>(L"kpi-gap-pdu", attributes);
   json_decref(attributes);
   NetObjInsert(pdu, true, false);
   AssertTrue(NetObj::linkObjects(facility, pdu));

   shared_ptr<Collector> meter = make_shared<Collector>(L"kpi-gap-meter");
   NetObjInsert(meter, true, false);
   AssertTrue(NetObj::linkObjects(facility, meter));

   shared_ptr<DCItem> energy = CreateItem(meter, L"eed.eit", L"kWh", pdu->getId());
   shared_ptr<DCItem> power = CreateItem(meter, L"power.feed", L"W", pdu->getId());
   shared_ptr<DCItem> apparent = CreateItem(meter, L"eed.eit", L"VA", pdu->getId());
   shared_ptr<DCItem> retired = CreateItem(meter, L"eed.ren", L"kWh", pdu->getId());

   MeteringProfileRecord record;
   memset(&record, 0, sizeof(record));
   wcscpy(record.slotTag, L"eed.eit");
   record.state = SlotState::METERED;
   record.expectedBindings = 1;
   record.summingDomainType = -1;
   AssertEquals(SetMeteringProfileRecord(*facility, record, nullptr), RCC_SUCCESS);

   // One hour window ending an hour ago; six samples ten minutes apart, counter grows by 1 kWh per sample
   time_t from = (time(nullptr) / 3600) * 3600 - 7200;
   time_t to = from + 3600;
   for(int i = 0; i < 6; i++)
   {
      StoreValue(energy, from + i * 600, 100.0 + i);
      StoreValue(power, from + i * 600, 900.0 + i * 100);   // last value is 1400 W for rated power of 1000 W
   }
   StoreValue(energy, to, 200.0);   // end of window is exclusive

   int32_t firstDay = GetFacilityLocalDay(*facility, from);
   int32_t lastDay = GetFacilityLocalDay(*facility, to - 1);
   int days = (firstDay == lastDay) ? 1 : 2;
   uint32_t proxyId;
   AssertEquals(AddProxyDeclaration(*facility, L"eed.eit", ProxyKind::ADD, 24, firstDay, 0, L"unmetered rack", nullptr, &proxyId), RCC_SUCCESS);
   uint32_t expiredProxyId;
   AssertEquals(AddProxyDeclaration(*facility, L"eed.eit", ProxyKind::ADD, 5, 20200101, 20200131, L"old", nullptr, &expiredProxyId), RCC_SUCCESS);
   AssertEquals(SetFacilityDeclaration(*facility, L"reportedName", 20200101, L"Gap DC", nullptr), RCC_SUCCESS);

   // Power purchase agreement covering the window, and guarantee of origin that qualifies, but not for _NC (no declared granularity)
   LedgerEntry ledgerEntry;
   memset(&ledgerEntry, 0, sizeof(ledgerEntry));
   ledgerEntry.kind = LedgerEntryKind::PPA;
   ledgerEntry.energyType = LedgerEnergyType::RENEWABLE;
   ledgerEntry.quantity = 1000;
   ledgerEntry.periodFrom = (firstDay / 10000) * 10000 + 101;
   ledgerEntry.periodTo = (lastDay / 10000) * 10000 + 1231;
   wcscpy(ledgerEntry.justification, L"contract");
   uint32_t ppaId, gooId;
   AssertEquals(AddKpiLedgerEntry(*facility, ledgerEntry, nullptr, &ppaId), RCC_SUCCESS);
   ledgerEntry.kind = LedgerEntryKind::GOO;
   ledgerEntry.energyType = LedgerEnergyType::NUCLEAR;
   AssertEquals(AddKpiLedgerEntry(*facility, ledgerEntry, nullptr, &gooId), RCC_SUCCESS);

   // Power purchase agreement with recently commissioned asset also feeds the _NC quantity; on-site nuclear energy
   uint32_t ncId, onSiteId;
   ledgerEntry.kind = LedgerEntryKind::PPA;
   ledgerEntry.energyType = LedgerEnergyType::RENEWABLE;
   ledgerEntry.assetCommissioned = (firstDay / 10000 - 1) * 10000 + 101;
   AssertEquals(AddKpiLedgerEntry(*facility, ledgerEntry, nullptr, &ncId), RCC_SUCCESS);
   ledgerEntry.kind = LedgerEntryKind::OS_ADJ;
   ledgerEntry.energyType = LedgerEnergyType::NUCLEAR;
   ledgerEntry.assetCommissioned = 0;
   AssertEquals(AddKpiLedgerEntry(*facility, ledgerEntry, nullptr, &onSiteId), RCC_SUCCESS);

   // Withdrawn power purchase agreement (quantity 0) qualifies but does not satisfy its data point
   uint32_t withdrawnId;
   ledgerEntry.kind = LedgerEntryKind::PPA;
   ledgerEntry.quantity = 0;
   AssertEquals(AddKpiLedgerEntry(*facility, ledgerEntry, nullptr, &withdrawnId), RCC_SUCCESS);

   // Wait for background database writers
   json_t *map = nullptr;
   json_t *eit = nullptr, *samples = nullptr;
   for(int i = 0; i < 100; i++)
   {
      json_decref(map);
      map = BuildGapMap(*facility, from, to, 0);
      AssertNotNull(map);
      eit = FindSlot(map, "eed.eit");
      AssertNotNull(eit);
      AssertEquals(static_cast<int>(json_array_size(json_object_get(eit, "bindings"))), 1);
      samples = json_object_get(json_array_get(json_object_get(eit, "bindings"), 0), "samples");
      json_t *feed = FindSlot(map, "power.feed");
      AssertNotNull(feed);
      json_t *feedSamples = json_object_get(json_array_get(json_object_get(feed, "bindings"), 0), "samples");
      if ((json_integer_value(json_object_get(samples, "observed")) == 6) && (json_integer_value(json_object_get(feedSamples, "observed")) == 6))
         break;
      ThreadSleepMs(100);
   }

   AssertEquals(JsonDay(map, "firstDay"), firstDay);
   AssertEquals(JsonDay(map, "lastDay"), lastDay);

   // Slot with profile record, valid and rejected bindings, proxy
   AssertEquals(json_string_value(json_object_get(json_object_get(eit, "profile"), "state")), "METERED");
   json_t *effective = json_object_get(eit, "effective");
   AssertEquals(json_string_value(json_object_get(effective, "state")), "METERED");
   AssertEquals(json_string_value(json_object_get(json_object_get(effective, "summingLevel"), "domainType")), "PDU");
   AssertFalse(json_boolean_value(json_object_get(effective, "summingLevelDeclared")));
   AssertEquals(static_cast<int>(json_integer_value(json_object_get(effective, "measurementBasis"))), 2);
   AssertEquals(static_cast<int>(json_integer_value(json_object_get(eit, "primaryBindings"))), 1);
   AssertEquals(static_cast<int>(json_array_size(json_object_get(eit, "issues"))), 0);

   json_t *binding = json_array_get(json_object_get(eit, "bindings"), 0);
   AssertEquals(static_cast<uint32_t>(json_integer_value(json_object_get(binding, "dciId"))), energy->getId());
   AssertEquals(json_string_value(json_object_get(binding, "role")), "PRIMARY");
   AssertEquals(json_string_value(json_object_get(binding, "kind")), "COUNTER");
   AssertEquals(json_string_value(json_object_get(binding, "bindingObjectName")), "kpi-gap-pdu");
   AssertEquals(static_cast<int>(json_integer_value(json_object_get(binding, "nominalInterval"))), energy->getEffectivePollingInterval());
   AssertEquals(static_cast<int>(json_integer_value(json_object_get(samples, "expected"))), 3600 / energy->getEffectivePollingInterval());
   AssertEquals(static_cast<int>(json_integer_value(json_object_get(samples, "observed"))), 6);
   AssertEquals(static_cast<int>(json_integer_value(json_object_get(json_object_get(samples, "quality"), "MEASURED"))), 6);
   AssertEquals(static_cast<int>(json_integer_value(json_object_get(json_object_get(samples, "quality"), "MISSING"))), 0);
   AssertEquals(static_cast<int>(json_array_size(json_object_get(binding, "warnings"))), 0);

   json_t *rejected = json_object_get(eit, "rejected");
   AssertEquals(static_cast<int>(json_array_size(rejected)), 1);
   AssertEquals(static_cast<uint32_t>(json_integer_value(json_object_get(json_array_get(rejected, 0), "dciId"))), apparent->getId());
   AssertEquals(json_string_value(json_object_get(json_array_get(rejected, 0), "reason")), "APPARENT_POWER");

   json_t *proxies = json_object_get(eit, "proxies");
   AssertEquals(static_cast<int>(json_array_size(proxies)), 1);   // expired declaration is not in force within the window
   AssertEquals(static_cast<uint32_t>(json_integer_value(json_object_get(json_array_get(proxies, 0), "id"))), proxyId);
   AssertTrue(json_real_value(json_object_get(json_array_get(proxies, 0), "dailyEffect")) == 24.0);
   AssertEquals(static_cast<int>(json_integer_value(json_object_get(json_array_get(proxies, 0), "daysInForce"))), days);

   // Context slot is not part of metering profile; latest value exceeds rated power
   json_t *feed = FindSlot(map, "power.feed");
   AssertTrue(json_is_null(json_object_get(feed, "profile")));
   AssertTrue(json_is_null(json_object_get(feed, "effective")));
   AssertTrue(json_is_true(json_object_get(feed, "context")));
   AssertEquals(static_cast<int>(json_integer_value(json_object_get(feed, "primaryBindings"))), 1);
   binding = json_array_get(json_object_get(feed, "bindings"), 0);
   AssertEquals(json_string_value(json_object_get(binding, "kind")), "RATE");
   AssertEquals(static_cast<int>(json_integer_value(json_object_get(binding, "ratedPower"))), 1000);
   AssertTrue(Contains(json_object_get(binding, "warnings"), "RATED_POWER_EXCEEDED"));

   // Unbound first-class slot is listed, unbound context slot is not, retired slot is listed because it is still in use
   json_t *edc = FindSlot(map, "eed.edc");
   AssertNotNull(edc);
   AssertEquals(static_cast<int>(json_array_size(json_object_get(edc, "bindings"))), 0);
   AssertEquals(json_string_value(json_object_get(json_object_get(edc, "effective"), "state")), "ABSENT");
   AssertNull(FindSlot(map, "env.temp.outdoor"));
   json_t *ren = FindSlot(map, "eed.ren");
   AssertNotNull(ren);
   AssertTrue(json_boolean_value(json_object_get(ren, "retired")));
   AssertEquals(json_string_value(json_object_get(json_array_get(json_object_get(ren, "rejected"), 0), "reason")), "SLOT_RETIRED");

   // Metered energy of 5 kWh at basis 2 and proxy energy at basis 0
   json_t *basis = json_object_get(map, "eitBasis");
   AssertTrue(json_is_object(basis));
   double total = 5.0 + 24.0 * days;
   AssertEquals(static_cast<int>(json_integer_value(json_object_get(basis, "lowest"))), 0);
   AssertTrue(fabs(json_real_value(json_object_get(basis, "estimatedEnergy")) - total) < 0.000001);
   AssertTrue(fabs(json_real_value(json_array_get(json_object_get(basis, "share"), 2)) - 5.0 / total) < 0.000001);
   AssertTrue(fabs(json_real_value(json_array_get(json_object_get(basis, "share"), 0)) - 24.0 * days / total) < 0.000001);
   AssertTrue(json_real_value(json_array_get(json_object_get(basis, "share"), 3)) == 0);

   // Ledger entries with qualification, data points they satisfy, and state of annual snapshot
   json_t *ledger = json_object_get(map, "ledger");
   AssertTrue(static_cast<int>(json_array_size(ledger)) >= 3);
   json_t *contribution = json_array_get(ledger, 0);
   AssertEquals(static_cast<uint32_t>(json_integer_value(json_object_get(json_object_get(contribution, "entry"), "id"))), ppaId);
   AssertTrue(json_is_true(json_object_get(contribution, "qualifies")));
   AssertTrue(!strcmp(json_string_value(json_object_get(contribution, "quantity")), "ERES_PPA"));
   AssertTrue(!strcmp(json_string_value(json_object_get(contribution, "reason")), "ASSET_AGE_UNKNOWN"));
   contribution = json_array_get(ledger, 1);
   AssertEquals(static_cast<uint32_t>(json_integer_value(json_object_get(json_object_get(contribution, "entry"), "id"))), gooId);
   AssertTrue(json_is_true(json_object_get(contribution, "qualifies")));
   AssertTrue(json_is_false(json_object_get(contribution, "nc")));
   AssertTrue(!strcmp(json_string_value(json_object_get(contribution, "quantity")), "ENUC_GOO"));
   AssertTrue(!strcmp(json_string_value(json_object_get(contribution, "reason")), "GRANULARITY_NOT_DECLARED"));
   contribution = nullptr;
   for(size_t i = 0; (i < json_array_size(ledger)) && (contribution == nullptr); i++)
      if (static_cast<uint32_t>(json_integer_value(json_object_get(json_object_get(json_array_get(ledger, i), "entry"), "id"))) == withdrawnId)
         contribution = json_array_get(ledger, i);
   AssertNotNull(contribution);
   AssertTrue(json_is_true(json_object_get(contribution, "qualifies")));
   AssertTrue(!strcmp(json_string_value(json_object_get(contribution, "quantity")), "ENUC_PPA"));
   AssertTrue(json_real_value(json_object_get(contribution, "windowVolume")) == 0);

   json_t *dataPoints = json_object_get(json_object_get(map, "definitionSet"), "dataPoints");
   int ledgerPoints = 0;
   size_t index;
   json_t *point;
   json_array_foreach(dataPoints, index, point)
   {
      const char *pointId = json_string_value(json_object_get(point, "id"));
      if (json_is_null(json_object_get(point, "ledger")))
         continue;
      ledgerPoints++;
      AssertTrue(json_is_true(json_object_get(point, "satisfied")) == (!strcmp(pointId, "E_RES_PPA") || !strcmp(pointId, "E_RES_PPA_NC") || !strcmp(pointId, "E_NUC_GOO") || !strcmp(pointId, "E_NUC_OS")));
   }
   AssertEquals(ledgerPoints, 9);

   json_t *snapshots = json_object_get(map, "snapshots");
   AssertEquals(static_cast<int>(json_array_size(snapshots)), lastDay / 10000 - firstDay / 10000 + 1);
   json_t *snapshot = json_array_get(snapshots, 0);
   AssertEquals(static_cast<int>(json_integer_value(json_object_get(snapshot, "year"))), firstDay / 10000);
   AssertTrue(!strcmp(json_string_value(json_object_get(snapshot, "status")), "BLOCKED"));
   AssertEquals(JsonDay(snapshot, "firstUnsettledDay"), (firstDay / 10000) * 10000 + 101);
   AssertTrue(json_is_null(json_object_get(snapshot, "version")));
   AssertTrue(json_is_null(json_object_get(snapshot, "stale")));

   json_t *missing = json_object_get(map, "missingDeclarations");
   size_t keyCount;
   GetFacilityDeclarationKeys(&keyCount);
   AssertEquals(static_cast<int>(keyCount), 14);
   AssertEquals(static_cast<int>(json_array_size(missing)), 10);   // all but declared one; no records, so no emission factor is needed
   AssertFalse(Contains(missing, "reportedName"));
   AssertTrue(Contains(missing, "operatorName"));
   AssertTrue(Contains(missing, "goGranularity"));
   AssertFalse(Contains(missing, "gridEmissionFactor"));
   AssertFalse(Contains(missing, "generatorEmissionFactor"));
   AssertFalse(Contains(missing, "emissionFactorBasis"));
   AssertTrue(IsFacilityDeclarationExpected(L"reportedName"));
   AssertFalse(IsFacilityDeclarationExpected(L"gridEmissionFactor"));
   AssertFalse(IsFacilityDeclarationExpected(L"unknownKey"));
   json_decref(map);

   EndTest();

   StartTest(L"KPI gap map - window");

   AssertNull(BuildGapMap(*facility, to, from, 0));
   AssertNull(BuildGapMap(*facility, time(nullptr) + 3600, time(nullptr) + 7200, 0));

   // End of window in the future is cut at current time
   map = BuildGapMap(*facility, from, time(nullptr) + 86400, 0);
   AssertNotNull(map);
   AssertTrue(json_object_get_time(map, "to") <= time(nullptr));
   samples = json_object_get(json_array_get(json_object_get(FindSlot(map, "eed.eit"), "bindings"), 0), "samples");
   AssertEquals(static_cast<int>(json_integer_value(json_object_get(samples, "observed"))), 7);
   json_decref(map);

   // Day start is the inverse of local day
   time_t dayStart = GetFacilityLocalDayStart(*facility, firstDay);
   AssertTrue((dayStart <= from) && (from - dayStart < 25 * 3600));
   AssertEquals(GetFacilityLocalDay(*facility, dayStart), firstDay);
   AssertTrue(GetFacilityLocalDay(*facility, dayStart - 1) < firstDay);
   AssertTrue(GetFacilityLocalDayStart(*facility, 20260230) == static_cast<time_t>(-1));

   EndTest();

   meter->deleteObject();
   pdu->deleteObject();
   facility->deleteObject();

   StartTest(L"KPI gap map - emission factors");

   // One day with grid and back-up generator energy: EIT 10, EDC_GROSS 20, EDC_BG 5
   shared_ptr<Facility> carbonFacility = make_shared<Facility>(L"kpi-gap-carbon-facility");
   NetObjInsert(carbonFacility, true, false);
   KpiDailyRecord records[ENERGY_COMPONENT_COUNT];
   for(int i = 0; i < ENERGY_COMPONENT_COUNT; i++)
   {
      KpiDailyRecord *r = &records[i];
      r->facilityId = carbonFacility->getId();
      r->day = 20260301;
      r->component = static_cast<EnergyComponent>(i);
      r->value = 0;
      r->attributes = SampleAttributes();
      r->attributes.methodId = 7;
      r->state = KpiDayState::PROVISIONAL;
      r->basis.lowest = -1;
      memset(r->basis.share, 0, sizeof(r->basis.share));
      strcpy(r->inputDigest, "gap-carbon");
      r->computedAt = 1770000000;
   }
   records[static_cast<int>(EnergyComponent::EIT)].value = 10;
   records[static_cast<int>(EnergyComponent::EDC_GROSS)].value = 20;
   records[static_cast<int>(EnergyComponent::EDC_BG)].value = 5;
   AssertTrue(WriteKpiDailyRecords(records, std::vector<ComputationDiagnostic>()));

   from = GetFacilityLocalDayStart(*carbonFacility, 20260301);
   to = GetFacilityLocalDayStart(*carbonFacility, 20260302);

   map = BuildGapMap(*carbonFacility, from, to, 0);
   AssertNotNull(map);
   missing = json_object_get(map, "missingDeclarations");
   AssertTrue(Contains(missing, "gridEmissionFactor"));
   AssertTrue(Contains(missing, "generatorEmissionFactor"));
   AssertFalse(Contains(missing, "emissionFactorBasis"));   // no factor is applied yet
   json_decref(map);

   // Basis is needed once a factor is applied
   AssertEquals(SetFacilityDeclaration(*carbonFacility, L"gridEmissionFactor", 20200101, L"100", nullptr), RCC_SUCCESS);
   map = BuildGapMap(*carbonFacility, from, to, 0);
   AssertNotNull(map);
   missing = json_object_get(map, "missingDeclarations");
   AssertFalse(Contains(missing, "gridEmissionFactor"));
   AssertTrue(Contains(missing, "generatorEmissionFactor"));
   AssertTrue(Contains(missing, "emissionFactorBasis"));
   json_decref(map);

   // Generator factor declared after the window does not cover it
   AssertEquals(SetFacilityDeclaration(*carbonFacility, L"generatorEmissionFactor", 20260302, L"800", nullptr), RCC_SUCCESS);
   AssertEquals(SetFacilityDeclaration(*carbonFacility, L"emissionFactorBasis", 20200101, L"national inventory", nullptr), RCC_SUCCESS);
   map = BuildGapMap(*carbonFacility, from, to, 0);
   AssertNotNull(map);
   missing = json_object_get(map, "missingDeclarations");
   AssertTrue(Contains(missing, "generatorEmissionFactor"));
   AssertFalse(Contains(missing, "emissionFactorBasis"));
   json_decref(map);

   AssertEquals(SetFacilityDeclaration(*carbonFacility, L"generatorEmissionFactor", 20200101, L"800", nullptr), RCC_SUCCESS);
   map = BuildGapMap(*carbonFacility, from, to, 0);
   AssertNotNull(map);
   missing = json_object_get(map, "missingDeclarations");
   AssertFalse(Contains(missing, "gridEmissionFactor"));
   AssertFalse(Contains(missing, "generatorEmissionFactor"));
   AssertFalse(Contains(missing, "emissionFactorBasis"));
   json_decref(map);

   carbonFacility->deleteObject();
   EndTest();
}
