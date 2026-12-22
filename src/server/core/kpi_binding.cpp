/*
** NetXMS - Network Management System
** Copyright (C) 2003-2026 Victor Kirhenshtein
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
**/

#include "nxcore.h"
#include <algorithm>

#define DEBUG_TAG L"kpi.binding"

/**
 * Binding reason names (index = BindingReason value)
 */
static const char *s_reasonNames[] =
{
   "NONE", "COMPUTED_ORIGIN", "NO_UNIT", "APPARENT_POWER", "REACTIVE_POWER", "NOT_A_FLOW_QUANTITY",
   "UNKNOWN_UNIT", "UNIT_SLOT_MISMATCH", "RATE_WITH_DELTA", "AVERAGE_DELTA_ON_QUANTITY",
   "UNBOUND", "OUTSIDE_FACILITY", "AMBIGUOUS_FACILITY", "SLOT_RETIRED", "LEVEL_NOT_ALLOWED",
   "SOURCE_KIND_MISMATCH", "QUALIFIER_REQUIRED", "QUALIFIER_NOT_ALLOWED", "QUALIFIER_UNKNOWN_FEED", "SLOT_DEFERRED",
   "DELTA_DATA_TYPE", "DELTA_NOT_ALL_STORED"
};

/**
 * Get symbolic name of binding reason
 */
const char *BindingReasonName(BindingReason reason)
{
   size_t index = static_cast<size_t>(reason);
   return (index < sizeof(s_reasonNames) / sizeof(s_reasonNames[0])) ? s_reasonNames[index] : "UNKNOWN";
}

/**
 * Unit accepted for bound series. Factor converts stored value to canonical unit of the quantity (kWh, kW, m3, m3/h).
 */
struct AcceptedUnit
{
   const wchar_t *name;
   QuantityKind quantity;
   double factor;
};

static const AcceptedUnit s_acceptedUnits[] =
{
   { L"Wh", QuantityKind::ENERGY, 0.001 },
   { L"kWh", QuantityKind::ENERGY, 1 },
   { L"MWh", QuantityKind::ENERGY, 1000 },
   { L"GWh", QuantityKind::ENERGY, 1000000 },
   { L"W", QuantityKind::POWER, 0.001 },
   { L"kW", QuantityKind::POWER, 1 },
   { L"MW", QuantityKind::POWER, 1000 },
   { L"m3", QuantityKind::VOLUME, 1 },
   { L"m\x00B3", QuantityKind::VOLUME, 1 },
   { L"L", QuantityKind::VOLUME, 0.001 },
   { L"l", QuantityKind::VOLUME, 0.001 },
   { L"m3/h", QuantityKind::FLOW, 1 },
   { L"m\x00B3/h", QuantityKind::FLOW, 1 },
   { L"L/h", QuantityKind::FLOW, 0.001 },
   { L"l/h", QuantityKind::FLOW, 0.001 },
   { L"L/min", QuantityKind::FLOW, 0.06 },
   { L"l/min", QuantityKind::FLOW, 0.06 },
   { L"L/s", QuantityKind::FLOW, 3.6 },
   { L"l/s", QuantityKind::FLOW, 3.6 }
};

/**
 * Unit that is recognized and never accepted
 */
struct RejectedUnit
{
   const wchar_t *name;
   BindingReason reason;
};

static const RejectedUnit s_rejectedUnits[] =
{
   { L"VA", BindingReason::APPARENT_POWER },
   { L"kVA", BindingReason::APPARENT_POWER },
   { L"MVA", BindingReason::APPARENT_POWER },
   { L"var", BindingReason::REACTIVE_POWER },
   { L"kvar", BindingReason::REACTIVE_POWER },
   { L"A", BindingReason::NOT_A_FLOW_QUANTITY },
   { L"%", BindingReason::NOT_A_FLOW_QUANTITY }
};

/**
 * Compare unit name of given length with name from unit table (exact, case-sensitive)
 */
