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
** File: kpi_engine.cpp
**
**/

#include "nxcore.h"
#include <cmath>

#define DEBUG_TAG L"kpi.engine"

/**
 * Default retention time of mirrored DCIs (days)
 */
#define MIRROR_RETENTION_TIME L"3660"

/**
 * Lock held while engine cycle is running
 */
static Mutex s_cycleLock;

/**
 * Definition of DCI that mirrors daily records of one component
 */
struct MirrorDefinition
{
   const wchar_t *name;
   const wchar_t *systemTag;
   const wchar_t *unit;
};

/**
 * Mirrored DCIs (index = EnergyComponent)
 */
static const MirrorDefinition s_mirrors[ENERGY_COMPONENT_COUNT] =
{
   { L"KPI.Component.EIT", L"kpi.component.eit", L"kWh" },
   { L"KPI.Component.EDC_GROSS", L"kpi.component.edc_gross", L"kWh" },
   { L"KPI.Component.EDC_BG", L"kpi.component.edc_bg", L"kWh" },
   { L"KPI.Component.RES_OS", L"kpi.component.res_os", L"kWh" },
   { L"KPI.Component.HU", L"kpi.component.hu", L"kWh" },
   { L"KPI.Component.WIN", L"kpi.component.win", L"m\x00B3" },
   { L"KPI.Component.WIN_FRE", L"kpi.component.win_fre", L"m\x00B3" },
   { L"KPI.Component.REUSE", L"kpi.component.reuse", L"kWh" }
};

/**
 * Subset relations between components checked after computation
 */
static const EnergyComponent s_subsets[][2] =
{
   { EnergyComponent::EDC_BG, EnergyComponent::EDC_GROSS },
   { EnergyComponent::RES_OS, EnergyComponent::EDC_GROSS },
   { EnergyComponent::WIN_FRE, EnergyComponent::WIN }
};

/**
 * Get name of skip reason
 */
const wchar_t *KpiSkipReasonName(KpiSkipReason reason)
{
   static const wchar_t *names[] = { L"NONE", L"ENGINE_DISABLED", L"PROVIDER_NOT_REGISTERED", L"TIME_ZONE_UNAVAILABLE", L"FACILITY_IN_DESIGN", L"DATABASE_FAILURE" };
   int index = static_cast<int>(reason);
   return ((index >= 0) && (index < static_cast<int>(sizeof(names) / sizeof(names[0])))) ? names[index] : L"UNKNOWN";
}

/**
 * Get facility-local day (YYYYMMDD) of given moment by given time zone rule
 */
static int32_t LocalDay(const TimeZoneRule& rule, time_t t)
{
   int year, month, day;
   rule.toLocalDate(t, &year, &month, &day);
   return year * 10000 + month * 100 + day;
}

/**
 * Get bounds of given facility-local day (valid calendar date as YYYYMMDD) by given time zone rule and check
 * if its settlement point (given number of days after the end of the day) is reached. Length of a day
 * follows from the rule and is not always 24 hours.
 */
void GetKpiDayPlan(const TimeZoneRule& rule, int32_t day, time_t now, int32_t settlementLag, KpiDayPlan *plan)
{
   int32_t nextDay = AddDaysToKpiDay(day, 1);
   plan->day = day;
   plan->start = rule.localDayStart(day / 10000, (day / 100) % 100, day % 100);
   plan->end = rule.localDayStart(nextDay / 10000, (nextDay / 100) % 100, nextDay % 100);
   plan->settle = (now >= plan->end + static_cast<time_t>(settlementLag) * 86400);
}

/**
 * Get last computable facility-local day: day is computable when given margin has passed after its end,
 * because samples after the end of the day are needed to resolve the boundary.
 */
int32_t GetLastComputableKpiDay(const TimeZoneRule& rule, time_t now, int32_t marginSeconds)
{
   // Day is computable when the moment "margin ago" is already within one of the following days
   return AddDaysToKpiDay(LocalDay(rule, now - marginSeconds), -1);
}

/**
 * Select days to be processed in one engine cycle, oldest first: computable days starting with clip day (0 = no clipping,
 * -1 = facility is in design and has no days to process) that are not settled, from the earliest day with records
 * (given as list of days with records, ordered by day) or, for facility without records, the last
 * "settlement lag + 1" computable days. At most KPI_MAX_DAYS_PER_CYCLE days are selected.
 */
void PlanKpiEngineDays(const TimeZoneRule& rule, time_t now, int32_t marginSeconds, int32_t settlementLag, int32_t clipDay,
      const std::vector<std::pair<int32_t, KpiDayState>>& existingDays, std::vector<KpiDayPlan> *plan)
{
   plan->clear();
   if (clipDay < 0)
      return;

   int32_t lastDay = GetLastComputableKpiDay(rule, now, marginSeconds);
   int32_t day = existingDays.empty() ? AddDaysToKpiDay(lastDay, -settlementLag) : existingDays.front().first;
   if (day < clipDay)
      day = clipDay;

   size_t index = 0;
   while((day != 0) && (day <= lastDay) && (plan->size() < KPI_MAX_DAYS_PER_CYCLE))
   {
      while((index < existingDays.size()) && (existingDays[index].first < day))
         index++;
      if ((index == existingDays.size()) || (existingDays[index].first != day) || (existingDays[index].second != KpiDayState::SETTLED))
      {
         KpiDayPlan p;
         GetKpiDayPlan(rule, day, now, settlementLag, &p);
         plan->push_back(p);
      }
      day = AddDaysToKpiDay(day, 1);
   }
}

/**
 * Check if stored records of a day were computed from input with given digest by method with given registry ID
 */
bool IsKpiDayUpToDate(const std::vector<KpiDailyRecord>& stored, const char *digest, uint32_t methodId)
{
   if (stored.empty())
      return false;
   for(const KpiDailyRecord& r : stored)
      if ((r.attributes.methodId != methodId) || strcmp(r.inputDigest, digest))
         return false;
   return true;
}

/**
 * Everything needed to compute days of one facility. Resolved once and applied to every day computed with it.
 */
struct FacilityContext
{
   shared_ptr<Facility> facility;
   shared_ptr<ComputationProvider> provider;
   uint32_t methodId;
   int32_t marginSeconds;
   TimeZoneRule rule;
   int32_t clipDay;
   std::vector<ResolvedBinding> bindings;        // valid bindings of slots that feed a component
   std::vector<ContextSeries> contextSeries;     // valid bindings of context slots declared by the provider, without samples
   std::vector<MeteringProfileEntry> profile;    // effective profile entries of slots that feed a component
   std::vector<ModelParameterSetRecord> modelParameters;    // usable sets of model parameters declared by the provider
   shared_ptr<DCItem> mirrors[ENERGY_COMPONENT_COUNT];
};

