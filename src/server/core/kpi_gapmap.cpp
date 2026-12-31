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
** File: kpi_gapmap.cpp
**
**/

#include "nxcore.h"
#include <cmath>

#define DEBUG_TAG L"kpi.gapmap"

/**
 * Longest window (in facility-local days) for which proxy declarations and energy shares are evaluated
 */
#define MAX_WINDOW_DAYS 3700

static const char *s_qualityNames[] = { "MEASURED", "PROXY", "ESTIMATED", "INTERPOLATED", "MISSING" };

/**
 * Find DCI of given binding
 */
shared_ptr<DCItem> FindKpiBoundItem(uint32_t ownerId, uint32_t dciId)
{
   shared_ptr<NetObj> owner = FindObjectById(ownerId);
   if ((owner == nullptr) || !owner->isDataCollectionTarget())
      return shared_ptr<DCItem>();
   shared_ptr<DCObject> dci = static_cast<DataCollectionOwner&>(*owner).getDCObjectById(dciId, 0);
   if ((dci == nullptr) || (dci->getType() != DCO_TYPE_ITEM))
      return shared_ptr<DCItem>();
   return static_pointer_cast<DCItem>(dci);
}

/**
 * Count stored samples of DCI within [from, to) (timestamps in milliseconds)
 */
static bool CountSamples(DB_HANDLE hdb, const DCItem& dci, int64_t from, int64_t to, int64_t *count)
{
   wchar_t query[256];
   if (g_flags & AF_SINGLE_TABLE_PERF_DATA)
   {
      if (g_dbSyntax == DB_SYNTAX_TSDB)
         nx_swprintf(query, 256, L"SELECT count(*) FROM %s WHERE item_id=? AND idata_timestamp>=ms_to_timestamptz(?) AND idata_timestamp<ms_to_timestamptz(?)",
            dci.getCollectedDataTable().cstr());
      else
         wcscpy(query, L"SELECT count(*) FROM idata WHERE item_id=? AND idata_timestamp>=? AND idata_timestamp<?");
   }
   else
   {
      nx_swprintf(query, 256, L"SELECT count(*) FROM idata_%u WHERE item_id=? AND idata_timestamp>=? AND idata_timestamp<?", dci.getOwnerId());
   }

   DB_STATEMENT hStmt = DBPrepare(hdb, query);
   if (hStmt == nullptr)
      return false;

   DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, dci.getId());
   DBBind(hStmt, 2, DB_SQLTYPE_BIGINT, from);
   DBBind(hStmt, 3, DB_SQLTYPE_BIGINT, to);
   DB_RESULT hResult = DBSelectPrepared(hStmt);
   bool success = (hResult != nullptr);
   if (success)
   {
      *count = (DBGetNumRows(hResult) > 0) ? DBGetFieldInt64(hResult, 0, 0) : 0;
      DBFreeResult(hResult);
   }
   DBFreeStatement(hStmt);
   return success;
}

/**
 * Count stored sample attribute records of DCI within [from, to) (timestamps in milliseconds) by quality
 */
static bool CountSampleAttributes(DB_HANDLE hdb, uint32_t dciId, int64_t from, int64_t to, int64_t *counts)
{
   DB_STATEMENT hStmt = DBPrepare(hdb,
      L"SELECT quality,count(*) FROM dci_sample_attributes WHERE item_id=? AND sample_timestamp>=? AND sample_timestamp<? GROUP BY quality");
   if (hStmt == nullptr)
      return false;

   DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, dciId);
   DBBind(hStmt, 2, DB_SQLTYPE_BIGINT, from);
   DBBind(hStmt, 3, DB_SQLTYPE_BIGINT, to);
   DB_RESULT hResult = DBSelectPrepared(hStmt);
   bool success = (hResult != nullptr);
   if (success)
   {
      int rows = DBGetNumRows(hResult);
      for(int i = 0; i < rows; i++)
      {
         int32_t quality = DBGetFieldLong(hResult, i, 0);
         if ((quality >= 0) && (quality <= static_cast<int32_t>(SampleQuality::MISSING)))
            counts[quality] = DBGetFieldInt64(hResult, i, 1);
      }
      DBFreeResult(hResult);
   }
   DBFreeStatement(hStmt);
   return success;
}