static inline bool MatchUnitName(const wchar_t *unit, size_t length, const wchar_t *name)
{
   return (wcslen(name) == length) && !wcsncmp(unit, name, length);
}

/**
 * Classify series bound to given slot by unit name (as configured on the DCI, multiplier setting is not considered),
 * delta calculation method (DCM_*) and origin (DS_*). Returns BindingReason::NONE and fills series kind and
 * unit factor if series is usable, otherwise first matching reason for rejection.
 */
BindingReason ClassifySeries(const SlotDefinition& slot, const wchar_t *unit, int deltaCalculation, int origin, SeriesKind *kind, double *unitFactor)
{
   if (origin == DS_COMPUTED)
      return BindingReason::COMPUTED_ORIGIN;

   if (unit == nullptr)
      return BindingReason::NO_UNIT;
   while(iswspace(*unit))
      unit++;
   size_t length = wcslen(unit);
   while((length > 0) && iswspace(unit[length - 1]))
      length--;
   if (length == 0)
      return BindingReason::NO_UNIT;

   for(size_t i = 0; i < sizeof(s_rejectedUnits) / sizeof(RejectedUnit); i++)
      if (MatchUnitName(unit, length, s_rejectedUnits[i].name))
         return s_rejectedUnits[i].reason;

   const AcceptedUnit *accepted = nullptr;
   for(size_t i = 0; i < sizeof(s_acceptedUnits) / sizeof(AcceptedUnit); i++)
   {
      if (MatchUnitName(unit, length, s_acceptedUnits[i].name))
      {
         accepted = &s_acceptedUnits[i];
         break;
      }
   }
   if (accepted == nullptr)
      return BindingReason::UNKNOWN_UNIT;

   // Slot takes its own quantity; energy and volume slots also take the corresponding rate, integrated over time
   bool rate = (accepted->quantity == QuantityKind::POWER) || (accepted->quantity == QuantityKind::FLOW);
   if ((accepted->quantity != slot.kind) &&
       !((slot.kind == QuantityKind::ENERGY) && (accepted->quantity == QuantityKind::POWER)) &&
       !((slot.kind == QuantityKind::VOLUME) && (accepted->quantity == QuantityKind::FLOW)))
      return BindingReason::UNIT_SLOT_MISMATCH;

   if (rate)
   {
      if (deltaCalculation != DCM_ORIGINAL_VALUE)
         return BindingReason::RATE_WITH_DELTA;
      *kind = SeriesKind::RATE;
   }
   else if (deltaCalculation == DCM_ORIGINAL_VALUE)
   {
      *kind = SeriesKind::COUNTER;
   }
   else if (deltaCalculation == DCM_SIMPLE)
   {
      *kind = SeriesKind::INTERVAL;
   }
   else
   {
      return BindingReason::AVERAGE_DELTA_ON_QUANTITY;
   }
   *unitFactor = accepted->factor;
   return BindingReason::NONE;
}

/**
 * Collect IDs of given object and all objects below it. Object hierarchy is a DAG, so each object is expanded once.
 */
static void CollectSubtree(const NetObj& root, HashSet<uint32_t> *subtree)
{
   subtree->put(root.getId());
   std::vector<shared_ptr<NetObj>> queue;
   unique_ptr<SharedObjectArray<NetObj>> children = root.getChildren();
   for(int i = 0; i < children->size(); i++)
      queue.push_back(children->getShared(i));
   while(!queue.empty())
   {
      shared_ptr<NetObj> object = queue.back();
      queue.pop_back();
      if (subtree->contains(object->getId()))
         continue;
      subtree->put(object->getId());
      children = object->getChildren();
      for(int i = 0; i < children->size(); i++)
         queue.push_back(children->getShared(i));
   }
}

/**
 * Check if given object belongs to more than one facility (has more than one facility among its ancestors)
 */