/**
 * Check if days of given facility can be computed and get what is needed for that from the facility itself
 */
static KpiSkipReason CheckFacility(const Facility& facility, time_t now, bool logWarnings, shared_ptr<ComputationProvider> *provider,
      uint32_t *methodId, TimeZoneRule *rule, int32_t *clipDay)
{
   *methodId = 0;
   *clipDay = 0;

   SharedString providerId = facility.getProviderId();
   if (providerId.isEmpty())
      return KpiSkipReason::ENGINE_DISABLED;

   KpiSkipReason reason = KpiSkipReason::NONE;
   *provider = FindComputationProvider(providerId, methodId);
   if (*provider == nullptr)
   {
      if (logWarnings)
         nxlog_debug_tag(DEBUG_TAG, 3, L"Facility %s [%u] skipped: computation provider \"%s\" is not registered", facility.getName(), facility.getId(), providerId.cstr());
      reason = KpiSkipReason::PROVIDER_NOT_REGISTERED;
   }

   if (!facility.getTimeZoneRule(rule))
   {
      if (logWarnings && (reason == KpiSkipReason::NONE))
         nxlog_debug_tag(DEBUG_TAG, 3, L"Facility %s [%u] skipped: time zone is not set", facility.getName(), facility.getId());
      return (reason != KpiSkipReason::NONE) ? reason : KpiSkipReason::TIME_ZONE_UNAVAILABLE;
   }

   // Declaration that cannot be read is not taken as absent: days could be computed and settled without clipping
   if (!GetFacilityClipDay(facility, LocalDay(*rule, now), clipDay))
   {
      if (logWarnings)
         nxlog_debug_tag(DEBUG_TAG, 3, L"Facility %s [%u] skipped: declarations cannot be read", facility.getName(), facility.getId());
      *clipDay = 0;
      return KpiSkipReason::DATABASE_FAILURE;
   }
   if (reason != KpiSkipReason::NONE)
      return reason;
   return (*clipDay < 0) ? KpiSkipReason::FACILITY_IN_DESIGN : KpiSkipReason::NONE;
}

/**
 * Find DCIs mirroring daily records on given facility by system tag and create those that do not exist.
 * Existing DCIs are never changed.
 */
static void EnsureMirrorItems(const shared_ptr<Facility>& facility, shared_ptr<DCItem> *mirrors)
{
   for(int i = 0; i < ENERGY_COMPONENT_COUNT; i++)
   {
      const wchar_t *systemTag = s_mirrors[i].systemTag;
      shared_ptr<DCObject> dci = facility->getDCObjectByFilter(
         [systemTag] (DCObject *object) -> bool
         {
            return (object->getType() == DCO_TYPE_ITEM) && (object->getDataSource() == DS_COMPUTED) && !wcscmp(object->getSystemTag().cstr(), systemTag);
         });
      if (dci == nullptr)
      {
         wchar_t description[128];
         nx_swprintf(description, 128, L"Daily value of component %s", EnergyComponentName(static_cast<EnergyComponent>(i)));
         DCItem *item = new DCItem(CreateUniqueId(IDG_ITEM), s_mirrors[i].name, DS_COMPUTED, DCI_DT_FLOAT, DC_POLLING_SCHEDULE_DEFAULT, nullptr,
            DC_RETENTION_CUSTOM, MIRROR_RETENTION_TIME, facility, description, systemTag);
         item->setUnitName(s_mirrors[i].unit);
         if (!facility->addDCObject(item))
         {
            delete item;
            nxlog_debug_tag(DEBUG_TAG, 3, L"Facility %s [%u]: cannot create DCI %s", facility->getName(), facility->getId(), s_mirrors[i].name);
            continue;
         }
         dci = facility->getDCObjectById(item->getId(), 0);
         nxlog_debug_tag(DEBUG_TAG, 4, L"Facility %s [%u]: DCI %s created", facility->getName(), facility->getId(), s_mirrors[i].name);
      }
      mirrors[i] = static_pointer_cast<DCItem>(dci);
   }
}

/**
 * Get valid bindings of context slots declared by given provider
 */
static void GetContextSeries(const ComputationProvider& provider, const BindingSet& bindings, std::vector<ContextSeries> *series)
{
   std::vector<const wchar_t*> slots = provider.contextSlots();
   for(const ResolvedBinding& b : bindings.bindings)
   {
      if (std::none_of(slots.begin(), slots.end(), [&b] (const wchar_t *tag) { return !wcscmp(tag, b.slotTag); }))
         continue;

      series->emplace_back();
      ContextSeries& s = series->back();
      s.binding = b;
      s.domainType = -1;
      if (b.bindingObjectClass == OBJECT_POWERDOMAIN)
      {
         shared_ptr<NetObj> domain = FindObjectById(b.bindingObjectId, OBJECT_POWERDOMAIN);
         if (domain != nullptr)
            s.domainType = static_cast<const PowerDomain&>(*domain).getDomainType();
      }
   }
}

/**
 * Prepare computation context for given facility: provider, time zone, clip day, resolved bindings,
 * effective profile, model parameters and mirrored DCIs. Returns reason for which days of the facility cannot be computed.
 */
static KpiSkipReason PrepareContext(const Facility& facility, time_t now, bool logWarnings, FacilityContext *context)
{
   KpiSkipReason reason = CheckFacility(facility, now, logWarnings, &context->provider, &context->methodId, &context->rule, &context->clipDay);
   if (reason != KpiSkipReason::NONE)
      return reason;

   context->marginSeconds = context->provider->inputMarginSeconds();

   // Bindings resolved without metering profile would make every component MISSING, and such days could be settled
   BindingSet bindings;
   if (!ResolveFacilityBindings(facility, &bindings))
   {
      if (logWarnings)
         nxlog_debug_tag(DEBUG_TAG, 3, L"Facility %s [%u] skipped: bindings cannot be resolved", facility.getName(), facility.getId());
      return KpiSkipReason::DATABASE_FAILURE;
   }
   if (!GetModelParameterInputs(facility, *context->provider, &context->modelParameters))
   {
      if (logWarnings)
         nxlog_debug_tag(DEBUG_TAG, 3, L"Facility %s [%u] skipped: model parameters cannot be read", facility.getName(), facility.getId());
      return KpiSkipReason::DATABASE_FAILURE;
   }
   for(const ResolvedBinding& b : bindings.bindings)
      if (static_cast<int>(b.component) >= 0)
         context->bindings.push_back(b);
   GetContextSeries(*context->provider, bindings, &context->contextSeries);
   for(const MeteringProfileEntry& e : bindings.profile)
      if (static_cast<int>(e.component) >= 0)
         context->profile.push_back(e);

   // Slot bound at several levels without stored profile record has no effective entry yet
   for(const SlotLevel& level : bindings.levels)
   {
      if (!level.ambiguous || (level.slot->component < 0))
         continue;
      bool found = false;
      for(const MeteringProfileEntry& e : context->profile)
         if (!wcscmp(e.slotTag, level.slot->tag))
            found = true;
      if (found)
         continue;

      MeteringProfileEntry e;
      memset(&e, 0, sizeof(e));
      wcslcpy(e.slotTag, level.slot->tag, MAX_DCI_TAG_LENGTH);
      e.component = static_cast<EnergyComponent>(level.slot->component);
      e.state = SlotState::LEVEL_AMBIGUOUS;
      e.summingDomainType = -1;
      e.measurementBasis = -1;
      context->profile.push_back(e);
   }

   context->facility = static_pointer_cast<Facility>(FindObjectById(facility.getId(), OBJECT_FACILITY));
   if (context->facility != nullptr)
      EnsureMirrorItems(context->facility, context->mirrors);
   return KpiSkipReason::NONE;
}