/**
 * Create JSON description of sample presence of bound series over [from, to) (UNIX time). Expected count comes from
 * nominal collection interval and is null for series without one (event-driven or with advanced polling schedule); observed count is the number of stored values and
 * is null if it cannot be read. Samples without stored attributes are measured ones; samples with quality MISSING
 * are stored without value and are not part of the observed count.
 */
static json_t *SamplePresenceToJson(DB_HANDLE hdb, const ResolvedBinding& binding, const DCItem *dci, time_t from, time_t to)
{
   json_t *json = json_object();
   json_object_set_new(json, "expected", (binding.nominalInterval > 0) ? json_integer(static_cast<int64_t>(to - from) / binding.nominalInterval) : json_null());

   int64_t observed = 0;
   int64_t counts[5] = { 0, 0, 0, 0, 0 };
   if ((dci != nullptr) &&
       CountSamples(hdb, *dci, static_cast<int64_t>(from) * 1000, static_cast<int64_t>(to) * 1000, &observed) &&
       CountSampleAttributes(hdb, binding.dciId, static_cast<int64_t>(from) * 1000, static_cast<int64_t>(to) * 1000, counts))
   {
      json_object_set_new(json, "observed", json_integer(observed));

      counts[0] = std::max(observed - counts[1] - counts[2] - counts[3], static_cast<int64_t>(0));
      json_t *quality = json_object();
      for(int i = 0; i < 5; i++)
         json_object_set_new(quality, s_qualityNames[i], json_integer(counts[i]));
      json_object_set_new(json, "quality", quality);
   }
   else
   {
      nxlog_debug_tag(DEBUG_TAG, 4, L"Cannot read sample counts of DCI [%u]", binding.dciId);
      json_object_set_new(json, "observed", json_null());
      json_object_set_new(json, "quality", json_null());
   }
   return json;
}

/**
 * Check if latest value of power series exceeds rated power of the power domain it is bound to by more than 20%
 */
static bool IsRatedPowerExceeded(const SlotDefinition& slot, const ResolvedBinding& binding, DCItem *dci)
{
   if ((binding.ratedPower <= 0) || (binding.kind != SeriesKind::RATE) || ((slot.kind != QuantityKind::ENERGY) && (slot.kind != QuantityKind::POWER)))
      return false;

   String value = dci->getLastValue();
   if (value.isEmpty())
      return false;

   wchar_t *eptr;
   double power = wcstod(value.cstr(), &eptr);   // in unit of the series
   if (*eptr != 0)
      return false;
   return power * binding.unitFactor * 1000 > static_cast<double>(binding.ratedPower) * 1.2;
}

/**
 * Estimate quantity (in canonical unit of the slot) delivered by bound series over [from, to) (UNIX time) from stored
 * samples: positive increments of a counter, sum of interval values, or time integral of a rate between first and
 * last sample. Returns false if samples cannot be read.
 */
static bool EstimateQuantity(const ResolvedBinding& binding, const DCItem& dci, time_t from, time_t to, double *quantity)
{
   std::vector<AttributedSample> samples;
   if (!ReadAttributedSamples(dci, Timestamp::fromMilliseconds(static_cast<int64_t>(from) * 1000), Timestamp::fromMilliseconds(static_cast<int64_t>(to) * 1000 - 1), samples))
      return false;

   // Samples are ordered newest first
   double total = 0;
   const AttributedSample *newer = nullptr;
   for(const AttributedSample& s : samples)
   {
      if (std::isnan(s.value))
         continue;
      if (binding.kind == SeriesKind::INTERVAL)
      {
         total += s.value;
      }
      else if (newer != nullptr)
      {
         if (binding.kind == SeriesKind::COUNTER)
         {
            if (newer->value > s.value)
               total += newer->value - s.value;
         }
         else
         {
            total += (newer->value + s.value) / 2 * static_cast<double>(newer->timestamp.asMilliseconds() - s.timestamp.asMilliseconds()) / 3600000.0;
         }
      }
      newer = &s;
   }
   *quantity = total * binding.unitFactor;
   return true;
}

/**
 * Proxy declaration in force within the window
 */