static bool IsInSeveralFacilities(const NetObj& object)
{
   int count = 0;
   HashSet<uint32_t> visited;
   visited.put(object.getId());
   std::vector<shared_ptr<NetObj>> queue;
   unique_ptr<SharedObjectArray<NetObj>> parents = object.getParents();
   for(int i = 0; i < parents->size(); i++)
      queue.push_back(parents->getShared(i));
   while(!queue.empty())
   {
      shared_ptr<NetObj> parent = queue.back();
      queue.pop_back();
      if (visited.contains(parent->getId()))
         continue;
      visited.put(parent->getId());
      if (parent->getObjectClass() == OBJECT_FACILITY)
      {
         if (++count > 1)
            return true;
         continue;   // facilities are not nested
      }
      parents = parent->getParents();
      for(int i = 0; i < parents->size(); i++)
         queue.push_back(parents->getShared(i));
   }
   return false;
}

/**
 * Check feed qualifier of series bound to given object
 */
static BindingReason CheckQualifier(const SlotDefinition& slot, const wchar_t *qualifier, const NetObj& bindingObject)
{
   int objectClass = bindingObject.getObjectClass();
   if (*qualifier == 0)
      return ((slot.qualifierRequiredAt & SlotBindingClassBit(objectClass)) != 0) ? BindingReason::QUALIFIER_REQUIRED : BindingReason::NONE;

   if (objectClass == OBJECT_POWERDOMAIN)
      return static_cast<const PowerDomain&>(bindingObject).getFeedTag().equals(qualifier) ? BindingReason::NONE : BindingReason::QUALIFIER_UNKNOWN_FEED;

   if (objectClass == OBJECT_RACK)
   {
      unique_ptr<SharedObjectArray<NetObj>> domains = bindingObject.getParents(OBJECT_POWERDOMAIN);
      for(int i = 0; i < domains->size(); i++)
         if (static_cast<PowerDomain*>(domains->get(i))->getFeedTag().equals(qualifier))
            return BindingReason::NONE;
      return BindingReason::QUALIFIER_UNKNOWN_FEED;
   }

   return BindingReason::QUALIFIER_NOT_ALLOWED;
}

/**
 * Measurement basis of IT energy metered at given level: rack 3, PDU or busway 2, UPS 1, anything else 0
 */
static int16_t MeasurementBasis(int32_t objectClass, int32_t domainType)
{
   if (objectClass == OBJECT_RACK)
      return 3;
   if (objectClass != OBJECT_POWERDOMAIN)
      return 0;
   if ((domainType == POWER_DOMAIN_PDU) || (domainType == POWER_DOMAIN_BUSWAY))
      return 2;
   return (domainType == POWER_DOMAIN_UPS) ? 1 : 0;
}

/**
 * Check if counter decrease gives negative result when delta is calculated for or stored as given data type
 */
static inline bool IsSignedNumericType(int dataType)
{
   return (dataType == DCI_DT_INT) || (dataType == DCI_DT_INT64) || (dataType == DCI_DT_FLOAT);
}

/**
 * Check that every stored sample of DCI with delta calculation holds the whole quantity since previous stored sample, and
 * that reset of the counter can be seen in stored data. After a reset delta of unsigned type is a huge number, and delta
 * of counter type can be dropped without a trace, together with energy of that interval.
 */
static BindingReason CheckIntervalSeries(const DCItem& dci)
{
   if (!IsSignedNumericType(dci.getDataType()) || !IsSignedNumericType(dci.getTransformedDataType()))
      return BindingReason::DELTA_DATA_TYPE;
   if (dci.isStoreChangesOnly() || (dci.getSampleSaveInterval() > 1))
      return BindingReason::DELTA_NOT_ALL_STORED;
   return BindingReason::NONE;
}

/**
 * Binding being resolved
 */
struct Candidate
{
   ResolvedBinding binding;
   const SlotDefinition *slot;
   int32_t domainType;     // PowerDomainType if bound to power domain; -1 otherwise
};