/**
 * Read samples of bound series for given day and margin around it. Series of DCI deleted after binding resolution has no
 * samples. Returns false on database failure.
 */
static bool ReadSeriesSamples(const FacilityContext& context, const KpiDayPlan& plan, const ResolvedBinding& binding, std::vector<AttributedSample> *samples)
{
   shared_ptr<DCItem> dci = FindKpiBoundItem(binding.ownerId, binding.dciId);
   return (dci == nullptr) ||
      ReadAttributedSamples(*dci, Timestamp::fromTime(plan.start - context.marginSeconds), Timestamp::fromTime(plan.end + context.marginSeconds), *samples);
}

/**
 * Assemble provider input for one day. Returns false on database failure.
 */
static bool AssembleInput(const FacilityContext& context, const KpiDayPlan& plan, uint32_t facilityId, ComputationInput *input)
{
   input->facilityId = facilityId;
   input->dayStart = plan.start;
   input->dayEnd = plan.end;
   input->marginSeconds = context.marginSeconds;
   input->profile = context.profile;

   input->series.reserve(context.bindings.size());
   for(const ResolvedBinding& b : context.bindings)
   {
      input->series.emplace_back();
      ResolvedSeries& series = input->series.back();
      series.binding = b;
      if (!ReadSeriesSamples(context, plan, b, &series.samples))
         return false;
   }

   input->contextSeries = context.contextSeries;
   for(ContextSeries& series : input->contextSeries)
      if (!ReadSeriesSamples(context, plan, series.binding, &series.samples))
         return false;

   for(const ModelParameterSetRecord *r : GetModelParameterSetsInForce(context.modelParameters, context.provider->id(), plan.day))
   {
      input->modelParameters.emplace_back();
      ModelParameterSet& set = input->modelParameters.back();
      set.objectId = r->objectId;
      set.values = r->values;
   }

   return GetProxyDeclarationsInForce(facilityId, plan.day, &input->proxies);
}

/**
 * Check measurement basis of IT energy reported by the provider. Basis that cannot be true is recorded as unknown.
 */
static void CheckEitBasis(const Facility& facility, const KpiDayPlan& plan, const ComputationInput& input, const ComponentValue& eit, EitBasis *basis)
{
   bool valid = (eit.attributes.quality != SampleQuality::MISSING);
   if (valid)
   {
      int16_t highest = -1;
      for(const ResolvedSeries& s : input.series)
         if ((s.binding.component == EnergyComponent::EIT) && (s.binding.measurementBasis > highest))
            highest = s.binding.measurementBasis;
      for(const ProxyDeclaration& p : input.proxies)
         if ((p.component == EnergyComponent::EIT) && (highest < 0))
            highest = 0;

      if ((basis->lowest < -1) || (basis->lowest > 3) || ((basis->lowest > highest) && (eit.attributes.quality != SampleQuality::ESTIMATED)))
      {
         nxlog_write_tag(NXLOG_WARNING, DEBUG_TAG, L"Facility %s [%u], day %d: measurement basis %d of IT energy is not supported by its inputs (highest basis %d)",
            facility.getName(), facility.getId(), plan.day, basis->lowest, highest);
         valid = false;
      }

      if (valid && (eit.value != 0))
      {
         double sum = 0;
         for(int i = 0; i < 4; i++)
            sum += basis->share[i];
         if (!(fabs(sum - 1) <= 1e-6))
         {
            nxlog_write_tag(NXLOG_WARNING, DEBUG_TAG, L"Facility %s [%u], day %d: shares of IT energy by measurement basis sum to %f",
               facility.getName(), facility.getId(), plan.day, sum);
            valid = false;
         }
      }
   }

   if (!valid)
   {
      basis->lowest = -1;
      memset(basis->share, 0, sizeof(basis->share));
   }
}

/**
 * Build daily records from provider output: method registry ID of every component is the one of the provider,
 * component with value that is not a finite number is recorded as missing.
 */
static void BuildRecords(const FacilityContext& context, const Facility& facility, const KpiDayPlan& plan, const ComputationInput& input,
      ComputationOutput *output, const char *digest, KpiDayState state, time_t computedAt, KpiDailyRecord *records)
{
   for(int i = 0; i < ENERGY_COMPONENT_COUNT; i++)
   {
      ComponentValue& c = output->components[i];
      c.attributes.methodId = context.methodId;
      if ((c.attributes.quality != SampleQuality::MISSING) && !std::isfinite(c.value))
      {
         nxlog_debug_tag(DEBUG_TAG, 1, L"Facility %s [%u], day %d: value of component %s is not a finite number and is recorded as missing",
            facility.getName(), facility.getId(), plan.day, EnergyComponentName(static_cast<EnergyComponent>(i)));
         c.attributes.quality = SampleQuality::MISSING;
         c.attributes.completeness = 0;
      }
      if (c.attributes.quality == SampleQuality::MISSING)
      {
         c.value = NAN;
         c.attributes.bounded = false;
      }
      else if (c.attributes.bounded && (!std::isfinite(c.attributes.lower) || !std::isfinite(c.attributes.upper)))
      {
         nxlog_debug_tag(DEBUG_TAG, 1, L"Facility %s [%u], day %d: bounds of component %s are not finite numbers and are dropped",
            facility.getName(), facility.getId(), plan.day, EnergyComponentName(static_cast<EnergyComponent>(i)));
         c.attributes.bounded = false;
      }
      if (!c.attributes.bounded)
      {
         c.attributes.lower = 0;
         c.attributes.upper = 0;
      }
      if (!std::isfinite(c.attributes.completeness))
         c.attributes.completeness = 0;

      KpiDailyRecord *r = &records[i];
      r->facilityId = facility.getId();
      r->day = plan.day;
      r->component = static_cast<EnergyComponent>(i);
      r->value = c.value;
      r->attributes = c.attributes;
      r->state = state;
      r->basis.lowest = -1;
      memset(r->basis.share, 0, sizeof(r->basis.share));
      strlcpy(r->inputDigest, digest, sizeof(r->inputDigest));
      r->computedAt = computedAt;
   }

   CheckEitBasis(facility, plan, input, output->components[static_cast<int>(EnergyComponent::EIT)], &output->eitBasis);
   records[static_cast<int>(EnergyComponent::EIT)].basis = output->eitBasis;
}