struct WindowProxy
{
   const ProxyDeclarationRecord *record;
   int daysInForce;
};

/**
 * Create JSON description of achieved IT energy measurement basis over the window. Energy metered by primary bindings
 * keeps the basis of the summing level, energy added by proxies has basis 0, deductions reduce the metered energy.
 * Energy is estimated from stored samples and is not the value a computation provider would record for the same days.
 * Returns null when IT energy slot is not metered or proxied, or when energy cannot be estimated.
 */
static json_t *AchievedEitBasisToJson(const BindingSet& bindings, const std::vector<WindowProxy>& proxies, time_t from, time_t to)
{
   const MeteringProfileEntry *entry = nullptr;
   for(const MeteringProfileEntry& e : bindings.profile)
      if (e.component == EnergyComponent::EIT)
         entry = &e;
   if ((entry == nullptr) || ((entry->state != SlotState::METERED) && (entry->state != SlotState::PROXIED)))
      return json_null();

   double metered = 0, added = 0, deducted = 0;
   for(const WindowProxy& p : proxies)
   {
      const SlotDefinition *slot = FindSlotDefinition(p.record->slotTag);
      if ((slot == nullptr) || (slot->component != static_cast<int16_t>(EnergyComponent::EIT)))
         continue;
      if (p.record->kind == ProxyKind::ADD)
         added += p.record->dailyQuantity * p.daysInForce;
      else
         deducted += p.record->dailyQuantity * p.daysInForce;
   }

   if (entry->state == SlotState::METERED)
   {
      for(const ResolvedBinding& b : bindings.bindings)
      {
         if ((b.component != EnergyComponent::EIT) || (b.role != BindingRole::PRIMARY))
            continue;
         shared_ptr<DCItem> dci = FindKpiBoundItem(b.ownerId, b.dciId);
         double quantity;
         if ((dci == nullptr) || !EstimateQuantity(b, *dci, from, to, &quantity))
         {
            nxlog_debug_tag(DEBUG_TAG, 4, L"Cannot read samples of DCI [%u]", b.dciId);
            return json_null();
         }
         metered += quantity;
      }
   }
   else
   {
      deducted = 0;   // deductions apply to metered energy only
   }

   int basis = ((entry->state == SlotState::METERED) && (entry->measurementBasis >= 0) && (entry->measurementBasis <= 3)) ? entry->measurementBasis : 0;
   double energy = metered - deducted + added;
   double share[4] = { 0, 0, 0, 0 };
   if (energy > 0)
   {
      share[basis] += (metered - deducted) / energy;
      share[0] += added / energy;
   }

   json_t *json = json_object();
   json_object_set_new(json, "lowest", (energy > 0) ? json_integer((added > 0) ? 0 : basis) : json_null());   // no basis is achieved without energy
   json_object_set_new(json, "estimatedEnergy", json_real(energy));
   json_t *shares = json_array();
   for(int i = 0; i < 4; i++)
      json_array_append_new(shares, json_real(share[i]));
   json_object_set_new(json, "share", shares);
   return json;
}

/**
 * Describe daily records of the window (records of these days, ordered by day): state, quality of each component and
 * stored diagnostics for each day. Returns nullptr on database failure.
 */
static json_t *DaysToJson(uint32_t facilityId, const std::vector<int32_t>& days, const std::vector<KpiDailyRecord>& records)
{
   std::vector<std::pair<int32_t, ComputationDiagnostic>> diagnostics;
   if (!ReadKpiDailyDiagnostics(facilityId, days.front(), days.back(), &diagnostics))
      return nullptr;

   json_t *array = json_array();
   size_t index = 0, diagnosticIndex = 0;
   for(int32_t day : days)
   {
      json_t *json = json_object();
      json_object_set_new(json, "day", KpiDayToJson(day));

      while((index < records.size()) && (records[index].day < day))
         index++;
      if ((index < records.size()) && (records[index].day == day))
      {
         json_object_set_new(json, "state", json_string((records[index].state == KpiDayState::SETTLED) ? "SETTLED" : "PROVISIONAL"));
         json_t *components = json_object();
         for(; (index < records.size()) && (records[index].day == day); index++)
         {
            char name[32];
            wchar_to_utf8(EnergyComponentName(records[index].component), -1, name, sizeof(name));
            json_object_set_new(components, name, json_string_w(SampleQualityName(records[index].attributes.quality)));
         }
         json_object_set_new(json, "components", components);

         while((diagnosticIndex < diagnostics.size()) && (diagnostics[diagnosticIndex].first < day))
            diagnosticIndex++;
         json_t *list = json_array();
         for(; (diagnosticIndex < diagnostics.size()) && (diagnostics[diagnosticIndex].first == day); diagnosticIndex++)
            json_array_append_new(list, ComputationDiagnosticToJson(diagnostics[diagnosticIndex].second));
         json_object_set_new(json, "diagnostics", list);
      }
      else
      {
         json_object_set_new(json, "state", json_null());
      }
      json_array_append_new(array, json);
   }
   return array;
}