/**
 * Check candidate binding of given DCI and fill binding data. Slot tag, qualifier, DCI ID and owner ID are already set.
 * Returns BindingReason::NONE if binding is valid. On return bindingObjectId is set if DCI is bound to facility,
 * power domain, cooling zone, or rack.
 */
static BindingReason CheckCandidate(const DCItem& dci, const DataCollectionOwner& owner, const HashSet<uint32_t>& subtree, Candidate *candidate)
{
   ResolvedBinding *b = &candidate->binding;
   const SlotDefinition& slot = *candidate->slot;

   shared_ptr<NetObj> related;
   const NetObj *bindingObject = nullptr;
   if (SlotBindingClassBit(owner.getObjectClass()) != 0)
   {
      bindingObject = &owner;
   }
   else if (dci.getRelatedObject() != 0)
   {
      related = FindObjectById(dci.getRelatedObject());
      if ((related != nullptr) && (SlotBindingClassBit(related->getObjectClass()) != 0))
         bindingObject = related.get();
   }
   if (bindingObject == nullptr)
      return BindingReason::UNBOUND;

   b->bindingObjectId = bindingObject->getId();
   b->bindingObjectClass = bindingObject->getObjectClass();
   if (!subtree.contains(bindingObject->getId()))
      return BindingReason::OUTSIDE_FACILITY;
   if (IsInSeveralFacilities(*bindingObject))
      return BindingReason::AMBIGUOUS_FACILITY;

   if (slot.tier == SlotTier::RETIRED)
      return BindingReason::SLOT_RETIRED;
   if (slot.tier == SlotTier::DEFERRED)
      return BindingReason::SLOT_DEFERRED;

   if ((slot.bindableClasses & SlotBindingClassBit(b->bindingObjectClass)) == 0)
      return BindingReason::LEVEL_NOT_ALLOWED;
   if (b->bindingObjectClass == OBJECT_POWERDOMAIN)
   {
      const PowerDomain& domain = static_cast<const PowerDomain&>(*bindingObject);
      candidate->domainType = domain.getDomainType();
      if ((slot.domainTypeMask != 0) && ((slot.domainTypeMask & (1 << domain.getDomainType())) == 0))
         return BindingReason::LEVEL_NOT_ALLOWED;
      if ((domain.getDomainType() == POWER_DOMAIN_GENERATOR) && (slot.sourceKindMask != 0) && ((slot.sourceKindMask & (1 << domain.getSourceKind())) == 0))
         return BindingReason::SOURCE_KIND_MISMATCH;
      b->ratedPower = domain.getRatedPower();
   }

   BindingReason reason = CheckQualifier(slot, b->qualifier, *bindingObject);
   if (reason != BindingReason::NONE)
      return reason;

   reason = ClassifySeries(slot, dci.getUnitName().cstr(), dci.getDeltaCalculationMethod(), dci.getDataSource(), &b->kind, &b->unitFactor);
   if (reason != BindingReason::NONE)
      return reason;

   if (b->kind == SeriesKind::INTERVAL)
   {
      reason = CheckIntervalSeries(dci);
      if (reason != BindingReason::NONE)
         return reason;
   }

   // Effective polling interval is never 0 (it is the default one for DCI with advanced schedule), so event-driven
   // origins and advanced schedules are tested explicitly
   int origin = dci.getDataSource();
   b->nominalInterval = ((origin == DS_PUSH_AGENT) || (origin == DS_OTLP) || dci.isAdvancedSchedule()) ?
      0 : dci.getEffectivePollingInterval();

   if (slot.component == static_cast<int16_t>(EnergyComponent::EIT))
      b->measurementBasis = MeasurementBasis(b->bindingObjectClass, candidate->domainType);
   return BindingReason::NONE;
}

/**
 * Check if deferred slot names a regulatory quantity (eed. tag). A DCI tagged with such slot is expected to count and
 * is reported as rejected; other deferred tags (power, cooling, environment) are vocabulary for later use.
 */