/**
 * Check subset relations between computed components. Values are never changed.
 */
static void CheckSubsets(const Facility& facility, const KpiDayPlan& plan, const KpiDailyRecord *records)
{
   for(size_t i = 0; i < sizeof(s_subsets) / sizeof(s_subsets[0]); i++)
   {
      const KpiDailyRecord& subset = records[static_cast<int>(s_subsets[i][0])];
      const KpiDailyRecord& parent = records[static_cast<int>(s_subsets[i][1])];
      if ((subset.attributes.quality == SampleQuality::MISSING) || (parent.attributes.quality == SampleQuality::MISSING) || (subset.value <= parent.value))
         continue;

      nxlog_debug_tag(DEBUG_TAG, 1, L"Facility %s [%u], day %d: component %s (%f) exceeds %s (%f)", facility.getName(), facility.getId(), plan.day,
         EnergyComponentName(subset.component), subset.value, EnergyComponentName(parent.component), parent.value);
      EventBuilder(EVENT_KPI_SUBSET_VIOLATION, facility.getId())
         .param(L"facility", facility.getName())
         .param(L"day", plan.day)
         .param(L"subsetComponent", EnergyComponentName(subset.component))
         .param(L"parentComponent", EnergyComponentName(parent.component))
         .param(L"subsetValue", subset.value)
         .param(L"parentValue", parent.value)
         .post();
   }
}

/**
 * Compare numbers as they read back from database (records written by older versions to
 * PostgreSQL have six decimal places, and some databases return numbers with 15 significant digits)
 */
static inline bool IsSameNumber(double n1, double n2)
{
   if (std::isnan(n1) || std::isnan(n2))
      return std::isnan(n1) && std::isnan(n2);
   return fabs(n1 - n2) <= 1e-6 + 1e-9 * fabs(n1);
}

/**
 * Check if computed record is the same as stored one (state, digest and computation time are not compared)
 */
static bool IsSameRecord(const KpiDailyRecord& r1, const KpiDailyRecord& r2)
{
   if ((r1.attributes.quality != r2.attributes.quality) || (r1.attributes.bounded != r2.attributes.bounded) ||
       !IsSameNumber(r1.value, r2.value) || !IsSameNumber(r1.attributes.completeness, r2.attributes.completeness) ||
       (r1.basis.lowest != r2.basis.lowest))
      return false;
   if (r1.attributes.bounded && (!IsSameNumber(r1.attributes.lower, r2.attributes.lower) || !IsSameNumber(r1.attributes.upper, r2.attributes.upper)))
      return false;
   for(int i = 0; i < 4; i++)
      if (!IsSameNumber(r1.basis.share[i], r2.basis.share[i]))
         return false;
   return true;
}

/**
 * Find stored record of given component
 */
static const KpiDailyRecord *FindRecord(const std::vector<KpiDailyRecord>& records, EnergyComponent component)
{
   for(const KpiDailyRecord& r : records)
      if (r.component == component)
         return &r;
   return nullptr;
}

/**
 * Write samples of mirrored DCIs for one day: one sample per component at the start of the day, no sample
 * for missing component. New sample replaces stored sample of that day and is in the database when DCI accepts it,
 * so repeated writes of same day cannot be reordered; sample of component that became missing is removed if records
 * of the day are replaced.
 */
static void WriteMirrorSamples(const shared_ptr<DCItem> *mirrors, const KpiDailyRecord *records, time_t dayStart, bool replace)
{
   Timestamp timestamp = Timestamp::fromTime(dayStart);
   for(int i = 0; i < ENERGY_COMPONENT_COUNT; i++)
   {
      DCItem *dci = mirrors[i].get();
      if (dci == nullptr)
         continue;
      if (records[i].attributes.quality == SampleQuality::MISSING)
      {
         if (replace)
            dci->deleteEntry(timestamp);
      }
      else if (!dci->processNewValue(timestamp, records[i].value, records[i].attributes))
      {
         nxlog_debug_tag(DEBUG_TAG, 4, L"Sample of DCI [%u] for day %d was not accepted", dci->getId(), records[i].day);
      }
   }
}

/**
 * Add description of changed day to audit data: components that differ, with digest of the day
 */
static void AddAuditEntry(json_t *audit, int32_t day, const char *digest, json_t *components)
{
   json_t *entry = json_object();
   json_object_set_new(entry, "day", KpiDayToJson(day));
   json_object_set_new(entry, "digest", (digest != nullptr) ? json_string(digest) : json_null());
   json_object_set_new(entry, "components", components);
   json_array_append_new(audit, entry);
}

/**
 * Mode of day processing
 */
enum class DayMode
{
   CYCLE,      // compute unless provisional records are up to date; settle at settlement point; never touch settled days
   FILL,       // compute only if day has no records
   RECOMPUTE   // compute always, keep state of the day, keep stored records if method is found to be nondeterministic
};

/**
 * Result of day processing
 */
enum class DayResult
{
   FAILED,            // database failure
   PROVIDER_FAILED,   // provider could not compute the day
   SKIPPED,
   WRITTEN,
   NONDETERMINISTIC
};

/**
 * Result of the last recorded day of a facility, as stored or as just written. Component is in outage if it has no value
 * on that day.
 */
struct LastDayResult
{
   int32_t day = 0;   // 0 if facility has no records
   std::vector<KpiDailyRecord> records;
   std::vector<ComputationDiagnostic> diagnostics;
};

/**
 * Process one day of facility: assemble the input, digest it, compute if needed, write and settle.
 * Audit data (arrays of old and new values) is collected in recompute mode only. Written records and diagnostics
 * are returned in "written", which is left as is when nothing is written.
 */