/**
 * Check if slot has a source of data: it is metered and has primary bindings, is proxied and has a proxy declaration
 * in force within the window, or is declared not applicable.
 */
static bool IsSlotSatisfied(const wchar_t *slotTag, const BindingSet& bindings, const std::vector<WindowProxy>& proxies)
{
   SlotState state = SlotState::ABSENT;
   for(const MeteringProfileEntry& e : bindings.profile)
      if (!wcscmp(e.slotTag, slotTag))
         state = e.state;

   if (state == SlotState::METERED)
   {
      for(const ResolvedBinding& b : bindings.bindings)
         if (!wcscmp(b.slotTag, slotTag) && (b.role == BindingRole::PRIMARY))
            return true;
      return false;
   }

   if (state == SlotState::PROXIED)
   {
      for(const WindowProxy& proxy : proxies)
         if (!wcscmp(proxy.record->slotTag, slotTag))
            return true;
      return false;
   }

   return state == SlotState::NOT_APPLICABLE;
}

/**
 * Describe reportable data points of default definition set for the last day of the window: source that would
 * satisfy each of them and whether it does. Data point provided by a slot is satisfied when the slot, and the slot
 * deducted from it if there is one, has a source of data (see IsSlotSatisfied). Data point provided by energy
 * attribute ledger is satisfied when an entry that qualifies for its quantity (for _NC data point, also meets the
 * stricter requirements) contributes volume to the window (entry withdrawn by superseding it with quantity 0 does not).
 */
static json_t *DataPointsToJson(const RegulatoryDefinitionSet *set, const BindingSet& bindings, const std::vector<WindowProxy>& proxies,
      const std::vector<LedgerContribution>& ledger)
{

   json_t *json = json_object();
   json_object_set_new(json, "setId", json_string_w(set->id()));
   json_object_set_new(json, "setVersion", json_string_w(set->version()));

   json_t *array = json_array();
   int count;
   const DataPoint *dataPoints = set->dataPoints(&count);
   for(int i = 0; i < count; i++)
   {
      const DataPoint& p = dataPoints[i];
      bool satisfied = false;
      if (p.slotTag != nullptr)
      {
         satisfied = IsSlotSatisfied(p.slotTag, bindings, proxies) &&
            ((p.deductedSlotTag == nullptr) || IsSlotSatisfied(p.deductedSlotTag, bindings, proxies));
      }
      else
      {
         for(const LedgerContribution& c : ledger)
            if ((c.qualification.quantity == p.ledgerQuantity) && (c.qualification.nc || !p.nc) && (c.windowVolume > 0))
               satisfied = true;
      }

      json_t *entry = json_object();
      json_object_set_new(entry, "id", json_string_w(p.id));
      json_object_set_new(entry, "slot", (p.slotTag != nullptr) ? json_string_w(p.slotTag) : json_null());
      json_object_set_new(entry, "deductedSlot", (p.deductedSlotTag != nullptr) ? json_string_w(p.deductedSlotTag) : json_null());
      json_object_set_new(entry, "ledger", (p.ledgerKind != nullptr) ? json_string_w(p.ledgerKind) : json_null());
      json_object_set_new(entry, "satisfied", json_boolean(satisfied));
      json_array_append_new(array, entry);
   }
   json_object_set_new(json, "dataPoints", array);
   return json;
}

