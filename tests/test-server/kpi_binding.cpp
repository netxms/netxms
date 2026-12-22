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
** File: kpi_binding.cpp
**
** Tests for KPI binding resolution against objects created through the object API.
**
**/

#include <nms_common.h>
#include <nms_util.h>
#include <nxcpapi.h>
#include <nms_core.h>
#include <testtools.h>

/**
 * Create object of given class with given name and insert it into object indexes
 */
template<typename T> static shared_ptr<T> CreateObject(const wchar_t *name)
{
   shared_ptr<T> object = make_shared<T>();
   object->setName(name);
   NetObjInsert(object, true, false);
   return object;
}

/**
 * Create power domain with given attributes (JSON definition as accepted by object creation API) under given parent
 */
static shared_ptr<PowerDomain> CreateDomain(const wchar_t *name, const char *attributes, const shared_ptr<NetObj>& parent)
{
   json_t *json = json_loads(attributes, 0, nullptr);
   AssertNotNull(json);
   AssertTrue(PowerDomain::validateAttributes(json));
   shared_ptr<PowerDomain> domain = make_shared<PowerDomain>(name, json);
   json_decref(json);
   NetObjInsert(domain, true, false);
   AssertTrue(NetObj::linkObjects(parent, domain));
   return domain;
}

/**
 * Create tagged DCI on given object. Returns DCI ID.
 */
static uint32_t CreateItem(const shared_ptr<DataCollectionTarget>& owner, const wchar_t *tag, const wchar_t *unit,
      int deltaCalculation = DCM_ORIGINAL_VALUE, uint32_t relatedObject = 0, int origin = DS_INTERNAL)
{
   DCItem *dci = new DCItem(CreateUniqueId(IDG_ITEM), L"Dummy", origin, DCI_DT_FLOAT, DC_POLLING_SCHEDULE_DEFAULT, nullptr,
         DC_RETENTION_POLICY, nullptr, owner, tag, tag);
   dci->setUnitName(unit);
   dci->setDeltaCalculation(static_cast<BYTE>(deltaCalculation));
   dci->setRelatedObject(relatedObject);
   dci->setStatus(ITEM_STATUS_DISABLED, false);
   uint32_t id = dci->getId();
   AssertTrue(owner->addDCObject(dci));
   return id;
}

/**
 * Get DCI of given object
 */
static DCItem *GetItem(const shared_ptr<DataCollectionTarget>& owner, uint32_t dciId)
{
   shared_ptr<DCObject> dci = owner->getDCObjectById(dciId, 0);
   AssertNotNull(dci);
   return static_cast<DCItem*>(dci.get());
}

/**
 * Find valid binding by DCI ID
 */
static const ResolvedBinding *FindBinding(const BindingSet& set, uint32_t dciId)
{
   for(const ResolvedBinding& b : set.bindings)
      if (b.dciId == dciId)
         return &b;
   return nullptr;
}

/**
 * Get rejection reason by DCI ID. Returns NONE if DCI is not among rejected candidates.
 */
static BindingReason RejectionReason(const BindingSet& set, uint32_t dciId)
{
   for(const RejectedBinding& r : set.rejected)
      if (r.dciId == dciId)
         return r.reason;
   return BindingReason::NONE;
}

/**
 * Find level of given slot
 */
static const SlotLevel *FindLevel(const BindingSet& set, const wchar_t *tag)
{
   for(const SlotLevel& l : set.levels)
      if (!wcscmp(l.slot->tag, tag))
         return &l;
   return nullptr;
}

/**
 * Find effective profile entry of given slot
 */
static const MeteringProfileEntry *FindEntry(const BindingSet& set, const wchar_t *tag)
{
   for(const MeteringProfileEntry& e : set.profile)
      if (!wcscmp(e.slotTag, tag))
         return &e;
   return nullptr;
}

/**
 * Set metering profile record
 */
static uint32_t SetProfile(const Facility& facility, const wchar_t *tag, SlotState state, int32_t expectedBindings,
      int32_t summingClass = 0, int32_t summingDomainType = -1, const wchar_t *comments = L"")
{
   MeteringProfileRecord record;
   memset(&record, 0, sizeof(record));
   wcslcpy(record.slotTag, tag, MAX_DCI_TAG_LENGTH);
   record.state = state;
   record.expectedBindings = expectedBindings;
   record.summingClass = summingClass;
   record.summingDomainType = summingDomainType;
   wcslcpy(record.comments, comments, 256);
   return SetMeteringProfileRecord(facility, record, nullptr);
}

/**
 * Assert that DCI is rejected with given reason
 */
#define AssertRejected(set, dciId, expected) AssertEquals(BindingReasonName(RejectionReason(set, dciId)), BindingReasonName(BindingReason::expected))

/**
 * Test binding resolution
 */