static DayResult ProcessDay(const FacilityContext& context, const Facility& facility, const KpiDayPlan& plan, DayMode mode, json_t *auditOld, json_t *auditNew,
   LastDayResult *written)
{
   std::vector<KpiDailyRecord> stored;
   if (!ReadKpiDailyRecords(facility.getId(), plan.day, plan.day, &stored))
      return DayResult::FAILED;

   bool exists = !stored.empty();
   KpiDayState state = exists ? stored[0].state : KpiDayState::PROVISIONAL;
   if (exists && ((mode == DayMode::FILL) || ((mode == DayMode::CYCLE) && (state == KpiDayState::SETTLED))))
      return DayResult::SKIPPED;

   ComputationInput input;
   if (!AssembleInput(context, plan, facility.getId(), &input))
      return DayResult::FAILED;

   char digest[65];
   CalculateKpiInputDigest(input, context.rule.toString(), digest);

   bool upToDate = IsKpiDayUpToDate(stored, digest, context.methodId);
   if ((mode == DayMode::CYCLE) && upToDate)
   {
      nxlog_debug_tag(DEBUG_TAG, 6, L"Facility %s [%u], day %d: input is not changed", facility.getName(), facility.getId(), plan.day);
      if (plan.settle)
      {
         if (!SettleKpiDay(facility.getId(), plan.day))
            return DayResult::FAILED;
         nxlog_debug_tag(DEBUG_TAG, 5, L"Facility %s [%u], day %d: settled", facility.getName(), facility.getId(), plan.day);
      }
      return DayResult::SKIPPED;
   }

   // Day computed after its settlement point is settled at once; recomputed day keeps its state
   if (plan.settle && (!exists || (mode == DayMode::CYCLE)))
      state = KpiDayState::SETTLED;

   ComputationOutput output;
   if (!context.provider->compute(input, &output))
   {
      nxlog_debug_tag(DEBUG_TAG, 1, L"Facility %s [%u], day %d: provider %s %s could not compute the day", facility.getName(), facility.getId(),
         plan.day, context.provider->id(), context.provider->version());
      return DayResult::PROVIDER_FAILED;
   }

   KpiDailyRecord records[ENERGY_COMPONENT_COUNT];
   BuildRecords(context, facility, plan, input, &output, digest, state, time(nullptr), records);

   if (mode == DayMode::RECOMPUTE)
   {
      json_t *oldComponents = json_object();
      json_t *newComponents = json_object();
      const wchar_t *firstDifference = nullptr;
      for(int i = 0; i < ENERGY_COMPONENT_COUNT; i++)
      {
         const KpiDailyRecord *old = FindRecord(stored, records[i].component);
         if ((old != nullptr) && IsSameRecord(*old, records[i]))
            continue;
         char name[32];
         wchar_to_utf8(EnergyComponentName(records[i].component), -1, name, sizeof(name));
         json_object_set_new(oldComponents, name, KpiDailyRecordToAuditJson(old));
         json_object_set_new(newComponents, name, KpiDailyRecordToAuditJson(&records[i]));
         if (firstDifference == nullptr)
            firstDifference = EnergyComponentName(records[i].component);
      }

      if (exists && upToDate)
      {
         json_decref(oldComponents);
         json_decref(newComponents);
         if (firstDifference == nullptr)
            return DayResult::SKIPPED;

         // Same input and same method version gave another result: stored record is kept
         StringBuffer method(context.provider->id());
         method.append(L" ").append(context.provider->version());
         nxlog_debug_tag(DEBUG_TAG, 1, L"Facility %s [%u], day %d: method %s gave different result for component %s from the same input, stored records are kept",
            facility.getName(), facility.getId(), plan.day, method.cstr(), firstDifference);
         EventBuilder(EVENT_KPI_NONDETERMINISTIC_METHOD, facility.getId())
            .param(L"facility", facility.getName())
            .param(L"day", plan.day)
            .param(L"method", method.cstr())
            .param(L"component", firstDifference)
            .post();
         return DayResult::NONDETERMINISTIC;
      }

      AddAuditEntry(auditOld, plan.day, exists ? stored[0].inputDigest : nullptr, oldComponents);
      AddAuditEntry(auditNew, plan.day, digest, newComponents);
   }

   CheckSubsets(facility, plan, records);
   if (!WriteKpiDailyRecords(records, output.diagnostics))
      return DayResult::FAILED;
   WriteMirrorSamples(context.mirrors, records, plan.start, exists);

   nxlog_debug_tag(DEBUG_TAG, 5, L"Facility %s [%u], day %d: computed (%s, %d diagnostics)", facility.getName(), facility.getId(), plan.day,
      (state == KpiDayState::SETTLED) ? L"settled" : L"provisional", static_cast<int>(output.diagnostics.size()));

   written->day = plan.day;
   written->records.assign(records, records + ENERGY_COMPONENT_COUNT);
   written->diagnostics = std::move(output.diagnostics);
   return DayResult::WRITTEN;
}

/**
 * Maximum number of DCIs listed in details of metering outage event
 */
#define MAX_LISTED_ITEMS   5

/**
 * Read stored result of the last recorded day of given facility. Returns false on database failure.
 */
static bool ReadLastDayResult(uint32_t facilityId, LastDayResult *result)
{
   if (!ReadLastKpiDay(facilityId, &result->day))
      return false;
   if (result->day == 0)
   {
      result->records.clear();
      result->diagnostics.clear();
      return true;
   }
   return ReadKpiDailyRecords(facilityId, result->day, result->day, &result->records) &&
          ReadKpiDailyDiagnostics(facilityId, result->day, &result->diagnostics);
}

/**
 * Check if given component has no value although its slot is declared in the metering profile
 */
static bool IsInOutage(const LastDayResult& result, EnergyComponent component)
{
   const KpiDailyRecord *record = FindRecord(result.records, component);
   if ((record == nullptr) || (record->attributes.quality != SampleQuality::MISSING))
      return false;
   for(const ComputationDiagnostic& d : result.diagnostics)
      if ((d.component == static_cast<int16_t>(component)) && (d.code == ComputationDiagnosticCode::SLOT_ABSENT))
         return false;
   return true;
}

/**
 * List DCIs refused as input of given component with the first problem reported for each of them. Returns number of refused DCIs.
 */