/**
 * Describe model parameters declared by given computation provider: sets of values in force on given facility-local day and
 * whether at least one of them has the parameter. Returns nullptr on database failure.
 */
static json_t *ModelParametersToJson(const Facility& facility, const ComputationProvider& provider, int32_t day, uint32_t userId)
{
   std::vector<ModelParameterSetRecord> sets;
   if (!GetModelParameterInputs(facility, provider, &sets))
      return nullptr;

   std::vector<const ModelParameterSetRecord*> setsInForce = GetModelParameterSetsInForce(sets, provider.id(), day);
   json_t *array = json_array();
   for(const ModelParameterDefinition& p : provider.modelParameters())
   {
      json_t *values = json_array();
      for(const ModelParameterSetRecord *r : setsInForce)
      {
         for(const ModelParameterValue& v : r->values)
         {
            if (wcscmp(v.name, p.name))
               continue;
            json_t *json = json_object();
            json_object_set_new(json, "setId", json_integer(r->id));
            json_object_set_new(json, "objectId", (r->objectId != 0) ? json_integer(r->objectId) : json_null());
            bool accessible = (r->objectId != 0) && IsKpiObjectAccessible(r->objectId, userId);
            json_object_set_new(json, "objectName", accessible ? json_string_w(GetObjectName(r->objectId, L"")) : json_null());
            json_object_set_new(json, "effectiveFrom", KpiDayToJson(r->effectiveFrom));
            json_object_set_new(json, "value", json_real(v.value));
            json_array_append_new(values, json);
         }
      }

      json_t *json = json_object();
      json_object_set_new(json, "name", json_string_w(p.name));
      json_object_set_new(json, "unit", (*p.unit != 0) ? json_string_w(p.unit) : json_null());
      json_object_set_new(json, "description", json_string_w(p.description));
      json_object_set_new(json, "scope", json_string((p.scope == ModelParameterScope::POWER_DOMAIN) ? "POWER_DOMAIN" : "FACILITY"));
      json_object_set_new(json, "missing", json_boolean(json_array_size(values) == 0));
      json_object_set_new(json, "values", values);
      json_array_append_new(array, json);
   }
   return array;
}

/**
 * Build gap map of facility for the window [from, to) (UNIX time; end of window in the future is cut at current
 * time): state of the engine and daily records of each day with their diagnostics; reportable data points of the
 * definition set; for each first-class slot the stored profile record, the effective profile entry, summing level,
 * valid bindings with sample presence, rejected bindings with reasons, and proxy declarations in force; context
 * slots and model parameters declared by computation provider of the facility; achieved IT energy measurement
 * basis; energy attribute ledger entries covering days of the window in operation with their qualification; state
 * of annual snapshot of each reporting year the window touches; facility declarations missing on the last day of
 * the window. Bindings on objects that given user cannot read are reduced to IDs: names, sample presence and
 * warnings are null (user 0 sees everything). Returns nullptr if window is empty or data cannot be read from
 * database.
 */