void TestKpiBindingResolution()
{
   StartTest(L"KPI binding resolution - object setup");

   shared_ptr<Facility> facility = CreateObject<Facility>(L"kpi-facility");
   shared_ptr<Facility> otherFacility = CreateObject<Facility>(L"kpi-other-facility");

   shared_ptr<PowerDomain> grid = CreateDomain(L"kpi-grid", "{ \"domainType\": \"GRID_ENTRY\" }", facility);
   shared_ptr<PowerDomain> generator = CreateDomain(L"kpi-generator", "{ \"domainType\": \"GENERATOR\", \"sourceKind\": \"NON_LOW_EMISSION\" }", facility);
   shared_ptr<PowerDomain> pv = CreateDomain(L"kpi-pv", "{ \"domainType\": \"GENERATOR\", \"sourceKind\": \"RENEWABLE\" }", facility);
   shared_ptr<PowerDomain> ups = CreateDomain(L"kpi-ups", "{ \"domainType\": \"UPS\" }", facility);
   shared_ptr<PowerDomain> pduA = CreateDomain(L"kpi-pdu-a", "{ \"domainType\": \"PDU\", \"feedTag\": \"A\", \"ratedPower\": 5000 }", ups);
   shared_ptr<PowerDomain> pduB = CreateDomain(L"kpi-pdu-b", "{ \"domainType\": \"PDU\", \"feedTag\": \"B\" }", ups);
   shared_ptr<PowerDomain> shared = CreateDomain(L"kpi-shared", "{ \"domainType\": \"UPS\" }", facility);
   AssertTrue(NetObj::linkObjects(otherFacility, shared));
   shared_ptr<PowerDomain> otherDomain = CreateDomain(L"kpi-other-pdu", "{ \"domainType\": \"PDU\" }", otherFacility);

   shared_ptr<CoolingZone> zone = CreateObject<CoolingZone>(L"kpi-zone");
   AssertTrue(NetObj::linkObjects(facility, zone));

   shared_ptr<Rack> rack = make_shared<Rack>(L"kpi-rack", 42);
   NetObjInsert(rack, true, false);
   AssertTrue(NetObj::linkObjects(pduA, rack));
   AssertTrue(NetObj::linkObjects(pduB, rack));

   shared_ptr<Collector> meter = CreateObject<Collector>(L"kpi-meter");
   AssertTrue(NetObj::linkObjects(facility, meter));
   shared_ptr<Collector> outsideMeter = CreateObject<Collector>(L"kpi-outside-meter");

   // Both binding forms: DCI on the spatial object and DCI on the meter pointing at the spatial object
   uint32_t edc = CreateItem(grid, L"eed.edc", L"MWh");
   uint32_t edcBg = CreateItem(meter, L"eed.edc_bg", L"kWh", DCM_SIMPLE, generator->getId());
   uint32_t resOs = CreateItem(outsideMeter, L"eed.res_os", L"kW", DCM_ORIGINAL_VALUE, pv->getId());
   uint32_t resOsWrongKind = CreateItem(meter, L"eed.res_os", L"kWh", DCM_ORIGINAL_VALUE, generator->getId());
   uint32_t edcWrongType = CreateItem(ups, L"eed.edc", L"kWh");

   uint32_t eitA = CreateItem(rack, L"eed.eit/A", L"kWh");
   uint32_t eitB = CreateItem(meter, L"eed.eit/B", L"Wh", DCM_ORIGINAL_VALUE, rack->getId(), DS_PUSH_AGENT);
   uint32_t eitNoQualifier = CreateItem(rack, L"eed.eit", L"kWh");
   uint32_t eitUnknownFeed = CreateItem(rack, L"eed.eit/C", L"kWh");
   uint32_t eitLongQualifier = CreateItem(rack, L"eed.eit/A234567890123456", L"kWh");
   uint32_t eitComputed = CreateItem(rack, L"eed.eit/A", L"kWh", DCM_ORIGINAL_VALUE, 0, DS_COMPUTED);
   uint32_t eitUnbound = CreateItem(meter, L"eed.eit", L"kWh");
   uint32_t eitUnboundOutside = CreateItem(outsideMeter, L"eed.eit", L"kWh");

   uint32_t feedA = CreateItem(pduA, L"power.feed/A", L"W");
   uint32_t feedB = CreateItem(pduB, L"power.feed", L"kW");
   uint32_t feedWrongQualifier = CreateItem(pduA, L"power.feed/B", L"W");
   uint32_t feedOutside = CreateItem(meter, L"power.feed", L"W", DCM_ORIGINAL_VALUE, otherDomain->getId());
   uint32_t feedOther = CreateItem(outsideMeter, L"power.feed", L"W", DCM_ORIGINAL_VALUE, otherDomain->getId());
   uint32_t feedShared = CreateItem(shared, L"power.feed", L"W");

   uint32_t win = CreateItem(facility, L"eed.win", L"m3");
   uint32_t winQualifier = CreateItem(facility, L"eed.win/A", L"m3");
   uint32_t winZone = CreateItem(zone, L"eed.win", L"m3");
   uint32_t reuseBadUnit = CreateItem(zone, L"eed.reuse", L"kwh");
   uint32_t retired = CreateItem(facility, L"eed.ren", L"kWh");
   uint32_t deferred = CreateItem(facility, L"env.temp.outdoor", L"kWh");
   uint32_t deferredRegulatory = CreateItem(facility, L"eed.nuc_os", L"kWh");
   uint32_t foreignTag = CreateItem(facility, L"iface.speed", L"kWh");

   uint32_t coolingFacility = CreateItem(facility, L"cooling.energy", L"kWh");
   uint32_t coolingZone = CreateItem(zone, L"cooling.energy", L"kW");

   EndTest();

   StartTest(L"KPI binding resolution - valid bindings");

   BindingSet set;
   AssertTrue(ResolveFacilityBindings(*facility, &set));

   const ResolvedBinding *b = FindBinding(set, edc);
   AssertNotNull(b);
   AssertEquals(b->slotTag, L"eed.edc");
   AssertEquals(b->qualifier, L"");
   AssertTrue(b->component == EnergyComponent::EDC_GROSS);
   AssertTrue(b->role == BindingRole::PRIMARY);
   AssertTrue(b->kind == SeriesKind::COUNTER);
   AssertTrue(b->unitFactor == 1000);
   AssertTrue(b->nominalInterval > 0);
   AssertEquals(b->ownerId, grid->getId());
   AssertEquals(b->bindingObjectId, grid->getId());
   AssertEquals(b->bindingObjectClass, OBJECT_POWERDOMAIN);
   AssertEquals(static_cast<int>(b->measurementBasis), -1);

   b = FindBinding(set, edcBg);
   AssertNotNull(b);
   AssertTrue(b->kind == SeriesKind::INTERVAL);
   AssertEquals(b->ownerId, meter->getId());
   AssertEquals(b->bindingObjectId, generator->getId());

   // Owner outside the facility, bound to object inside
   b = FindBinding(set, resOs);
   AssertNotNull(b);
   AssertTrue(b->kind == SeriesKind::RATE);
   AssertEquals(b->ownerId, outsideMeter->getId());
   AssertEquals(b->bindingObjectId, pv->getId());

   b = FindBinding(set, eitA);
   AssertNotNull(b);
   AssertEquals(b->slotTag, L"eed.eit");
   AssertEquals(b->qualifier, L"A");
   AssertTrue(b->role == BindingRole::PRIMARY);
   AssertEquals(b->bindingObjectClass, OBJECT_RACK);
   AssertEquals(static_cast<int>(b->measurementBasis), 3);
   AssertEquals(b->ratedPower, 0);

   b = FindBinding(set, eitB);
   AssertNotNull(b);
   AssertEquals(b->qualifier, L"B");
   AssertTrue(b->unitFactor == 0.001);
   AssertEquals(b->nominalInterval, 0);   // push origin
   AssertEquals(b->bindingObjectId, rack->getId());

   b = FindBinding(set, feedA);
   AssertNotNull(b);
   AssertEquals(static_cast<int>(b->component), -1);
   AssertTrue(b->kind == SeriesKind::RATE);
   AssertTrue(b->unitFactor == 0.001);
   AssertEquals(b->ratedPower, 5000);
   AssertEquals(static_cast<int>(b->measurementBasis), -1);

   b = FindBinding(set, feedB);   // qualifier is optional at power domain
   AssertNotNull(b);
   AssertEquals(b->qualifier, L"");

   b = FindBinding(set, win);
   AssertNotNull(b);
   AssertEquals(b->bindingObjectClass, OBJECT_FACILITY);

   AssertEquals(static_cast<int>(set.bindings.size()), 10);
   for(size_t i = 1; i < set.bindings.size(); i++)
   {
      const SlotDefinition *s1 = FindSlotDefinition(set.bindings[i - 1].slotTag);
      const SlotDefinition *s2 = FindSlotDefinition(set.bindings[i].slotTag);
      AssertTrue((s1 < s2) || ((s1 == s2) && (set.bindings[i - 1].dciId < set.bindings[i].dciId)));
   }

   EndTest();

   StartTest(L"KPI binding resolution - summing levels and roles");

   const SlotLevel *level = FindLevel(set, L"eed.edc");
   AssertNotNull(level);
   AssertFalse(level->ambiguous);
   AssertEquals(level->summingClass, OBJECT_POWERDOMAIN);
   AssertEquals(level->summingDomainType, static_cast<int32_t>(POWER_DOMAIN_GRID_ENTRY));

   level = FindLevel(set, L"eed.eit");
   AssertNotNull(level);
   AssertFalse(level->ambiguous);
   AssertEquals(level->summingClass, OBJECT_RACK);
   AssertEquals(level->summingDomainType, -1);

   level = FindLevel(set, L"power.feed");
   AssertNotNull(level);
   AssertFalse(level->ambiguous);
   AssertEquals(level->summingClass, OBJECT_POWERDOMAIN);
   AssertEquals(level->summingDomainType, static_cast<int32_t>(POWER_DOMAIN_PDU));

   level = FindLevel(set, L"cooling.energy");
   AssertNotNull(level);
   AssertTrue(level->ambiguous);
   b = FindBinding(set, coolingFacility);
   AssertNotNull(b);
   AssertTrue(b->role == BindingRole::AUXILIARY);
   b = FindBinding(set, coolingZone);
   AssertNotNull(b);
   AssertTrue(b->role == BindingRole::AUXILIARY);

   AssertNull(FindLevel(set, L"eed.reuse"));
   AssertEquals(static_cast<int>(set.levels.size()), 7);
   for(const SlotLevel& l : set.levels)
      AssertTrue(!l.declared && !l.profileContradiction && !l.basisBelowMinimum);
   AssertTrue(set.profile.empty());

   EndTest();

   StartTest(L"KPI binding resolution - rejected candidates");

   AssertRejected(set, resOsWrongKind, SOURCE_KIND_MISMATCH);
   AssertRejected(set, edcWrongType, LEVEL_NOT_ALLOWED);
   AssertRejected(set, winZone, LEVEL_NOT_ALLOWED);
   AssertRejected(set, eitNoQualifier, QUALIFIER_REQUIRED);
   AssertRejected(set, eitUnknownFeed, QUALIFIER_UNKNOWN_FEED);
   AssertRejected(set, eitLongQualifier, QUALIFIER_UNKNOWN_FEED);
   AssertRejected(set, feedWrongQualifier, QUALIFIER_UNKNOWN_FEED);
   AssertRejected(set, winQualifier, QUALIFIER_NOT_ALLOWED);
   AssertRejected(set, eitComputed, COMPUTED_ORIGIN);
   AssertRejected(set, reuseBadUnit, UNKNOWN_UNIT);
   AssertRejected(set, eitUnbound, UNBOUND);
   AssertRejected(set, feedOutside, OUTSIDE_FACILITY);
   AssertRejected(set, feedShared, AMBIGUOUS_FACILITY);
   AssertRejected(set, retired, SLOT_RETIRED);
   AssertRejected(set, deferredRegulatory, SLOT_DEFERRED);
   AssertEquals(static_cast<int>(set.rejected.size()), 15);

   // Not candidates for this facility: deferred tags other than regulatory ones, non-catalog tags, DCIs unrelated to the facility
   for(uint32_t id : { deferred, foreignTag, eitUnboundOutside, feedOther })
   {
      AssertNull(FindBinding(set, id));
      AssertEquals(BindingReasonName(RejectionReason(set, id)), "NONE");
   }

   EndTest();

   StartTest(L"KPI binding resolution - other facility");

   AssertTrue(ResolveFacilityBindings(*otherFacility, &set));
   AssertNotNull(FindBinding(set, feedOther));
   AssertNotNull(FindBinding(set, feedOutside));   // owner is in another facility, binding object is in this one
   AssertEquals(static_cast<int>(set.bindings.size()), 2);
   AssertRejected(set, feedShared, AMBIGUOUS_FACILITY);
   AssertEquals(static_cast<int>(set.rejected.size()), 1);

   shared_ptr<Facility> emptyFacility = CreateObject<Facility>(L"kpi-empty-facility");
   AssertTrue(ResolveFacilityBindings(*emptyFacility, &set));
   AssertTrue(set.bindings.empty() && set.rejected.empty() && set.levels.empty() && set.profile.empty());

   EndTest();

   StartTest(L"KPI binding resolution - storage of delta series");

   shared_ptr<Facility> deltaFacility = CreateObject<Facility>(L"kpi-delta-facility");
   uint32_t delta = CreateItem(deltaFacility, L"eed.eit", L"kWh", DCM_SIMPLE);
   uint32_t counter = CreateItem(deltaFacility, L"eed.edc", L"kWh");
   DCItem *deltaItem = GetItem(deltaFacility, delta);
   DCItem *counterItem = GetItem(deltaFacility, counter);

   // Counter reset must be seen as negative delta, both when delta is calculated and when it is stored. Original values are not affected.
   static const struct { int dataType; bool accepted; } dataTypes[] =
   {
      { DCI_DT_INT, true }, { DCI_DT_INT64, true }, { DCI_DT_FLOAT, true }, { DCI_DT_UINT, false }, { DCI_DT_UINT64, false },
      { DCI_DT_COUNTER32, false }, { DCI_DT_COUNTER64, false }, { DCI_DT_STRING, false }
   };
   for(const auto& t : dataTypes)
   {
      deltaItem->setDataType(static_cast<BYTE>(t.dataType));
      counterItem->setDataType(static_cast<BYTE>(t.dataType));
      AssertTrue(ResolveFacilityBindings(*deltaFacility, &set));
      AssertNotNull(FindBinding(set, counter));
      if (t.accepted)
         AssertNotNull(FindBinding(set, delta));
      else
         AssertRejected(set, delta, DELTA_DATA_TYPE);
   }
   deltaItem->setDataType(DCI_DT_INT64);
   json_t *settings = json_pack("{s:s}", "transformedDataType", "uint64");
   AssertEquals(deltaItem->updateFromJSON(settings, false), RCC_SUCCESS);
   json_decref(settings);
   AssertTrue(ResolveFacilityBindings(*deltaFacility, &set));
   AssertRejected(set, delta, DELTA_DATA_TYPE);
   settings = json_pack("{s:s}", "transformedDataType", "null");
   AssertEquals(deltaItem->updateFromJSON(settings, false), RCC_SUCCESS);
   json_decref(settings);

   // Every sample must be stored
   for(DCItem *dci : { deltaItem, counterItem })
      dci->setFlag(DCF_STORE_CHANGES_ONLY);
   AssertTrue(ResolveFacilityBindings(*deltaFacility, &set));
   AssertRejected(set, delta, DELTA_NOT_ALL_STORED);
   AssertNotNull(FindBinding(set, counter));
   for(DCItem *dci : { deltaItem, counterItem })
      dci->clearFlag(DCF_STORE_CHANGES_ONLY);
   AssertTrue(ResolveFacilityBindings(*deltaFacility, &set));
   AssertNotNull(FindBinding(set, delta));

   settings = json_pack("{s:i}", "sampleSaveInterval", 4);
   for(DCItem *dci : { deltaItem, counterItem })
      AssertEquals(dci->updateFromJSON(settings, false), RCC_SUCCESS);
   json_decref(settings);
   AssertTrue(ResolveFacilityBindings(*deltaFacility, &set));
   AssertRejected(set, delta, DELTA_NOT_ALL_STORED);
   AssertNotNull(FindBinding(set, counter));

   EndTest();

   StartTest(L"KPI binding resolution - nominal interval");

   b = FindBinding(set, counter);
   AssertNotNull(b);
   AssertEquals(b->nominalInterval, counterItem->getEffectivePollingInterval());
   counterItem->setPollingIntervalType(DC_POLLING_SCHEDULE_ADVANCED);
   AssertTrue(ResolveFacilityBindings(*deltaFacility, &set));
   b = FindBinding(set, counter);
   AssertNotNull(b);
   AssertEquals(b->nominalInterval, 0);   // interval of cron schedule is not known

   EndTest();

   StartTest(L"KPI metering profile - validation");

   AssertEquals(SetProfile(*facility, L"eed.eit", SlotState::METERED, 0), RCC_INVALID_ARGUMENT);   // expected count is required
   AssertEquals(SetProfile(*facility, L"eed.eit", SlotState::METERED, -1), RCC_INVALID_ARGUMENT);
   AssertEquals(SetProfile(*facility, L"eed.eit", SlotState::NOT_APPLICABLE, 0), RCC_INVALID_ARGUMENT);
   AssertEquals(SetProfile(*facility, L"eed.edc", SlotState::NOT_APPLICABLE, 0), RCC_INVALID_ARGUMENT);
   AssertEquals(SetProfile(*facility, L"eed.eit", SlotState::LEVEL_AMBIGUOUS, 0), RCC_INVALID_ARGUMENT);   // never stored
   AssertEquals(SetProfile(*facility, L"eed.eit", static_cast<SlotState>(9), 1), RCC_INVALID_ARGUMENT);
   AssertEquals(SetProfile(*facility, L"eed.unknown", SlotState::ABSENT, 0), RCC_INVALID_ARGUMENT);
   AssertEquals(SetProfile(*facility, L"eed.ren", SlotState::ABSENT, 0), RCC_INVALID_ARGUMENT);   // retired
   AssertEquals(SetProfile(*facility, L"power.in", SlotState::ABSENT, 0), RCC_INVALID_ARGUMENT);   // deferred
   AssertEquals(SetProfile(*facility, L"eed.eit/A", SlotState::ABSENT, 0), RCC_INVALID_ARGUMENT);
   AssertEquals(SetProfile(*facility, L"eed.win", SlotState::METERED, 1, OBJECT_RACK), RCC_INVALID_ARGUMENT);   // slot cannot be bound at rack
   AssertEquals(SetProfile(*facility, L"eed.eit", SlotState::METERED, 1, OBJECT_NODE), RCC_INVALID_ARGUMENT);
   AssertEquals(SetProfile(*facility, L"eed.eit", SlotState::METERED, 1, OBJECT_POWERDOMAIN), RCC_INVALID_ARGUMENT);   // domain type is required
   AssertEquals(SetProfile(*facility, L"eed.eit", SlotState::METERED, 1, OBJECT_POWERDOMAIN, 99), RCC_INVALID_ARGUMENT);
   AssertEquals(SetProfile(*facility, L"eed.eit", SlotState::METERED, 1, OBJECT_RACK, POWER_DOMAIN_PDU), RCC_INVALID_ARGUMENT);
   AssertEquals(SetProfile(*facility, L"eed.eit", SlotState::METERED, 1, 0, POWER_DOMAIN_PDU), RCC_INVALID_ARGUMENT);
   AssertEquals(SetProfile(*facility, L"eed.edc", SlotState::METERED, 1, OBJECT_POWERDOMAIN, POWER_DOMAIN_UPS), RCC_INVALID_ARGUMENT);   // grid entry only
   AssertEquals(DeleteMeteringProfileRecord(*facility, L"eed.eit", nullptr), RCC_INVALID_ARGUMENT);

   std::vector<MeteringProfileRecord> profile;
   AssertTrue(LoadMeteringProfile(facility->getId(), &profile));
   AssertTrue(profile.empty());

   EndTest();

   StartTest(L"KPI metering profile - store");

   AssertEquals(SetProfile(*facility, L"eed.eit", SlotState::METERED, 2, 0, -1, L"two feeds"), RCC_SUCCESS);
   AssertEquals(SetProfile(*facility, L"eed.reuse", SlotState::NOT_APPLICABLE, 0), RCC_SUCCESS);
   AssertEquals(SetProfile(*facility, L"eed.edc", SlotState::METERED, 1, OBJECT_POWERDOMAIN, POWER_DOMAIN_GRID_ENTRY), RCC_SUCCESS);
   AssertEquals(SetProfile(*otherFacility, L"eed.eit", SlotState::PROXIED, 0), RCC_SUCCESS);

   AssertTrue(LoadMeteringProfile(facility->getId(), &profile));
   AssertEquals(static_cast<int>(profile.size()), 3);
   AssertEquals(profile[0].slotTag, L"eed.edc");   // ordered by slot tag
   AssertEquals(profile[0].summingClass, OBJECT_POWERDOMAIN);
   AssertEquals(profile[0].summingDomainType, static_cast<int32_t>(POWER_DOMAIN_GRID_ENTRY));
   const MeteringProfileRecord *record = FindMeteringProfileRecord(profile, L"eed.eit");
   AssertNotNull(record);
   AssertTrue(record->state == SlotState::METERED);
   AssertEquals(record->expectedBindings, 2);
   AssertEquals(record->summingClass, 0);
   AssertEquals(record->summingDomainType, -1);
   AssertEquals(record->comments, L"two feeds");
   AssertNull(FindMeteringProfileRecord(profile, L"eed.win"));

   // Replace existing record
   AssertEquals(SetProfile(*facility, L"eed.eit", SlotState::METERED, 3, OBJECT_RACK), RCC_SUCCESS);
   AssertTrue(LoadMeteringProfile(facility->getId(), &profile));
   AssertEquals(static_cast<int>(profile.size()), 3);
   record = FindMeteringProfileRecord(profile, L"eed.eit");
   AssertNotNull(record);
   AssertEquals(record->expectedBindings, 3);
   AssertEquals(record->summingClass, OBJECT_RACK);
   AssertEquals(record->comments, L"");

   // Rejected change leaves stored record untouched
   AssertEquals(SetProfile(*facility, L"eed.eit", SlotState::METERED, 0), RCC_INVALID_ARGUMENT);
   AssertTrue(LoadMeteringProfile(facility->getId(), &profile));
   AssertEquals(FindMeteringProfileRecord(profile, L"eed.eit")->expectedBindings, 3);

   AssertEquals(DeleteMeteringProfileRecord(*facility, L"eed.edc", nullptr), RCC_SUCCESS);
   AssertEquals(DeleteMeteringProfileRecord(*facility, L"eed.edc", nullptr), RCC_INVALID_ARGUMENT);
   AssertTrue(LoadMeteringProfile(facility->getId(), &profile));
   AssertEquals(static_cast<int>(profile.size()), 2);
   AssertTrue(LoadMeteringProfile(otherFacility->getId(), &profile));
   AssertEquals(static_cast<int>(profile.size()), 1);

   EndTest();

   StartTest(L"KPI metering profile - declared summing level and effective entries");

   // Undeclared level with profile record: level is inferred, entry carries it
   AssertEquals(SetProfile(*facility, L"eed.eit", SlotState::METERED, 2), RCC_SUCCESS);
   AssertTrue(ResolveFacilityBindings(*facility, &set));
   level = FindLevel(set, L"eed.eit");
   AssertNotNull(level);
   AssertFalse(level->declared);
   AssertFalse(level->basisBelowMinimum);
   const MeteringProfileEntry *entry = FindEntry(set, L"eed.eit");
   AssertNotNull(entry);
   AssertTrue(entry->component == EnergyComponent::EIT);
   AssertTrue(entry->state == SlotState::METERED);
   AssertEquals(entry->expectedBindings, 2);
   AssertEquals(entry->summingClass, OBJECT_RACK);
   AssertEquals(entry->summingDomainType, -1);
   AssertEquals(static_cast<int>(entry->measurementBasis), 3);

   // Level declared at PDU: rack bindings become auxiliary, additional binding at PDU is primary
   uint32_t eitPdu = CreateItem(pduA, L"eed.eit/A", L"kWh");
   AssertTrue(ResolveFacilityBindings(*facility, &set));
   level = FindLevel(set, L"eed.eit");
   AssertNotNull(level);
   AssertTrue(level->ambiguous);
   AssertTrue(FindBinding(set, eitPdu)->role == BindingRole::AUXILIARY);
   AssertTrue(FindBinding(set, eitA)->role == BindingRole::AUXILIARY);
   entry = FindEntry(set, L"eed.eit");
   AssertNotNull(entry);
   AssertTrue(entry->state == SlotState::LEVEL_AMBIGUOUS);
   AssertEquals(static_cast<int>(entry->measurementBasis), -1);

   AssertEquals(SetProfile(*facility, L"eed.eit", SlotState::METERED, 1, OBJECT_POWERDOMAIN, POWER_DOMAIN_PDU), RCC_SUCCESS);
   AssertTrue(ResolveFacilityBindings(*facility, &set));
   level = FindLevel(set, L"eed.eit");
   AssertNotNull(level);
   AssertTrue(level->declared);
   AssertFalse(level->ambiguous);
   AssertEquals(level->summingClass, OBJECT_POWERDOMAIN);
   AssertEquals(level->summingDomainType, static_cast<int32_t>(POWER_DOMAIN_PDU));
   AssertFalse(level->basisBelowMinimum);
   AssertTrue(FindBinding(set, eitPdu)->role == BindingRole::PRIMARY);
   AssertTrue(FindBinding(set, eitA)->role == BindingRole::AUXILIARY);
   AssertTrue(FindBinding(set, eitB)->role == BindingRole::AUXILIARY);
   entry = FindEntry(set, L"eed.eit");
   AssertNotNull(entry);
   AssertTrue(entry->state == SlotState::METERED);
   AssertEquals(entry->summingClass, OBJECT_POWERDOMAIN);
   AssertEquals(static_cast<int>(entry->measurementBasis), 2);

   // Level declared where nothing is bound: no primary bindings, basis below minimum
   AssertEquals(SetProfile(*facility, L"eed.eit", SlotState::METERED, 1, OBJECT_POWERDOMAIN, POWER_DOMAIN_UPS), RCC_SUCCESS);
   AssertTrue(ResolveFacilityBindings(*facility, &set));
   level = FindLevel(set, L"eed.eit");
   AssertNotNull(level);
   AssertTrue(level->declared && level->basisBelowMinimum && !level->ambiguous);
   for(const ResolvedBinding& rb : set.bindings)
      if (!wcscmp(rb.slotTag, L"eed.eit"))
         AssertTrue(rb.role == BindingRole::AUXILIARY);
   AssertEquals(static_cast<int>(FindEntry(set, L"eed.eit")->measurementBasis), 1);

   // Declared level resolves ambiguity of cooling energy
   AssertEquals(SetProfile(*facility, L"cooling.energy", SlotState::METERED, 1, OBJECT_COOLINGZONE), RCC_SUCCESS);
   AssertTrue(ResolveFacilityBindings(*facility, &set));
   level = FindLevel(set, L"cooling.energy");
   AssertNotNull(level);
   AssertFalse(level->ambiguous);
   AssertTrue(FindBinding(set, coolingZone)->role == BindingRole::PRIMARY);
   AssertTrue(FindBinding(set, coolingFacility)->role == BindingRole::AUXILIARY);
   entry = FindEntry(set, L"cooling.energy");
   AssertNotNull(entry);
   AssertEquals(static_cast<int>(entry->component), -1);
   AssertEquals(static_cast<int>(entry->measurementBasis), -1);

   // Record for slot without bindings is passed as stored
   entry = FindEntry(set, L"eed.reuse");
   AssertNotNull(entry);
   AssertTrue(entry->state == SlotState::NOT_APPLICABLE);
   AssertEquals(entry->summingClass, 0);
   AssertNull(FindLevel(set, L"eed.reuse"));
   AssertNull(FindEntry(set, L"eed.edc"));   // no record
   AssertEquals(static_cast<int>(set.profile.size()), 3);

   EndTest();

   StartTest(L"KPI metering profile - contradiction and unclassified water");

   level = FindLevel(set, L"eed.win");
   AssertNotNull(level);
   AssertTrue(level->waterUnclassified);
   AssertFalse(level->profileContradiction);

   // Declared zero with valid binding: binding wins
   AssertEquals(SetProfile(*facility, L"eed.win", SlotState::NOT_APPLICABLE, 0), RCC_SUCCESS);
   AssertEquals(SetProfile(*facility, L"eed.win_fre", SlotState::ABSENT, 0), RCC_SUCCESS);
   AssertTrue(ResolveFacilityBindings(*facility, &set));
   level = FindLevel(set, L"eed.win");
   AssertNotNull(level);
   AssertTrue(level->profileContradiction);
   AssertFalse(level->waterUnclassified);   // freshwater part is declared
   AssertTrue(FindBinding(set, win)->role == BindingRole::PRIMARY);
   entry = FindEntry(set, L"eed.win");
   AssertNotNull(entry);
   AssertTrue(entry->state == SlotState::METERED);
   AssertEquals(entry->summingClass, OBJECT_FACILITY);

   AssertEquals(DeleteMeteringProfileRecord(*facility, L"eed.win_fre", nullptr), RCC_SUCCESS);
   uint32_t winFre = CreateItem(facility, L"eed.win_fre", L"m3");
   AssertTrue(ResolveFacilityBindings(*facility, &set));
   AssertNotNull(FindBinding(set, winFre));
   AssertFalse(FindLevel(set, L"eed.win")->waterUnclassified);   // freshwater part is bound
   AssertFalse(FindLevel(set, L"eed.win_fre")->waterUnclassified);

   EndTest();

   StartTest(L"KPI metering profile - nuclear generator");

   // Total energy consumption summed at grid entry: complete without nuclear generator only
   AssertEquals(SetProfile(*facility, L"eed.edc", SlotState::METERED, 1, OBJECT_POWERDOMAIN, POWER_DOMAIN_GRID_ENTRY), RCC_SUCCESS);
   AssertTrue(ResolveFacilityBindings(*facility, &set));
   AssertFalse(FindLevel(set, L"eed.edc")->nuclearUnmetered);
   AssertTrue(FindEntry(set, L"eed.edc")->state == SlotState::METERED);

   shared_ptr<PowerDomain> nuclear = CreateDomain(L"kpi-nuclear", "{ \"domainType\": \"GENERATOR\", \"sourceKind\": \"NUCLEAR\" }", facility);
   AssertTrue(ResolveFacilityBindings(*facility, &set));
   level = FindLevel(set, L"eed.edc");
   AssertNotNull(level);
   AssertTrue(level->nuclearUnmetered);
   AssertTrue(FindEntry(set, L"eed.edc")->state == SlotState::ABSENT);
   AssertTrue(FindBinding(set, edc)->role == BindingRole::PRIMARY);   // binding itself is valid
   AssertFalse(FindLevel(set, L"eed.eit")->nuclearUnmetered);

   json_t *map = BuildGapMap(*facility, 1774562400, 1774648800, 0);
   AssertNotNull(map);
   bool issueReported = false, deferredReported = false;
   json_t *slots = json_object_get(map, "slots");
   for(size_t i = 0; i < json_array_size(slots); i++)
   {
      json_t *slot = json_array_get(slots, i);
      const char *tag = json_string_value(json_object_get(slot, "tag"));
      if (!strcmp(tag, "eed.edc"))
      {
         json_t *issues = json_object_get(slot, "issues");
         for(size_t j = 0; j < json_array_size(issues); j++)
            if (!strcmp(json_string_value(json_array_get(issues, j)), "NUCLEAR_GENERATION_UNMETERED"))
               issueReported = true;
         AssertTrue(!strcmp(json_string_value(json_object_get(json_object_get(slot, "effective"), "state")), "ABSENT"));
      }
      else if (!strcmp(tag, "eed.nuc_os"))
      {
         AssertTrue(json_is_true(json_object_get(slot, "deferred")));
         AssertEquals(static_cast<int>(json_array_size(json_object_get(slot, "rejected"))), 1);
         deferredReported = true;
      }
      else
      {
         AssertTrue(strcmp(tag, "env.temp.outdoor") != 0);
      }
   }
   AssertTrue(issueReported);
   AssertTrue(deferredReported);
   json_decref(map);

   // Meter at facility level sees every supply
   AssertEquals(SetProfile(*facility, L"eed.edc", SlotState::METERED, 1, OBJECT_FACILITY), RCC_SUCCESS);
   AssertTrue(ResolveFacilityBindings(*facility, &set));
   AssertFalse(FindLevel(set, L"eed.edc")->nuclearUnmetered);
   AssertTrue(FindEntry(set, L"eed.edc")->state == SlotState::METERED);

   AssertEquals(DeleteMeteringProfileRecord(*facility, L"eed.edc", nullptr), RCC_SUCCESS);
   nuclear->deleteObject();
   AssertTrue(ResolveFacilityBindings(*facility, &set));
   AssertFalse(FindLevel(set, L"eed.edc")->nuclearUnmetered);

   EndTest();

   StartTest(L"KPI metering profile - removed with facility");

   AssertEquals(SetProfile(*emptyFacility, L"eed.eit", SlotState::ABSENT, 0), RCC_SUCCESS);
   AssertTrue(LoadMeteringProfile(emptyFacility->getId(), &profile));
   AssertEquals(static_cast<int>(profile.size()), 1);

   // Database part of object deletion, which otherwise runs in the background after the object is deleted
   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
   AssertTrue(emptyFacility->deleteFromDatabase(hdb));
   DBConnectionPoolReleaseConnection(hdb);
   AssertTrue(LoadMeteringProfile(emptyFacility->getId(), &profile));
   AssertTrue(profile.empty());
   emptyFacility->deleteObject();
   AssertTrue(LoadMeteringProfile(otherFacility->getId(), &profile));
   AssertEquals(static_cast<int>(profile.size()), 1);

   EndTest();
}