static int ListRefusedItems(const FacilityContext& context, const LastDayResult& result, EnergyComponent component, StringBuffer *list)
{
   int count = 0;
   for(const ResolvedBinding& b : context.bindings)
   {
      if ((b.component != component) || (b.role != BindingRole::PRIMARY))
         continue;

      bool refused = false;
      ComputationDiagnosticCode cause = ComputationDiagnosticCode::UNCOVERED_TIME;
      for(const ComputationDiagnostic& d : result.diagnostics)
      {
         if (d.dciId != b.dciId)
            continue;
         if ((d.code == ComputationDiagnosticCode::INSUFFICIENT_COVERAGE) || (d.code == ComputationDiagnosticCode::TOO_FEW_SAMPLES))
            refused = true;
         if ((cause == ComputationDiagnosticCode::UNCOVERED_TIME) && (d.code != ComputationDiagnosticCode::INSUFFICIENT_COVERAGE) &&
             (d.code != ComputationDiagnosticCode::DUPLICATE_TIMESTAMP))
            cause = d.code;
      }
      if (!refused)
         continue;

      count++;
      if (count > MAX_LISTED_ITEMS)
         continue;

      if (count > 1)
         list->append(L"; ");
      shared_ptr<DCItem> dci = FindKpiBoundItem(b.ownerId, b.dciId);
      if (dci != nullptr)
         list->append(dci->getOwnerName()).append(L" / ").append(dci->getDescription().cstr()).append(L" ");
      list->append(L"[").append(b.dciId).append(L"]: ").append(ComputationDiagnosticCodeName(cause));
   }
   if (count > MAX_LISTED_ITEMS)
      list->append(L"; and ").append(count - MAX_LISTED_ITEMS).append(L" more");
   return count;
}

/**
 * Post event about component that has no value on the last recorded day
 */
static void PostComponentMissingEvent(const FacilityContext& context, const Facility& facility, const LastDayResult& result, EnergyComponent component)
{
   // Notices about proxies do not explain missing value
   const ComputationDiagnostic *diagnostic = nullptr;
   for(const ComputationDiagnostic& d : result.diagnostics)
   {
      if ((d.component == static_cast<int16_t>(component)) && (d.code != ComputationDiagnosticCode::PROXY_USED) &&
          (d.code != ComputationDiagnosticCode::PROXY_IGNORED_STATE))
      {
         diagnostic = &d;
         break;
      }
   }

   StringBuffer details;
   int itemCount = ListRefusedItems(context, result, component, &details);
   if (diagnostic != nullptr)
   {
      StringBuffer text;
      switch(diagnostic->code)
      {
         case ComputationDiagnosticCode::BINDING_COUNT_MISMATCH:
            text.append(L"number of bound meters differs from the metering profile");
            if (!std::isnan(diagnostic->detail))
               text.append(L" (").append(static_cast<int32_t>(diagnostic->detail)).append(L" bound)");
            break;
         case ComputationDiagnosticCode::CONTEXT_INPUT_MISSING:
            text.append(L"computation provider has no usable data from slot ").append(diagnostic->inputName);
            break;
         case ComputationDiagnosticCode::DEDUCTION_WITHOUT_MEASUREMENT:
            text.append(L"deduction is declared for a slot without meters");
            break;
         case ComputationDiagnosticCode::INPUT_REFUSED:
            text.append(L"meter data is not usable");
            break;
         case ComputationDiagnosticCode::MODEL_PARAMETER_MISSING:
            text.append(L"model parameter ").append(diagnostic->inputName).append(L" is not declared for the day");
            break;
         case ComputationDiagnosticCode::NEGATIVE_RESULT:
            text.append(L"declared deductions exceed measured value");
            break;
         case ComputationDiagnosticCode::NO_VALID_PROXY:
            text.append(L"no proxy declaration is in force");
            break;
         case ComputationDiagnosticCode::PROFILE_INVALID:
            text.append(L"metering profile record is not valid");
            break;
         case ComputationDiagnosticCode::SLOT_LEVEL_AMBIGUOUS:
            text.append(L"meters are bound at several levels and summing level is not declared");
            break;
         case ComputationDiagnosticCode::SUBSET_UNRESOLVED:
            text.append(L"subset component has no value");
            if (!std::isnan(diagnostic->detail))
               text.append(L" (").append(EnergyComponentName(static_cast<EnergyComponent>(static_cast<int16_t>(diagnostic->detail)))).append(L")");
            break;
         default:
            text.append(ComputationDiagnosticCodeName(diagnostic->code));
            break;
      }
      if (!details.isEmpty())
         text.append(L": ").append(details);
      details = text;
   }
   else if (details.isEmpty())
   {
      details = L"computation provider returned no usable value";
   }

   EventBuilder(EVENT_KPI_COMPONENT_MISSING, facility.getId())
      .param(L"facility", facility.getName())
      .param(L"day", result.day)
      .param(L"component", EnergyComponentName(component))
      .param(L"reason", (diagnostic != nullptr) ? ComputationDiagnosticCodeName(diagnostic->code) : L"UNSPECIFIED")
      .param(L"dciCount", itemCount)
      .param(L"details", details)
      .post();
}

/**
 * Post event about component that is not missing anymore on the last recorded day
 */
static void PostComponentRestoredEvent(const Facility& facility, int32_t outageDay, int32_t day, EnergyComponent component)
{
   // Last recorded day can get a value from late data, then only days before it are lost
   if (outageDay >= day)
      outageDay = AddDaysToKpiDay(day, -1);

   wchar_t lostDays[16] = L"", firstLostDay[16] = L"", lastLostDay[16] = L"";
   int32_t first, last, count;
   if (ReadKpiLostDays(facility.getId(), component, outageDay, day, &first, &last, &count))
   {
      IntegerToString(count, lostDays);
      if (count > 0)
      {
         IntegerToString(first, firstLostDay);
         IntegerToString(last, lastLostDay);
      }
   }

   EventBuilder(EVENT_KPI_COMPONENT_RESTORED, facility.getId())
      .param(L"facility", facility.getName())
      .param(L"day", day)
      .param(L"component", EnergyComponentName(component))
      .param(L"lostDays", lostDays)
      .param(L"firstLostDay", firstLostDay)
      .param(L"lastLostDay", lastLostDay)
      .post();
}

/**
 * Compare result just written for the last recorded day with given previous one, post events for components that lost their
 * value or got it back, and replace previous result with the new one. Written result is passed by the caller and is not
 * read back from the database.
 */
static void CheckOutages(const FacilityContext& context, const Facility& facility, LastDayResult *previous, LastDayResult&& current)
{
   for(int i = 0; i < ENERGY_COMPONENT_COUNT; i++)
   {
      EnergyComponent component = static_cast<EnergyComponent>(i);
      bool missing = IsInOutage(current, component);
      if (missing == IsInOutage(*previous, component))
         continue;

      nxlog_debug_tag(DEBUG_TAG, 4, L"Facility %s [%u], day %d: component %s is %s", facility.getName(), facility.getId(), current.day,
         EnergyComponentName(component), missing ? L"missing" : L"not missing anymore");
      if (missing)
         PostComponentMissingEvent(context, facility, current, component);
      else
         PostComponentRestoredEvent(facility, previous->day, current.day, component);
   }
   *previous = std::move(current);
}

/**
 * Process one facility within engine cycle. Does nothing if daily records of the facility are being computed on request.
 */