static inline bool IsRegulatorySlot(const SlotDefinition& slot)
{
   return !wcsncmp(slot.tag, L"eed.", 4);
}

/**
 * Find generator of nuclear source kind within facility. Returns its ID or 0 if there is none.
 */
static uint32_t FindNuclearGenerator(const HashSet<uint32_t>& subtree)
{
   unique_ptr<SharedObjectArray<NetObj>> domains = g_idxObjectById.getObjects(
      [&subtree] (NetObj *object)
      {
         if ((object->getObjectClass() != OBJECT_POWERDOMAIN) || !subtree.contains(object->getId()))
            return false;
         const PowerDomain *domain = static_cast<const PowerDomain*>(object);
         return (domain->getDomainType() == POWER_DOMAIN_GENERATOR) && (domain->getSourceKind() == POWER_SOURCE_NUCLEAR);
      });
   return !domains->isEmpty() ? domains->get(0)->getId() : 0;
}

/**
 * Resolve bindings of DCIs to slots for given facility. Candidates are DCIs with a first-class, retired, or deferred
 * regulatory (eed.) catalog tag that are owned by an object within the facility or bound to one; DCIs with other
 * deferred tags are not candidates.
 * Roles are assigned from the summing level of the slot: bindings at that level are PRIMARY, all others AUXILIARY.
 * Summing level is the one declared in facility's metering profile; when it is not declared, it is the single
 * level at which valid bindings of the slot were found, and if they sit at several levels no binding is PRIMARY.
 * Energy of a nuclear generator is taken by no slot, so total energy consumption summed below facility level cannot be
 * complete when the facility has one: eed.edc is then absent in the effective profile.
 * Returns false if metering profile of the facility cannot be read from database; result is not valid then.
 */
