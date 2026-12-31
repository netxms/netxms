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
 * Skip white space around unit name. Returns start of the name and sets its length (0 if there is no unit name).
 */
static const wchar_t *TrimUnitName(const wchar_t *unit, size_t *length)
{
   if (unit == nullptr)
   {
      *length = 0;
      return L"";
   }
   while(iswspace(*unit))
      unit++;
   *length = wcslen(unit);
   while((*length > 0) && iswspace(unit[*length - 1]))
      (*length)--;
   return unit;
}

/**
 * Find accepted unit by name of given length. With ignoreCase set also finds unit written in different case ("kwh"),
 * which binding resolution does not accept.
 */
static const AcceptedUnit *FindAcceptedUnit(const wchar_t *unit, size_t length, bool ignoreCase)
{
   for(size_t i = 0; i < sizeof(s_acceptedUnits) / sizeof(AcceptedUnit); i++)
      if (MatchUnitName(unit, length, s_acceptedUnits[i].name))
         return &s_acceptedUnits[i];
   if (ignoreCase)
   {
      for(size_t i = 0; i < sizeof(s_acceptedUnits) / sizeof(AcceptedUnit); i++)
         if ((wcslen(s_acceptedUnits[i].name) == length) && !wcsnicmp(unit, s_acceptedUnits[i].name, length))
            return &s_acceptedUnits[i];
   }
   return nullptr;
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

   size_t length;
   unit = TrimUnitName(unit, &length);
   if (length == 0)
      return BindingReason::NO_UNIT;

   // Temperature and humidity are momentary values taken in canonical unit only
   if ((slot.kind == QuantityKind::TEMPERATURE) || (slot.kind == QuantityKind::HUMIDITY))
   {
      if (!MatchUnitName(unit, length, slot.canonicalUnit))
         return BindingReason::UNIT_SLOT_MISMATCH;
      if (deltaCalculation != DCM_ORIGINAL_VALUE)
         return BindingReason::RATE_WITH_DELTA;
      *kind = SeriesKind::RATE;
      *unitFactor = 1;
      return BindingReason::NONE;
   }

   for(size_t i = 0; i < sizeof(s_rejectedUnits) / sizeof(RejectedUnit); i++)
      if (MatchUnitName(unit, length, s_rejectedUnits[i].name))
         return s_rejectedUnits[i].reason;

   const AcceptedUnit *accepted = FindAcceptedUnit(unit, length, false);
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
void CollectKpiSubtree(const NetObj& root, HashSet<uint32_t> *subtree)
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
 * Related object and unit name are given separately from the DCI, so that binding can be checked with values the DCI
 * is going to get. Returns BindingReason::NONE if binding is valid. On return bindingObjectId is set if DCI is bound to
 * facility, power domain, cooling zone, or rack.
 */
static BindingReason CheckCandidate(const DCItem& dci, const DataCollectionOwner& owner, uint32_t relatedObject, const wchar_t *unitName,
      const HashSet<uint32_t>& subtree, Candidate *candidate)
{
   ResolvedBinding *b = &candidate->binding;
   const SlotDefinition& slot = *candidate->slot;

   shared_ptr<NetObj> related;
   const NetObj *bindingObject = nullptr;
   if (SlotBindingClassBit(owner.getObjectClass()) != 0)
   {
      bindingObject = &owner;
   }
   else if (relatedObject != 0)
   {
      related = FindObjectById(relatedObject);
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

   reason = ClassifySeries(slot, unitName, dci.getDeltaCalculationMethod(), dci.getDataSource(), &b->kind, &b->unitFactor);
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
 * Evaluate DCI as candidate binding with given system tag, related object, and unit name (those of the DCI, or the ones
 * it is going to get). Returns false if the tag is not a tag of a slot that is resolved (first-class, context, retired,
 * or deferred regulatory slot). Otherwise fills the candidate and the reason for its rejection (NONE if binding is valid).
 */
static bool EvaluateCandidate(const DCItem& dci, const DataCollectionOwner& owner, const wchar_t *systemTag, uint32_t relatedObject,
      const wchar_t *unitName, const HashSet<uint32_t>& subtree, Candidate *candidate, BindingReason *reason)
{
   memset(candidate, 0, sizeof(Candidate));
   ResolvedBinding *b = &candidate->binding;
   wcslcpy(b->slotTag, systemTag, MAX_DCI_TAG_LENGTH);
   wchar_t *separator = wcschr(b->slotTag, L'/');
   if (separator != nullptr)
      *separator = 0;

   candidate->slot = FindSlotDefinition(b->slotTag);
   if ((candidate->slot == nullptr) || ((candidate->slot->tier == SlotTier::DEFERRED) && !IsRegulatorySlot(*candidate->slot)))
      return false;

   bool qualifierTooLong = false;
   if (separator != nullptr)
   {
      qualifierTooLong = (wcslen(separator + 1) >= sizeof(b->qualifier) / sizeof(wchar_t));
      wcslcpy(b->qualifier, separator + 1, sizeof(b->qualifier) / sizeof(wchar_t));
   }
   b->component = static_cast<EnergyComponent>(candidate->slot->component);
   b->role = BindingRole::PRIMARY;
   b->measurementBasis = -1;
   b->dciId = dci.getId();
   b->ownerId = owner.getId();
   candidate->domainType = -1;

   *reason = CheckCandidate(dci, owner, relatedObject, unitName, subtree, candidate);
   if ((*reason == BindingReason::NONE) && qualifierTooLong)
      *reason = BindingReason::QUALIFIER_UNKNOWN_FEED;   // prefix of over-long qualifier matched a feed tag
   return true;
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
 * Resolve bindings of DCIs to slots for given facility. Candidates are DCIs with a first-class, context, retired, or
 * deferred regulatory (eed.) catalog tag that are owned by an object within the facility or bound to one; DCIs with other
 * deferred tags are not candidates.
 * Roles are assigned from the summing level of the slot: bindings at that level are PRIMARY, all others AUXILIARY.
 * Summing level is the one declared in facility's metering profile; when it is not declared, it is the single
 * level at which valid bindings of the slot were found, and if they sit at several levels no binding is PRIMARY.
 * Context slots are not summed, so they have no summing level and all their bindings are PRIMARY.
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
   CollectKpiSubtree(facility, &subtree);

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
         BindingReason reason;
         if (!EvaluateCandidate(dci, owner, systemTag.cstr(), dci.getRelatedObject(), dci.getUnitName().cstr(), subtree, &candidate, &reason))
            continue;
         ResolvedBinding *b = &candidate.binding;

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

      if (slot->tier == SlotTier::CONTEXT)
      {
         for(size_t i = start; i < end; i++)
            result->bindings.push_back(valid[i].binding);
         start = end;
         continue;
      }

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

   // Effective profile entries, in catalog order. Record can exist for a slot that was configurable in earlier version.
   size_t catalogSize;
   const SlotDefinition *catalog = GetSlotCatalog(&catalogSize);
   for(size_t i = 0; i < catalogSize; i++)
   {
      if (catalog[i].tier != SlotTier::FIRST_CLASS)
         continue;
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

/**
 * Create JSON description of object as seen by binding resolution: ID, name, class, and attributes that decide what can
 * be bound to it (type and feed tag of power domain, source kind of generator, type of cooling zone, feed tags of power
 * domains a rack is fed from). Name is null if given user cannot read the object.
 */
static json_t *BindingContextToJson(const NetObj& object, uint32_t userId)
{
   json_t *json = json_object();
   json_object_set_new(json, "id", json_integer(object.getId()));
   json_object_set_new(json, "name", object.checkAccessRights(userId, OBJECT_ACCESS_READ) ? json_string_w(object.getName()) : json_null());
   json_object_set_new(json, "class", json_string(NetObj::getObjectClassNameA(object.getObjectClass())));
   switch(object.getObjectClass())
   {
      case OBJECT_POWERDOMAIN:
      {
         const PowerDomain& domain = static_cast<const PowerDomain&>(object);
         json_object_set_new(json, "domainType", json_string(PowerDomainTypeName(domain.getDomainType())));
         String feedTag = domain.getFeedTag();
         json_object_set_new(json, "feedTag", !feedTag.isEmpty() ? json_string_w(feedTag) : json_null());
         if (domain.getDomainType() == POWER_DOMAIN_GENERATOR)
            json_object_set_new(json, "sourceKind", json_string(PowerSourceKindName(domain.getSourceKind())));
         break;
      }
      case OBJECT_COOLINGZONE:
         json_object_set_new(json, "zoneType", json_string(CoolingZoneTypeName(static_cast<const CoolingZone&>(object).getZoneType())));
         break;
      case OBJECT_RACK:
      {
         json_t *feedTags = json_array();
         unique_ptr<SharedObjectArray<NetObj>> domains = object.getParents(OBJECT_POWERDOMAIN);
         for(int i = 0; i < domains->size(); i++)
         {
            String feedTag = static_cast<PowerDomain*>(domains->get(i))->getFeedTag();
            if (!feedTag.isEmpty())
               json_array_append_new(feedTags, json_string_w(feedTag));
         }
         json_object_set_new(json, "feedTags", feedTags);
         break;
      }
      default:
         break;
   }
   return json;
}

/**
 * Check series of DCI with accepted unit against a slot that takes its quantity, whatever slot the DCI is going to feed.
 * Returns BindingReason::NONE and sets series kind if such DCI can be bound.
 */
static BindingReason CheckSeries(const DCItem& dci, const AcceptedUnit& unit, SeriesKind *kind)
{
   const SlotDefinition *slot = FindSlotDefinition(
      ((unit.quantity == QuantityKind::VOLUME) || (unit.quantity == QuantityKind::FLOW)) ? L"eed.win" : L"eed.edc");
   double unitFactor;
   BindingReason reason = ClassifySeries(*slot, dci.getUnitName().cstr(), dci.getDeltaCalculationMethod(), dci.getDataSource(), kind, &unitFactor);
   if ((reason == BindingReason::NONE) && (*kind == SeriesKind::INTERVAL))
      reason = CheckIntervalSeries(dci);
   return reason;
}

/**
 * Meter DCI found by candidate search
 */
struct MeterCandidate
{
   shared_ptr<NetObj> owner;
   shared_ptr<DCObject> dci;
   const AcceptedUnit *unit;     // nullptr if unit of the DCI is not an accepted one in any spelling
   const ResolvedBinding *binding;   // valid binding of the DCI; nullptr if there is none
};

static const char *s_quantityNames[] = { "ENERGY", "POWER", "VOLUME", "FLOW", "TEMPERATURE", "HUMIDITY" };
static const char *s_seriesKindNames[] = { "RATE", "COUNTER", "INTERVAL" };

/**
 * Create JSON description of meter DCI found by candidate search
 */
static json_t *MeterCandidateToJson(const MeterCandidate& c, const BindingSet& bindings, uint32_t userId)
{
   DCItem& dci = static_cast<DCItem&>(*c.dci);

   json_t *json = json_object();
   json_object_set_new(json, "dciId", json_integer(dci.getId()));
   json_object_set_new(json, "name", json_string_w(dci.getName().cstr()));
   json_object_set_new(json, "description", json_string_w(dci.getDescription().cstr()));

   SharedString unitName = dci.getUnitName();
   json_object_set_new(json, "unit", !unitName.isEmpty() ? json_string_w(unitName.cstr()) : json_null());
   json_object_set_new(json, "quantity", (c.unit != nullptr) ? json_string(s_quantityNames[static_cast<int>(c.unit->quantity)]) : json_null());
   if (dci.getDeltaCalculationMethod() != DCM_ORIGINAL_VALUE)
   {
      json_object_set_new(json, "deltaCalculation", json_string_w(CodeToText(dci.getDeltaCalculationMethod(), g_dciDeltaCalculationNames, L"unknown")));
      json_object_set_new(json, "dataType", json_string_w(CodeToText(dci.getTransformedDataType(), g_dciDataTypeNames, L"unknown")));
   }
   json_object_set_new(json, "retentionDays", json_integer(dci.getEffectiveRetentionTime()));
   if (dci.getStatus() != ITEM_STATUS_ACTIVE)
      json_object_set_new(json, "status", json_string_w(CodeToText(dci.getStatus(), g_dciStatusNames, L"unknown")));

   if ((dci.getTemplateId() != 0) && !dci.isTemplateOverride())
   {
      shared_ptr<NetObj> sourceTemplate = FindObjectById(dci.getTemplateId());
      json_t *reference = json_object();
      json_object_set_new(reference, "id", json_integer(dci.getTemplateId()));
      json_object_set_new(reference, "name", ((sourceTemplate != nullptr) && sourceTemplate->checkAccessRights(userId, OBJECT_ACCESS_READ)) ?
         json_string_w(sourceTemplate->getName()) : json_null());
      json_object_set_new(json, "template", reference);
   }

   if (!dci.getLastValueTimestamp().isNull())
   {
      json_object_set_new(json, "lastValue", json_string_w(dci.getLastValue()));
      json_object_set_new(json, "lastValueTime", json_time_string_ms(dci.getLastValueTimestamp().asMilliseconds()));
   }

   SharedString systemTag = dci.getSystemTag();
   json_object_set_new(json, "systemTag", !systemTag.isEmpty() ? json_string_w(systemTag.cstr()) : json_null());

   shared_ptr<NetObj> related = (dci.getRelatedObject() != 0) ? FindObjectById(dci.getRelatedObject()) : shared_ptr<NetObj>();
   json_object_set_new(json, "relatedObject", (related != nullptr) ? BindingContextToJson(*related, userId) : json_null());

   if (c.binding != nullptr)
   {
      json_object_set_new(json, "binding", json_string("VALID"));
      json_object_set_new(json, "role", json_string((c.binding->role == BindingRole::PRIMARY) ? "PRIMARY" : "AUXILIARY"));
      json_object_set_new(json, "seriesKind", json_string(s_seriesKindNames[static_cast<int>(c.binding->kind)]));
      return json;
   }

   const char *state = systemTag.isEmpty() ? "NONE" : "IGNORED_TAG";
   for(const RejectedBinding& r : bindings.rejected)
   {
      if (r.dciId == dci.getId())
      {
         state = "REJECTED";
         json_object_set_new(json, "reason", json_string(BindingReasonName(r.reason)));
         break;
      }
   }
   json_object_set_new(json, "binding", json_string(state));

   if (c.unit != nullptr)
   {
      SeriesKind kind;
      BindingReason reason = CheckSeries(dci, *c.unit, &kind);
      if (reason == BindingReason::NONE)
         json_object_set_new(json, "seriesKind", json_string(s_seriesKindNames[static_cast<int>(kind)]));
      else
         json_object_set_new(json, "seriesIssue", json_string(BindingReasonName(reason)));
   }
   return json;
}

/**
 * Longest list of meter DCIs returned by candidate search and accepted by bind request
 */
#define MAX_METER_LIST_SIZE   500

/**
 * Get document with DCIs that feed or could feed KPI computation of given facility: DCIs tagged with a catalog tag, and
 * DCIs with unit of energy, power, volume, or flow (in any spelling), that are owned by an object within the facility or
 * have related object within it. Output DCIs of the engine are left out, as well as objects and DCIs given user cannot
 * read. Request is JSON object with optional elements "scope" (ID of object within the facility: only DCIs owned by or
 * related to objects at and below it), "quantity" (ENERGY, POWER, VOLUME, or FLOW), "binding" (ALL, BOUND for DCIs with
 * valid binding, NOT_BOUND for all others) and "limit" (maximum number of DCIs, up to MAX_METER_LIST_SIZE).
 * DCIs are grouped by owner, with owners ordered by name; each owner comes with the facilities, power domains, cooling
 * zones, and racks it is a direct member of.
 */
uint32_t GetKpiMeterCandidatesDocument(const Facility& facility, json_t *request, uint32_t userId, json_t **document, StringBuffer *errorText)
{
   int quantity = -1;
   const char *quantityName = json_object_get_string_utf8(request, "quantity", nullptr);
   if (quantityName != nullptr)
   {
      for(int i = 0; i <= static_cast<int>(QuantityKind::FLOW); i++)
         if (!stricmp(quantityName, s_quantityNames[i]))
            quantity = i;
      if (quantity == -1)
      {
         SetKpiErrorText(errorText, L"Invalid quantity (expected ENERGY, POWER, VOLUME, or FLOW)");
         return RCC_INVALID_ARGUMENT;
      }
   }

   const char *filter = json_object_get_string_utf8(request, "binding", "ALL");
   bool includeBound = !stricmp(filter, "ALL") || !stricmp(filter, "BOUND");
   bool includeNotBound = !stricmp(filter, "ALL") || !stricmp(filter, "NOT_BOUND");
   if (!includeBound && !includeNotBound)
   {
      SetKpiErrorText(errorText, L"Invalid binding filter (expected ALL, BOUND, or NOT_BOUND)");
      return RCC_INVALID_ARGUMENT;
   }

   int32_t limit = json_object_get_int32(request, "limit", MAX_METER_LIST_SIZE);
   if ((limit < 1) || (limit > MAX_METER_LIST_SIZE))
   {
      SetKpiErrorText(errorText, L"Invalid limit");
      return RCC_INVALID_ARGUMENT;
   }

   HashSet<uint32_t> subtree, scopeSubtree;
   CollectKpiSubtree(facility, &subtree);
   const HashSet<uint32_t> *scope = &subtree;
   uint32_t scopeObjectId = json_object_get_uint32(request, "scope", 0);
   if (scopeObjectId != 0)
   {
      shared_ptr<NetObj> scopeObject = FindObjectById(scopeObjectId);
      if ((scopeObject == nullptr) || !subtree.contains(scopeObjectId))
      {
         SetKpiErrorText(errorText, L"Scope object is not within the facility");
         return RCC_INVALID_ARGUMENT;
      }
      CollectKpiSubtree(*scopeObject, &scopeSubtree);
      scope = &scopeSubtree;
   }

   BindingSet bindings;
   if (!ResolveFacilityBindings(facility, &bindings))
      return RCC_DB_FAILURE;

   std::vector<MeterCandidate> candidates;
   unique_ptr<SharedObjectArray<NetObj>> targets = g_idxObjectById.getObjects(
      [userId] (NetObj *object) { return object->isDataCollectionTarget() && object->checkAccessRights(userId, OBJECT_ACCESS_READ); });
   for(int i = 0; i < targets->size(); i++)
   {
      const DataCollectionOwner& owner = static_cast<const DataCollectionOwner&>(*targets->get(i));
      bool ownerInScope = scope->contains(owner.getId());
      SharedObjectArray<DCObject> items = owner.getDCObjectsByFilter(
         [ownerInScope, scope] (DCObject *object)
         {
            return (object->getType() == DCO_TYPE_ITEM) && (object->getDataSource() != DS_COMPUTED) &&
               (ownerInScope || ((object->getRelatedObject() != 0) && scope->contains(object->getRelatedObject())));
         }, userId);
      for(int j = 0; j < items.size(); j++)
      {
         const DCItem& dci = static_cast<const DCItem&>(*items.get(j));

         MeterCandidate c;
         SharedString unitName = dci.getUnitName();
         size_t length;
         const wchar_t *unit = TrimUnitName(unitName.cstr(), &length);
         c.unit = (length > 0) ? FindAcceptedUnit(unit, length, true) : nullptr;

         // Qualifier is not part of the catalog tag
         wchar_t tag[MAX_DCI_TAG_LENGTH];
         wcslcpy(tag, dci.getSystemTag().cstr(), MAX_DCI_TAG_LENGTH);
         wchar_t *separator = wcschr(tag, L'/');
         if (separator != nullptr)
            *separator = 0;
         const SlotDefinition *slot = (tag[0] != 0) ? FindSlotDefinition(tag) : nullptr;
         if ((c.unit == nullptr) && (slot == nullptr))
            continue;

         if (quantity != -1)
         {
            QuantityKind kind = (c.unit != nullptr) ? c.unit->quantity : slot->kind;
            if (static_cast<int>(kind) != quantity)
               continue;
         }

         c.binding = nullptr;
         for(const ResolvedBinding& b : bindings.bindings)
         {
            if (b.dciId == dci.getId())
            {
               c.binding = &b;
               break;
            }
         }
         if ((c.binding != nullptr) ? !includeBound : !includeNotBound)
            continue;

         c.owner = targets->getShared(i);
         c.dci = items.getShared(j);
         candidates.push_back(c);
      }
   }

   std::sort(candidates.begin(), candidates.end(),
      [] (const MeterCandidate& c1, const MeterCandidate& c2)
      {
         if (c1.owner != c2.owner)
         {
            int rc = wcsicmp(c1.owner->getName(), c2.owner->getName());
            return (rc != 0) ? (rc < 0) : (c1.owner->getId() < c2.owner->getId());
         }
         int rc = wcsicmp(c1.dci->getName().cstr(), c2.dci->getName().cstr());
         return (rc != 0) ? (rc < 0) : (c1.dci->getId() < c2.dci->getId());
      });

   json_t *objects = json_array();
   json_t *metrics = nullptr;
   size_t count = std::min(candidates.size(), static_cast<size_t>(limit));
   for(size_t i = 0; i < count; i++)
   {
      const MeterCandidate& c = candidates[i];
      if ((i == 0) || (c.owner != candidates[i - 1].owner))
      {
         json_t *object = BindingContextToJson(*c.owner, userId);
         json_t *memberOf = json_array();
         unique_ptr<SharedObjectArray<NetObj>> parents = c.owner->getParents();
         for(int j = 0; j < parents->size(); j++)
         {
            const NetObj *parent = parents->get(j);
            if ((SlotBindingClassBit(parent->getObjectClass()) != 0) && subtree.contains(parent->getId()))
               json_array_append_new(memberOf, BindingContextToJson(*parent, userId));
         }
         json_object_set_new(object, "memberOf", memberOf);
         metrics = json_array();
         json_object_set_new(object, "metrics", metrics);
         json_array_append_new(objects, object);
      }
      json_array_append_new(metrics, MeterCandidateToJson(c, bindings, userId));
   }

   *document = json_object();
   json_object_set_new(*document, "facilityId", json_integer(facility.getId()));
   json_object_set_new(*document, "objects", objects);
   json_object_set_new(*document, "metricCount", json_integer(candidates.size()));
   json_object_set_new(*document, "truncated", json_boolean(count < candidates.size()));
   return RCC_SUCCESS;
}

/**
 * Attributes of DCI that decide its binding, as JSON document for audit log
 */
static json_t *MeterAttributesToJson(const DCItem& dci)
{
   json_t *json = json_object();
   json_object_set_new(json, "systemTag", json_string_w(dci.getSystemTag().cstr()));
   json_object_set_new(json, "relatedObject", json_integer(dci.getRelatedObject()));
   json_object_set_new(json, "unitName", json_string_w(dci.getUnitName().cstr()));
   json_object_set_new(json, "retentionTime", json_integer(dci.getEffectiveRetentionTime()));
   return json;
}

/**
 * Set status and reason of failure in result of bind request for one DCI
 */
static void SetMeterBindingFailure(json_t *result, const wchar_t *text)
{
   json_object_set_new(result, "status", json_string("FAILED"));
   json_object_set_new(result, "error", json_string_w(text));
}

/**
 * Check if system tag is set and is not a tag from the slot catalog (with or without qualifier). DCI has one system
 * tag, and such tag can be the one another function of the server finds the DCI by.
 */
static bool IsForeignSystemTag(const wchar_t *systemTag)
{
   if (*systemTag == 0)
      return false;
   wchar_t tag[MAX_DCI_TAG_LENGTH];
   wcslcpy(tag, systemTag, MAX_DCI_TAG_LENGTH);
   wchar_t *separator = wcschr(tag, L'/');
   if (separator != nullptr)
      *separator = 0;
   return FindSlotDefinition(tag) == nullptr;
}

/**
 * Check and apply one element of bind request (see BindKpiMetersFromJson). Returns true if DCI was changed.
 */
static bool BindMeter(const Facility& facility, const HashSet<uint32_t>& subtree, json_t *request, bool validateOnly, const GenericClientSession *session, json_t *result)
{
   uint32_t userId = (session != nullptr) ? session->getUserId() : 0;

   uint32_t ownerId = json_object_get_uint32(request, "objectId", 0);
   uint32_t dciId = json_object_get_uint32(request, "dciId", 0);
   json_object_set_new(result, "objectId", json_integer(ownerId));
   json_object_set_new(result, "dciId", json_integer(dciId));

   shared_ptr<NetObj> owner = FindObjectById(ownerId);
   if ((owner == nullptr) || !owner->isDataCollectionTarget() || !owner->checkAccessRights(userId, OBJECT_ACCESS_READ))
   {
      SetMeterBindingFailure(result, L"Object does not exist or is not a data collection target");
      return false;
   }
   if (!owner->checkAccessRights(userId, OBJECT_ACCESS_MODIFY))
   {
      SetMeterBindingFailure(result, L"Access denied (no right to modify the object that owns the DCI)");
      return false;
   }
   shared_ptr<DCObject> dco = static_cast<DataCollectionOwner&>(*owner).getDCObjectById(dciId, userId);
   if ((dco == nullptr) || (dco->getType() != DCO_TYPE_ITEM))
   {
      SetMeterBindingFailure(result, L"DCI does not exist on the object or is not a single-value DCI");
      return false;
   }
   DCItem& dci = static_cast<DCItem&>(*dco);
   bool templateControlled = (dci.getTemplateId() != 0) && !dci.isTemplateOverride();
   SharedString currentTag = dci.getSystemTag();

   // System tag
   StringBuffer systemTag(currentTag.cstr());
   bool unbind = false;
   json_t *slotElement = json_object_get(request, "slot");
   if ((slotElement != nullptr) && !json_is_null(slotElement))
   {
      String slotTag = json_object_get_string(request, "slot", L"");
      String qualifier = json_object_get_string(request, "qualifier", L"");
      if (!json_is_string(slotElement) || slotTag.isEmpty())
      {
         SetMeterBindingFailure(result, L"Slot must be a slot tag or \"none\"");
         return false;
      }
      if (IsForeignSystemTag(currentTag.cstr()))
      {
         SetMeterBindingFailure(result, L"DCI has system tag that is not a KPI tag and can be in use by another function of the server; it is not replaced or removed");
         return false;
      }
      if (!wcsicmp(slotTag, L"none"))
      {
         unbind = true;
         systemTag.clear();
      }
      else
      {
         const SlotDefinition *slot = FindSlotDefinition(slotTag);
         if ((slot == nullptr) || ((slot->tier != SlotTier::FIRST_CLASS) && (slot->tier != SlotTier::CONTEXT)))
         {
            SetMeterBindingFailure(result, (slot == nullptr) ? L"Unknown slot tag" : L"Slot is not supported by KPI computation (deferred or retired tag)");
            return false;
         }
         if ((wcschr(qualifier, L'/') != nullptr) || (slotTag.length() + qualifier.length() + 1 >= MAX_DCI_TAG_LENGTH))
         {
            SetMeterBindingFailure(result, L"Invalid feed qualifier");
            return false;
         }
         systemTag = slotTag;
         if (!qualifier.isEmpty())
            systemTag.append(L'/').append(qualifier);
      }
   }
   else if (currentTag.isEmpty())
   {
      SetMeterBindingFailure(result, L"DCI has no system tag and slot is not given");
      return false;
   }

   // Related object
   uint32_t relatedObject = dci.getRelatedObject();
   shared_ptr<NetObj> bindingObject;
   json_t *bindingObjectElement = json_object_get(request, "bindingObjectId");
   if (!unbind && (bindingObjectElement != nullptr) && !json_is_null(bindingObjectElement))
   {
      uint32_t bindingObjectId = json_object_get_uint32(request, "bindingObjectId", 0);
      bindingObject = FindObjectById(bindingObjectId);
      if ((bindingObject == nullptr) || !bindingObject->checkAccessRights(userId, OBJECT_ACCESS_READ) || (SlotBindingClassBit(bindingObject->getObjectClass()) == 0))
      {
         SetMeterBindingFailure(result, L"Binding object does not exist or is not a facility, power domain, cooling zone, or rack");
         return false;
      }
      if (SlotBindingClassBit(owner->getObjectClass()) != 0)
      {
         if (bindingObjectId != ownerId)
         {
            SetMeterBindingFailure(result, L"DCI is owned by a facility, power domain, cooling zone, or rack and is always bound to its owner");
            return false;
         }
      }
      else
      {
         relatedObject = bindingObjectId;
      }
   }

   // Unit and retention time
   SharedString currentUnit = dci.getUnitName();
   String unitName = json_object_get_string(request, "unitName", currentUnit.cstr());
   int32_t retentionTime = 0;
   json_t *retentionElement = json_object_get(request, "retentionTime");
   if ((retentionElement != nullptr) && !json_is_null(retentionElement))
   {
      retentionTime = json_object_get_int32(request, "retentionTime", 0);
      if ((retentionTime < 1) || (retentionTime > 36600))
      {
         SetMeterBindingFailure(result, L"Retention time must be a number of days");
         return false;
      }
      if (retentionTime == dci.getEffectiveRetentionTime())
         retentionTime = 0;
   }

   bool tagChanged = wcscmp(systemTag, currentTag.cstr()) != 0;
   bool unitChanged = wcscmp(unitName, currentUnit.cstr()) != 0;
   bool relatedObjectChanged = (relatedObject != dci.getRelatedObject());
   if (templateControlled && (tagChanged || unitChanged || (retentionTime != 0)))
   {
      SetMeterBindingFailure(result, L"DCI is controlled by a template: system tag, unit, and retention time are set on the DCI of the template, only binding object can be set here");
      return false;
   }

   int32_t effectiveRetentionTime = (retentionTime != 0) ? retentionTime : dci.getEffectiveRetentionTime();
   json_object_set_new(result, "systemTag", !systemTag.isEmpty() ? json_string_w(systemTag) : json_null());
   json_object_set_new(result, "retentionDays", json_integer(effectiveRetentionTime));

   if (!unbind)
   {
      Candidate candidate;
      BindingReason reason;
      if (!EvaluateCandidate(dci, static_cast<DataCollectionOwner&>(*owner), systemTag, relatedObject, unitName, subtree, &candidate, &reason))
      {
         SetMeterBindingFailure(result, L"System tag of the DCI is not a tag of a slot supported by KPI computation");
         return false;
      }

      const ResolvedBinding& b = candidate.binding;
      shared_ptr<NetObj> resolvedObject = (b.bindingObjectId != 0) ? FindObjectById(b.bindingObjectId) : shared_ptr<NetObj>();
      json_object_set_new(result, "bindingObject", (resolvedObject != nullptr) ? BindingContextToJson(*resolvedObject, userId) : json_null());
      if (reason != BindingReason::NONE)
      {
         json_object_set_new(result, "status", json_string("REJECTED"));
         json_object_set_new(result, "reason", json_string(BindingReasonName(reason)));
         return false;
      }
      json_object_set_new(result, "seriesKind", json_string(s_seriesKindNames[static_cast<int>(b.kind)]));
      if (b.measurementBasis != -1)
         json_object_set_new(result, "measurementBasis", json_integer(b.measurementBasis));

      json_t *warnings = json_array();
      if (effectiveRetentionTime < 366 + facility.getSettlementLag())
         json_array_append_new(warnings, json_string("RETENTION_SHORTER_THAN_REPORTING_YEAR"));
      if (dci.getStatus() != ITEM_STATUS_ACTIVE)
         json_array_append_new(warnings, json_string("DCI_NOT_ACTIVE"));
      json_object_set_new(result, "warnings", warnings);
   }

   if (validateOnly)
   {
      json_object_set_new(result, "status", json_string("VALID"));
      return false;
   }
   if (!tagChanged && !unitChanged && !relatedObjectChanged && (retentionTime == 0))
   {
      json_object_set_new(result, "status", json_string("UNCHANGED"));
      return false;
   }

   json_t *oldValue = MeterAttributesToJson(dci);
   if (tagChanged)
      dci.setSystemTag(systemTag);
   if (relatedObjectChanged)
      dci.setRelatedObject(relatedObject);
   if (unitChanged)
      dci.setUnitName(SharedString(unitName));
   if (retentionTime != 0)
   {
      wchar_t text[16];
      dci.setRetentionType(DC_RETENTION_CUSTOM);
      dci.setRetention(IntegerToString(retentionTime, text));
   }
   owner->markAsModified(MODIFY_DATA_COLLECTION);
   NotifyClientsOnDCIUpdate(static_cast<DataCollectionOwner&>(*owner), &dci);

   json_t *newValue = MeterAttributesToJson(dci);
   WriteAuditLogWithJsonValues(AUDIT_OBJECTS, true, userId, (session != nullptr) ? session->getWorkstation() : nullptr,
      (session != nullptr) ? session->getId() : 0, ownerId, oldValue, newValue,
      unbind ? L"DCI \"%s\" [%u] of %s removed from KPI computation of facility %s" : L"DCI \"%s\" [%u] of %s bound for KPI computation of facility %s",
      dci.getName().cstr(), dciId, owner->getName(), facility.getName());
   json_decref(oldValue);
   json_decref(newValue);

   json_object_set_new(result, "status", json_string("APPLIED"));
   return true;
}

/**
 * Bind meter DCIs to slots of given facility from JSON request {"validateOnly", "meters"}. Each element of "meters" has
 * "objectId" and "dciId" of the DCI and any of: "slot" (slot tag, or "none" to remove the system tag) with optional
 * "qualifier" (feed qualifier), "bindingObjectId" (facility, power domain, cooling zone, or rack to set as related
 * object), "unitName", and "retentionTime" (days, set as custom retention time). Elements that are not given keep
 * values of the DCI. Every element is checked the same way binding resolution checks candidates, with the values the DCI
 * is going to get, and is applied only if resulting binding is valid, so that request cannot leave a DCI with rejected
 * binding. Delta calculation and data type are never changed. System tag, unit, and retention time of a DCI controlled
 * by a template cannot be changed, and system tag that is not a catalog tag is neither replaced nor removed. User of the session needs right to modify object that owns the DCI and to read the
 * binding object. With "validateOnly" set nothing is changed.
 * Document has result for each element in order of the request (status APPLIED, UNCHANGED, VALID for validated only,
 * REJECTED with reason of binding resolution, or FAILED with error text) and, when anything was changed, state of
 * each slot that has valid bindings after the change.
 */
uint32_t BindKpiMetersFromJson(const Facility& facility, json_t *request, const GenericClientSession *session, json_t **document, StringBuffer *errorText)
{
   json_t *meters = json_object_get(request, "meters");
   if (!json_is_array(meters) || (json_array_size(meters) == 0) || (json_array_size(meters) > MAX_METER_LIST_SIZE))
   {
      SetKpiErrorText(errorText, L"Request must have list of 1 to 500 meters");
      return RCC_INVALID_ARGUMENT;
   }
   bool validateOnly = json_object_get_boolean(request, "validateOnly", false);

   HashSet<uint32_t> subtree;
   CollectKpiSubtree(facility, &subtree);

   bool changed = false;
   json_t *results = json_array();
   size_t index;
   json_t *element;
   json_array_foreach(meters, index, element)
   {
      json_t *result = json_object();
      if (json_is_object(element))
      {
         if (BindMeter(facility, subtree, element, validateOnly, session, result))
            changed = true;
      }
      else
      {
         SetMeterBindingFailure(result, L"List element must be a JSON object");
      }
      json_array_append_new(results, result);
   }

   *document = json_object();
   json_object_set_new(*document, "facilityId", json_integer(facility.getId()));
   json_object_set_new(*document, "validateOnly", json_boolean(validateOnly));
   json_object_set_new(*document, "meters", results);

   BindingSet bindings;
   if (changed && ResolveFacilityBindings(facility, &bindings))
   {
      json_array_foreach(results, index, element)
      {
         if (strcmp(json_object_get_string_utf8(element, "status", ""), "APPLIED"))
            continue;
         uint32_t dciId = json_object_get_uint32(element, "dciId", 0);
         for(const ResolvedBinding& b : bindings.bindings)
            if (b.dciId == dciId)
               json_object_set_new(element, "role", json_string((b.role == BindingRole::PRIMARY) ? "PRIMARY" : "AUXILIARY"));
      }

      json_t *slots = json_array();
      for(const SlotLevel& level : bindings.levels)
      {
         int validCount = 0, primaryCount = 0;
         for(const ResolvedBinding& b : bindings.bindings)
         {
            if (wcscmp(b.slotTag, level.slot->tag))
               continue;
            validCount++;
            if (b.role == BindingRole::PRIMARY)
               primaryCount++;
         }

         int32_t expectedBindings = 0;
         for(const MeteringProfileEntry& e : bindings.profile)
            if (!wcscmp(e.slotTag, level.slot->tag))
               expectedBindings = e.expectedBindings;

         json_t *slot = json_object();
         json_object_set_new(slot, "slot", json_string_w(level.slot->tag));
         json_object_set_new(slot, "summingLevel", level.ambiguous ? json_null() : KpiLevelToJson(level.summingClass, level.summingDomainType));
         json_object_set_new(slot, "summingLevelDeclared", json_boolean(level.declared));
         json_object_set_new(slot, "levelAmbiguous", json_boolean(level.ambiguous));
         json_object_set_new(slot, "validBindings", json_integer(validCount));
         json_object_set_new(slot, "primaryBindings", json_integer(primaryCount));
         json_object_set_new(slot, "expectedBindings", (expectedBindings > 0) ? json_integer(expectedBindings) : json_null());
         json_array_append_new(slots, slot);
      }
      json_object_set_new(*document, "slots", slots);
   }
   return RCC_SUCCESS;
}