static void ProcessFacility(const Facility& facility, time_t now)
{
   KpiComputationLock computationLock(facility, 0);
   if (!computationLock.isAcquired())
   {
      nxlog_debug_tag(DEBUG_TAG, 4, L"Facility %s [%u] skipped: computation is already running", facility.getName(), facility.getId());
      return;
   }

   FacilityContext context;
   if (PrepareContext(facility, now, true, &context) != KpiSkipReason::NONE)
      return;

   LastDayResult lastDayResult, written;
   std::vector<std::pair<int32_t, KpiDayState>> existingDays;
   if (!ReadKpiDayStates(facility.getId(), &existingDays) || !ReadLastDayResult(facility.getId(), &lastDayResult))
   {
      nxlog_debug_tag(DEBUG_TAG, 3, L"Facility %s [%u] skipped: cannot read daily records", facility.getName(), facility.getId());
      return;
   }

   std::vector<KpiDayPlan> plan;
   PlanKpiEngineDays(context.rule, now, context.marginSeconds, facility.getSettlementLag(), context.clipDay, existingDays, &plan);

   int computed = 0;
   for(const KpiDayPlan& p : plan)
   {
      if (IsShutdownInProgress())
         break;
      DayResult result = ProcessDay(context, facility, p, DayMode::CYCLE, nullptr, nullptr, &written);
      if ((result == DayResult::FAILED) || (result == DayResult::PROVIDER_FAILED))
      {
         // Days are computed oldest first, the rest is left for the next cycle
         nxlog_debug_tag(DEBUG_TAG, 3, L"Facility %s [%u]: processing of day %d failed", facility.getName(), facility.getId(), p.day);
         break;
      }
      if (result == DayResult::WRITTEN)
      {
         computed++;
         if (p.day >= lastDayResult.day)
            CheckOutages(context, facility, &lastDayResult, std::move(written));
      }
   }
   nxlog_debug_tag(DEBUG_TAG, 5, L"Facility %s [%u]: %d of %d candidate days computed", facility.getName(), facility.getId(), computed, static_cast<int>(plan.size()));
}

/**
 * Run one engine cycle at given moment: for every facility with selected computation provider compute completed
 * facility-local days that are not settled yet and settle days that reached their settlement point.
 * Facilities are processed one by one. Does nothing if another cycle is running.
 */
void RunKpiEngineCycle(time_t now)
{
   if (!s_cycleLock.tryLock())
   {
      nxlog_debug_tag(DEBUG_TAG, 4, L"Engine cycle skipped: another cycle is running");
      return;
   }

   int64_t startTime = GetMonotonicClockTime();
   unique_ptr<SharedObjectArray<NetObj>> facilities = g_idxObjectById.getObjects(OBJECT_FACILITY);
   for(int i = 0; (i < facilities->size()) && !IsShutdownInProgress(); i++)
      ProcessFacility(static_cast<const Facility&>(*facilities->get(i)), now);
   nxlog_debug_tag(DEBUG_TAG, 4, L"Engine cycle completed in %d ms (%d facilities)", static_cast<int>(GetMonotonicClockTime() - startTime), facilities->size());

   s_cycleLock.unlock();
}

/**
 * Scheduled task handler: engine cycle
 */
void KpiEngineCycleTask(const shared_ptr<ScheduledTaskParameters>& parameters)
{
   RunKpiEngineCycle(time(nullptr));
}

/**
 * Process computable days of given range in given mode. Days before clip day and days that are not computable yet
 * are left out. Processing stops at the first day that fails and on server shutdown. Returns RCC (RCC_INTERNAL_ERROR if
 * the provider could not compute a day, RCC_OPERATION_IN_PROGRESS if another computation for the facility is running,
 * RCC_OPERATION_CANCELLED on server shutdown); number of days with written records is returned in writtenDays.
 * Metering outages are checked once for the whole range, so computation of history does not report outages that are over;
 * they are not checked if the last recorded day is not written.
 */
static uint32_t ProcessDayRange(const Facility& facility, int32_t dayFrom, int32_t dayTo, DayMode mode, json_t *auditOld, json_t *auditNew, int32_t *writtenDays)
{
   *writtenDays = 0;
   if ((AddDaysToKpiDay(dayFrom, 0) == 0) || (AddDaysToKpiDay(dayTo, 0) == 0) || (dayTo < dayFrom))
      return RCC_INVALID_ARGUMENT;

   KpiComputationLock computationLock(facility, KPI_COMPUTATION_LOCK_TIMEOUT);
   if (!computationLock.isAcquired())
      return RCC_OPERATION_IN_PROGRESS;

   time_t now = time(nullptr);
   FacilityContext context;
   KpiSkipReason reason = PrepareContext(facility, now, false, &context);
   if (reason != KpiSkipReason::NONE)
      return (reason == KpiSkipReason::DATABASE_FAILURE) ? RCC_DB_FAILURE : RCC_INCOMPATIBLE_OPERATION;

   int32_t firstDay = std::max(dayFrom, context.clipDay);
   int32_t lastDay = std::min(dayTo, GetLastComputableKpiDay(context.rule, now, context.marginSeconds));
   if (AddDaysToKpiDay(firstDay, KPI_MAX_DAYS_PER_REQUEST) <= lastDay)
      return RCC_INVALID_ARGUMENT;

   // Days are written oldest first, so the last written one is the latest
   LastDayResult lastDayResult, lastWritten;
   if (!ReadLastDayResult(facility.getId(), &lastDayResult))
      return RCC_DB_FAILURE;

   uint32_t rcc = RCC_SUCCESS;
   for(int32_t day = firstDay; day <= lastDay; day = AddDaysToKpiDay(day, 1))
   {
      if (IsShutdownInProgress())
      {
         nxlog_debug_tag(DEBUG_TAG, 4, L"Facility %s [%u]: processing of days %d..%d interrupted at day %d by server shutdown",
            facility.getName(), facility.getId(), dayFrom, dayTo, day);
         rcc = RCC_OPERATION_CANCELLED;
         break;
      }

      KpiDayPlan plan;
      GetKpiDayPlan(context.rule, day, now, facility.getSettlementLag(), &plan);
      DayResult result = ProcessDay(context, facility, plan, mode, auditOld, auditNew, &lastWritten);
      if ((result == DayResult::FAILED) || (result == DayResult::PROVIDER_FAILED))
      {
         rcc = (result == DayResult::FAILED) ? RCC_DB_FAILURE : RCC_INTERNAL_ERROR;
         break;
      }
      if (result == DayResult::WRITTEN)
         (*writtenDays)++;
   }

   if ((*writtenDays > 0) && (lastWritten.day >= lastDayResult.day))
      CheckOutages(context, facility, &lastDayResult, std::move(lastWritten));
   return rcc;
}