json_t *BuildGapMap(const Facility& facility, time_t from, time_t to, uint32_t userId)
{
   time_t now = time(nullptr);
   if (to > now)
      to = now;
   if (to <= from)
      return nullptr;

   int64_t startTime = GetMonotonicClockTime();

   std::vector<MeteringProfileRecord> profile;
   std::vector<ProxyDeclarationRecord> proxyRecords;
   if (!LoadMeteringProfile(facility.getId(), &profile) || !LoadProxyDeclarations(facility.getId(), &proxyRecords))
      return nullptr;

   BindingSet bindings;
   if (!ResolveFacilityBindings(facility, &bindings))
      return nullptr;

   // Facility-local days of the window
   int32_t firstDay = GetFacilityLocalDay(facility, from);
   int32_t lastDay = GetFacilityLocalDay(facility, to - 1);
   std::vector<int32_t> days;
   for(int32_t day = firstDay; (day <= lastDay) && (days.size() < MAX_WINDOW_DAYS); )
   {
      days.push_back(day);
      // Local day is 23 to 25 hours long, so 36 hours after its start is always within the next one
      day = GetFacilityLocalDay(facility, GetFacilityLocalDayStart(facility, day) + 36 * 3600);
   }

   std::vector<WindowProxy> proxies;
   for(const ProxyDeclarationRecord& r : proxyRecords)
   {
      WindowProxy p;
      p.record = &r;
      p.daysInForce = 0;
      for(int32_t day : days)
         if (r.isInForce(day))
            p.daysInForce++;
      if (p.daysInForce > 0)
         proxies.push_back(p);
   }

   json_t *root = json_object();
   json_object_set_new(root, "facilityId", json_integer(facility.getId()));
   json_object_set_new(root, "facilityName", json_string_w(facility.getName()));
   json_object_set_new(root, "from", json_time_string(from));
   json_object_set_new(root, "to", json_time_string(to));
   json_object_set_new(root, "firstDay", KpiDayToJson(firstDay));
   json_object_set_new(root, "lastDay", KpiDayToJson(lastDay));

   KpiEngineStatus engineStatus;
   std::vector<KpiDailyRecord> records;
   std::vector<FacilityDeclaration> declarations;
   json_t *dayRecords = (!days.empty() && GetKpiEngineStatus(facility, &engineStatus) && ReadKpiDailyRecords(facility.getId(), days.front(), days.back(), &records) &&
         LoadFacilityDeclarations(facility.getId(), &declarations)) ? DaysToJson(facility.getId(), days, records) : nullptr;
   if (dayRecords == nullptr)
   {
      json_decref(root);
      return nullptr;
   }
   json_object_set_new(root, "engine", KpiEngineStatusToJson(engineStatus));
   json_object_set_new(root, "days", dayRecords);

   // Additional inputs declared by selected computation provider
   shared_ptr<ComputationProvider> provider = FindComputationProvider(facility.getProviderId());
   std::vector<const wchar_t*> requiredSlots;
   json_t *modelParameters;
   if (provider != nullptr)
   {
      requiredSlots = provider->contextSlots();
      modelParameters = ModelParametersToJson(facility, *provider, lastDay, userId);
      if (modelParameters == nullptr)
      {
         json_decref(root);
         return nullptr;
      }
   }
   else
   {
      modelParameters = json_array();
   }
   json_object_set_new(root, "modelParameters", modelParameters);

   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();

   json_t *slots = json_array();
   size_t catalogSize;
   const SlotDefinition *catalog = GetSlotCatalog(&catalogSize);
   for(size_t i = 0; i < catalogSize; i++)
   {
      const SlotDefinition& slot = catalog[i];

      // Rejected candidates of the slot (system tag is slot tag with optional qualifier)
      json_t *rejected = json_array();
      size_t tagLength = wcslen(slot.tag);
      for(const RejectedBinding& r : bindings.rejected)
      {
         if (wcsncmp(r.systemTag, slot.tag, tagLength) || ((r.systemTag[tagLength] != 0) && (r.systemTag[tagLength] != L'/')))
            continue;
         json_array_append_new(rejected, RejectedBindingToJson(r, userId));
      }

      // Retired and deferred slots are shown only when something is tagged with them, context slots also when they
      // are declared by the provider
      bool required = std::any_of(requiredSlots.begin(), requiredSlots.end(), [&slot] (const wchar_t *tag) { return !wcscmp(tag, slot.tag); });
      bool inUse = required || (json_array_size(rejected) > 0);
      for(const ResolvedBinding& b : bindings.bindings)
         if (!wcscmp(b.slotTag, slot.tag))
            inUse = true;
      if ((slot.tier != SlotTier::FIRST_CLASS) && !inUse)
      {
         json_decref(rejected);
         continue;
      }

      json_t *slotJson = json_object();
      json_object_set_new(slotJson, "tag", json_string_w(slot.tag));
      json_object_set_new(slotJson, "unit", json_string_w(slot.canonicalUnit));
      json_object_set_new(slotJson, "retired", json_boolean(slot.tier == SlotTier::RETIRED));
      json_object_set_new(slotJson, "deferred", json_boolean(slot.tier == SlotTier::DEFERRED));
      json_object_set_new(slotJson, "context", json_boolean(slot.tier == SlotTier::CONTEXT));
      json_object_set_new(slotJson, "requiredByProvider", json_boolean(required));

      // Stored profile record
      const MeteringProfileRecord *record = FindMeteringProfileRecord(profile, slot.tag);
      json_object_set_new(slotJson, "profile", (record != nullptr) ? MeteringProfileRecordToJson(*record) : json_null());

      // Effective entry as handed to computation provider; slot without stored record is taken as absent
      const MeteringProfileEntry *entry = nullptr;
      for(const MeteringProfileEntry& e : bindings.profile)
         if (!wcscmp(e.slotTag, slot.tag))
            entry = &e;
      const SlotLevel *level = nullptr;
      for(const SlotLevel& l : bindings.levels)
         if (l.slot == &slot)
            level = &l;

      if (slot.tier == SlotTier::FIRST_CLASS)
      {
         json_t *json = json_object();
         json_object_set_new(json, "state", json_string_w(SlotStateName((entry != nullptr) ? entry->state : SlotState::ABSENT)));
         json_object_set_new(json, "expectedBindings", json_integer((entry != nullptr) ? entry->expectedBindings : 0));
         if (entry != nullptr)
            json_object_set_new(json, "summingLevel", KpiLevelToJson(entry->summingClass, entry->summingDomainType));
         else if ((level != nullptr) && !level->ambiguous)
            json_object_set_new(json, "summingLevel", KpiLevelToJson(level->summingClass, level->summingDomainType));
         else
            json_object_set_new(json, "summingLevel", json_null());
         json_object_set_new(json, "summingLevelDeclared", json_boolean((level != nullptr) ? level->declared : ((record != nullptr) && (record->summingClass != 0))));
         json_object_set_new(json, "measurementBasis", ((entry != nullptr) && (entry->measurementBasis != -1)) ? json_integer(entry->measurementBasis) : json_null());
         json_object_set_new(slotJson, "effective", json);
      }
      else
      {
         json_object_set_new(slotJson, "effective", json_null());
      }

      json_t *issues = json_array();
      if (level != nullptr)
      {
         if (level->ambiguous)
            json_array_append_new(issues, json_string("LEVEL_AMBIGUOUS"));
         if (level->profileContradiction)
            json_array_append_new(issues, json_string("PROFILE_CONTRADICTION"));
         if (level->basisBelowMinimum)
            json_array_append_new(issues, json_string("BASIS_BELOW_MINIMUM"));
         if (level->waterUnclassified)
            json_array_append_new(issues, json_string("WATER_UNCLASSIFIED"));
         if (level->nuclearUnmetered)
            json_array_append_new(issues, json_string("NUCLEAR_GENERATION_UNMETERED"));
      }
      json_object_set_new(slotJson, "issues", issues);

      // Valid bindings
      int primaryCount = 0;
      json_t *valid = json_array();
      for(const ResolvedBinding& b : bindings.bindings)
      {
         if (wcscmp(b.slotTag, slot.tag))
            continue;
         if (b.role == BindingRole::PRIMARY)
            primaryCount++;

         shared_ptr<DCItem> dci = FindKpiBoundItem(b.ownerId, b.dciId);

         json_t *json = ResolvedBindingToJson(b, dci.get(), userId);
         if (IsKpiObjectAccessible(b.ownerId, userId))
         {
            json_object_set_new(json, "samples", SamplePresenceToJson(hdb, b, dci.get(), from, to));
            json_t *warnings = json_array();
            if ((dci != nullptr) && IsRatedPowerExceeded(slot, b, dci.get()))
               json_array_append_new(warnings, json_string("RATED_POWER_EXCEEDED"));
            json_object_set_new(json, "warnings", warnings);
         }
         else
         {
            json_object_set_new(json, "samples", json_null());
            json_object_set_new(json, "warnings", json_null());
         }
         json_array_append_new(valid, json);
      }
      json_object_set_new(slotJson, "primaryBindings", json_integer(primaryCount));
      json_object_set_new(slotJson, "bindings", valid);
      json_object_set_new(slotJson, "rejected", rejected);

      // Proxy declarations in force within the window; daily effect is signed quantity in unit of the slot
      json_t *slotProxies = json_array();
      for(const WindowProxy& p : proxies)
      {
         if (wcscmp(p.record->slotTag, slot.tag))
            continue;
         json_t *json = json_object();
         json_object_set_new(json, "id", json_integer(p.record->id));
         json_object_set_new(json, "kind", json_string((p.record->kind == ProxyKind::ADD) ? "ADD" : "DEDUCT"));
         json_object_set_new(json, "dailyEffect", json_real((p.record->kind == ProxyKind::ADD) ? p.record->dailyQuantity : -p.record->dailyQuantity));
         json_object_set_new(json, "validFrom", KpiDayToJson(p.record->validFrom));
         json_object_set_new(json, "validTo", KpiDayToJson(p.record->validTo));
         json_object_set_new(json, "daysInForce", json_integer(p.daysInForce));
         json_object_set_new(json, "justification", json_string_w(p.record->justification));
         json_array_append_new(slotProxies, json);
      }
      json_object_set_new(slotJson, "proxies", slotProxies);

      json_array_append_new(slots, slotJson);
   }
   json_object_set_new(root, "slots", slots);

   DBConnectionPoolReleaseConnection(hdb);

   json_object_set_new(root, "eitBasis", AchievedEitBasisToJson(bindings, proxies, from, to));

   // Energy attribute ledger: current entries covering days of the window in operation, qualified under the
   // definition set as in window derivation (no entries if no day of the window is in operation)
   const RegulatoryDefinitionSet *set = DefaultDefinitionSet(lastDay / 10000);
   LedgerTotals ledgerTotals;
   std::vector<LedgerContribution> ledger;
   int32_t ledgerStart;
   if (!GetKpiWindowStart(facility, firstDay, lastDay, &ledgerStart) ||
       ((ledgerStart != 0) && !ReadKpiLedgerContributions(facility.getId(), ledgerStart, lastDay, *set, &ledgerTotals, &ledger)))
   {
      json_decref(root);
      return nullptr;
   }
   json_object_set_new(root, "ledger", LedgerContributionsToJson(ledger));
   json_object_set_new(root, "definitionSet", DataPointsToJson(set, bindings, proxies, ledger));

   // Annual snapshot of each reporting year the window touches
   json_t *snapshots = json_array();
   for(int32_t year = firstDay / 10000; year <= lastDay / 10000; year++)
   {
      KpiSnapshotStatus status;
      if (!GetKpiSnapshotStatus(facility, year, &status))
      {
         json_decref(snapshots);
         json_decref(root);
         return nullptr;
      }
      json_array_append_new(snapshots, KpiSnapshotStatusToJson(year, status));
   }
   json_object_set_new(root, "snapshots", snapshots);

   // Declarations expected from every facility with no value in force on the last day of the window (DECLARATION_MISSING)
   // and emission factors needed by carbon derivation of the window
   json_t *missing = json_array();
   json_object_set_new(root, "missingDeclarations", missing);
   size_t keyCount;
   const wchar_t * const *keys = GetFacilityDeclarationKeys(&keyCount);
   for(size_t i = 0; i < keyCount; i++)
   {
      if (!IsFacilityDeclarationExpected(keys[i]))
         continue;
      MutableString value;
      if (!GetFacilityDeclaration(facility, keys[i], lastDay, &value))
      {
         json_decref(root);
         return nullptr;
      }
      if (value.isEmpty())
         json_array_append_new(missing, json_string_w(keys[i]));
   }

   // Emission factor is needed for a day with energy from its source, and basis once a factor is applied
   CarbonWindow carbon;
   DeriveCarbonWindow(records, days.front(), days.back(), declarations, &carbon);
   if (carbon.gridFactorMissing)
      json_array_append_new(missing, json_string("gridEmissionFactor"));
   if (carbon.generatorFactorMissing)
      json_array_append_new(missing, json_string("generatorEmissionFactor"));
   if ((!carbon.gridFactors.empty() || !carbon.generatorFactors.empty()) && (carbon.factorBasis[0] == 0))
      json_array_append_new(missing, json_string("emissionFactorBasis"));

   nxlog_debug_tag(DEBUG_TAG, 5, L"Gap map of facility %s [%u] for days %d..%d built in %d ms", facility.getName(), facility.getId(),
      firstDay, lastDay, static_cast<int>(GetMonotonicClockTime() - startTime));
   return root;
}