bool ResolveFacilityBindings(const Facility& facility, BindingSet *result)
{
   result->bindings.clear();
   result->rejected.clear();
   result->levels.clear();
   result->profile.clear();

   // Without profile summing levels and slot states would be inferred as if nothing was declared
   std::vector<MeteringProfileRecord> profile;
   if (!LoadMeteringProfile(facility.getId(), &profile))
   {
      nxlog_debug_tag(DEBUG_TAG, 3, L"Facility %s [%u]: cannot resolve bindings (metering profile cannot be read)", facility.getName(), facility.getId());
      return false;
   }

   HashSet<uint32_t> subtree;
   CollectSubtree(facility, &subtree);

   std::vector<Candidate> valid;
   unique_ptr<SharedObjectArray<NetObj>> targets = g_idxObjectById.getObjects([] (NetObj *object) { return object->isDataCollectionTarget(); });
   for(int i = 0; i < targets->size(); i++)
   {
      const DataCollectionOwner& owner = static_cast<const DataCollectionOwner&>(*targets->get(i));
      SharedObjectArray<DCObject> items = owner.getDCObjectsByFilter(
         [] (DCObject *object) { return (object->getType() == DCO_TYPE_ITEM) && (*object->getSystemTag().cstr() != 0); });
      for(int j = 0; j < items.size(); j++)
      {
         const DCItem& dci = static_cast<const DCItem&>(*items.get(j));
         SharedString systemTag = dci.getSystemTag();

         Candidate candidate;
         memset(&candidate, 0, sizeof(candidate));
         ResolvedBinding *b = &candidate.binding;
         wcslcpy(b->slotTag, systemTag.cstr(), MAX_DCI_TAG_LENGTH);
         wchar_t *separator = wcschr(b->slotTag, L'/');
         if (separator != nullptr)
            *separator = 0;

         candidate.slot = FindSlotDefinition(b->slotTag);
         if ((candidate.slot == nullptr) || ((candidate.slot->tier == SlotTier::DEFERRED) && !IsRegulatorySlot(*candidate.slot)))
            continue;

         bool qualifierTooLong = false;
         if (separator != nullptr)
         {
            qualifierTooLong = (wcslen(separator + 1) >= sizeof(b->qualifier) / sizeof(wchar_t));
            wcslcpy(b->qualifier, separator + 1, sizeof(b->qualifier) / sizeof(wchar_t));
         }
         b->component = static_cast<EnergyComponent>(candidate.slot->component);
         b->role = BindingRole::PRIMARY;
         b->measurementBasis = -1;
         b->dciId = dci.getId();
         b->ownerId = owner.getId();
         candidate.domainType = -1;

         BindingReason reason = CheckCandidate(dci, owner, subtree, &candidate);
         if ((reason == BindingReason::NONE) && qualifierTooLong)
            reason = BindingReason::QUALIFIER_UNKNOWN_FEED;   // prefix of over-long qualifier matched a feed tag
         if (reason == BindingReason::NONE)
         {
            valid.push_back(candidate);
            continue;
         }

         // Candidates that have nothing to do with this facility are not reported
         if (!subtree.contains(owner.getId()) && ((b->bindingObjectId == 0) || !subtree.contains(b->bindingObjectId)))
            continue;

         RejectedBinding r;
         wcslcpy(r.systemTag, systemTag.cstr(), MAX_DCI_TAG_LENGTH);
         r.dciId = b->dciId;
         r.ownerId = b->ownerId;
         r.bindingObjectId = b->bindingObjectId;
         r.reason = reason;
         result->rejected.push_back(r);
         nxlog_debug_tag(DEBUG_TAG, 4, L"Facility %s [%u]: DCI [%u] \"%s\" on %s [%u] with tag \"%s\" rejected (%hs)",
            facility.getName(), facility.getId(), r.dciId, dci.getName().cstr(), owner.getName(), r.ownerId, r.systemTag, BindingReasonName(reason));
      }
   }

   std::sort(valid.begin(), valid.end(),
      [] (const Candidate& c1, const Candidate& c2) { return (c1.slot != c2.slot) ? (c1.slot < c2.slot) : (c1.binding.dciId < c2.binding.dciId); });
   std::sort(result->rejected.begin(), result->rejected.end(),
      [] (const RejectedBinding& r1, const RejectedBinding& r2)
      {
         int rc = wcscmp(r1.systemTag, r2.systemTag);
         return (rc != 0) ? (rc < 0) : (r1.dciId < r2.dciId);
      });

   // Bindings of one slot are adjacent after sorting
   size_t start = 0;
   while(start < valid.size())
   {
      const SlotDefinition *slot = valid[start].slot;
      size_t end = start + 1;
      while((end < valid.size()) && (valid[end].slot == slot))
         end++;

      SlotLevel level;
      memset(&level, 0, sizeof(level));
      level.slot = slot;
      level.summingDomainType = -1;

      const MeteringProfileRecord *record = FindMeteringProfileRecord(profile, slot->tag);
      if ((record != nullptr) && (record->summingClass != 0))
      {
         level.declared = true;
         level.summingClass = record->summingClass;
         level.summingDomainType = record->summingDomainType;
      }
      else
      {
         level.summingClass = valid[start].binding.bindingObjectClass;
         level.summingDomainType = valid[start].domainType;
         for(size_t i = start + 1; i < end; i++)
            if ((valid[i].binding.bindingObjectClass != level.summingClass) || (valid[i].domainType != level.summingDomainType))
               level.ambiguous = true;
         if (level.ambiguous)
         {
            level.summingClass = 0;
            level.summingDomainType = -1;
            nxlog_debug_tag(DEBUG_TAG, 4, L"Facility %s [%u]: slot %s is bound at several levels and has no primary bindings",
               facility.getName(), facility.getId(), slot->tag);
         }
      }

      for(size_t i = start; i < end; i++)
      {
         if (level.ambiguous || (valid[i].binding.bindingObjectClass != level.summingClass) || (valid[i].domainType != level.summingDomainType))
            valid[i].binding.role = BindingRole::AUXILIARY;
         result->bindings.push_back(valid[i].binding);
      }

      level.profileContradiction = (record != nullptr) && (record->state == SlotState::NOT_APPLICABLE);
      level.basisBelowMinimum = (slot->component == static_cast<int16_t>(EnergyComponent::EIT)) && !level.ambiguous &&
         (MeasurementBasis(level.summingClass, level.summingDomainType) < 2);
      result->levels.push_back(level);
      start = end;
   }

   // Water input without freshwater part: neither bound nor declared in profile
   for(SlotLevel& level : result->levels)
   {
      if (level.slot->component != static_cast<int16_t>(EnergyComponent::WIN))
         continue;
      bool classified = false;
      for(const SlotLevel& l : result->levels)
         if (l.slot->component == static_cast<int16_t>(EnergyComponent::WIN_FRE))
            classified = true;
      for(const MeteringProfileRecord& r : profile)
      {
         const SlotDefinition *slot = FindSlotDefinition(r.slotTag);
         if ((slot != nullptr) && (slot->component == static_cast<int16_t>(EnergyComponent::WIN_FRE)))
            classified = true;
      }
      level.waterUnclassified = !classified;
   }

   // Total energy consumption summed at grid entries is completed by generator subsets, and no subset takes nuclear generation
   uint32_t nuclearGeneratorId = FindNuclearGenerator(subtree);
   if (nuclearGeneratorId != 0)
   {
      for(SlotLevel& level : result->levels)
      {
         if ((level.slot->component == static_cast<int16_t>(EnergyComponent::EDC_GROSS)) && !level.ambiguous && (level.summingClass != OBJECT_FACILITY))
         {
            level.nuclearUnmetered = true;
            nxlog_debug_tag(DEBUG_TAG, 4, L"Facility %s [%u]: slot %s is not summed at facility level and facility has nuclear generator [%u], total energy consumption cannot be complete",
               facility.getName(), facility.getId(), level.slot->tag, nuclearGeneratorId);
         }
      }
   }

   // Effective profile entries, in catalog order
   size_t catalogSize;
   const SlotDefinition *catalog = GetSlotCatalog(&catalogSize);
   for(size_t i = 0; i < catalogSize; i++)
   {
      const MeteringProfileRecord *record = FindMeteringProfileRecord(profile, catalog[i].tag);
      if (record == nullptr)
         continue;

      MeteringProfileEntry e;
      memset(&e, 0, sizeof(e));
      wcslcpy(e.slotTag, record->slotTag, MAX_DCI_TAG_LENGTH);
      e.component = static_cast<EnergyComponent>(catalog[i].component);
      e.state = record->state;
      e.expectedBindings = record->expectedBindings;
      e.summingClass = record->summingClass;
      e.summingDomainType = record->summingDomainType;
      e.measurementBasis = -1;

      for(const SlotLevel& level : result->levels)
      {
         if (level.slot != &catalog[i])
            continue;
         if (level.ambiguous)
         {
            e.state = SlotState::LEVEL_AMBIGUOUS;
         }
         else
         {
            e.summingClass = level.summingClass;
            e.summingDomainType = level.summingDomainType;
            if (level.nuclearUnmetered)
            {
               e.state = SlotState::ABSENT;
            }
            else if (level.profileContradiction)
            {
               // Binding wins over declared zero; expected binding count stays as declared, so a record
               // without it is invalid for the provider until the profile is corrected
               e.state = SlotState::METERED;
               nxlog_debug_tag(DEBUG_TAG, 4, L"Facility %s [%u]: slot %s is declared not applicable and has valid bindings",
                  facility.getName(), facility.getId(), catalog[i].tag);
            }
         }
         break;
      }
      if ((catalog[i].component == static_cast<int16_t>(EnergyComponent::EIT)) && (e.summingClass != 0))
         e.measurementBasis = MeasurementBasis(e.summingClass, e.summingDomainType);
      result->profile.push_back(e);
   }
   return true;
}