/**
 * Compute days of given range (facility-local days as YYYYMMDD, inclusive) that have no records. Existing records
 * are never touched. Days before clip day of the facility and days that are not computable yet are left out.
 * Returns RCC (RCC_INTERNAL_ERROR if the provider could not compute a day, days before it are computed); number of
 * computed days is returned in computedDays.
 */
uint32_t ComputeKpiDays(const Facility& facility, int32_t dayFrom, int32_t dayTo, int32_t *computedDays)
{
   uint32_t rcc = ProcessDayRange(facility, dayFrom, dayTo, DayMode::FILL, nullptr, nullptr, computedDays);
   if (rcc == RCC_SUCCESS)
      nxlog_debug_tag(DEBUG_TAG, 4, L"Facility %s [%u]: %d days computed on request for days %d..%d", facility.getName(), facility.getId(), *computedDays, dayFrom, dayTo);
   return rcc;
}

/**
 * Recompute every computable day of given range (facility-local days as YYYYMMDD, inclusive), provisional and settled.
 * Days keep their state. If recomputation from the same input by the same method version gives another result,
 * stored records of that day are kept and SYS_KPI_NONDETERMINISTIC_METHOD is posted. Reason is mandatory.
 * Session can be null for requests made by the system or from the local server console. Returns RCC (RCC_INTERNAL_ERROR if
 * the provider could not compute a day, days before it are recomputed).
 */
uint32_t RecomputeKpiDays(const Facility& facility, int dayFrom, int dayTo, const wchar_t *reason, const GenericClientSession *session)
{
   StringBuffer trimmedReason(reason);
   trimmedReason.trim();
   if (trimmedReason.isEmpty())
      return RCC_INVALID_ARGUMENT;

   json_t *auditOld = json_array();
   json_t *auditNew = json_array();
   int32_t changedDays;
   uint32_t rcc = ProcessDayRange(facility, dayFrom, dayTo, DayMode::RECOMPUTE, auditOld, auditNew, &changedDays);
   if ((rcc == RCC_SUCCESS) || (changedDays > 0))
   {
      nxlog_debug_tag(DEBUG_TAG, 4, L"Facility %s [%u]: days %d..%d recomputed, records of %d days changed (reason: %s)",
         facility.getName(), facility.getId(), dayFrom, dayTo, changedDays, trimmedReason.cstr());
      WriteAuditLogWithJsonValues(AUDIT_OBJECTS, rcc == RCC_SUCCESS, (session != nullptr) ? session->getUserId() : 0,
         (session != nullptr) ? session->getWorkstation() : nullptr, (session != nullptr) ? session->getId() : 0, facility.getId(), auditOld, auditNew,
         L"Daily KPI records of facility %s recomputed for days %d..%d, records of %d days changed (reason: %s)",
         facility.getName(), dayFrom, dayTo, changedDays, trimmedReason.cstr());
   }
   json_decref(auditOld);
   json_decref(auditNew);
   return rcc;
}

/**
 * Rebuild mirrored DCIs of given facility from daily records. Returns RCC (RCC_OPERATION_IN_PROGRESS if computation for
 * the facility is running).
 */
uint32_t ResyncKpiDcis(const Facility& facility)
{
   KpiComputationLock computationLock(facility, KPI_COMPUTATION_LOCK_TIMEOUT);
   if (!computationLock.isAcquired())
      return RCC_OPERATION_IN_PROGRESS;

   time_t now = time(nullptr);
   FacilityContext context;
   KpiSkipReason reason = PrepareContext(facility, now, false, &context);
   if (reason != KpiSkipReason::NONE)
      return (reason == KpiSkipReason::DATABASE_FAILURE) ? RCC_DB_FAILURE : RCC_INCOMPATIBLE_OPERATION;

   std::vector<KpiDailyRecord> stored;
   if (!ReadKpiDailyRecords(facility.getId(), 0, 99991231, &stored))
      return RCC_DB_FAILURE;

   for(int i = 0; i < ENERGY_COMPONENT_COUNT; i++)
      if ((context.mirrors[i] != nullptr) && !context.mirrors[i]->deleteAllData())
         return RCC_DB_FAILURE;

   // Records are ordered by day and component
   int days = 0;
   size_t start = 0;
   while(start < stored.size())
   {
      size_t end = start;
      KpiDailyRecord records[ENERGY_COMPONENT_COUNT];
      for(int i = 0; i < ENERGY_COMPONENT_COUNT; i++)
      {
         records[i].day = stored[start].day;
         records[i].attributes.quality = SampleQuality::MISSING;
      }
      while((end < stored.size()) && (stored[end].day == stored[start].day))
      {
         int index = static_cast<int>(stored[end].component);
         if ((index >= 0) && (index < ENERGY_COMPONENT_COUNT))
            records[index] = stored[end];
         end++;
      }

      if (AddDaysToKpiDay(stored[start].day, 0) != 0)
      {
         KpiDayPlan plan;
         GetKpiDayPlan(context.rule, stored[start].day, now, 0, &plan);
         WriteMirrorSamples(context.mirrors, records, plan.start, false);
         days++;
      }
      start = end;
   }

   nxlog_debug_tag(DEBUG_TAG, 4, L"Facility %s [%u]: mirrored DCIs rebuilt from records of %d days", facility.getName(), facility.getId(), days);
   return RCC_SUCCESS;
}

/**
 * Get state of the engine for given facility. Returns false on database failure.
 */
bool GetKpiEngineStatus(const Facility& facility, KpiEngineStatus *status)
{
   memset(status, 0, sizeof(KpiEngineStatus));

   shared_ptr<ComputationProvider> provider;
   TimeZoneRule rule;
   status->skipReason = CheckFacility(facility, time(nullptr), false, &provider, &status->methodId, &rule, &status->clipDay);
   if (status->skipReason == KpiSkipReason::DATABASE_FAILURE)
      return false;
   status->enabled = (status->skipReason != KpiSkipReason::ENGINE_DISABLED);
   wcslcpy(status->providerId, facility.getProviderId().cstr(), 64);
   if (provider != nullptr)
      wcslcpy(status->methodVersion, provider->version(), 32);

   std::vector<std::pair<int32_t, KpiDayState>> days;
   if (!ReadKpiDayStates(facility.getId(), &days))
      return false;
   for(const std::pair<int32_t, KpiDayState>& d : days)
   {
      status->lastComputedDay = d.first;
      if (d.second == KpiDayState::SETTLED)
         status->lastSettledDay = d.first;
      else
         status->provisionalDays++;
   }
   return true;
}
