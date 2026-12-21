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
** File: kpi_snapshot.cpp
**
**/

#include "nxcore.h"
#include <netxms-version.h>
#include <cmath>
#include <set>

#define DEBUG_TAG L"kpi.snapshot"

/**
 * Format of snapshot content written by this server version
 */
#define SNAPSHOT_FORMAT 2

extern Mutex g_kpiEngineLock;

/**
 * Lock held while a snapshot is frozen (from reading its inputs to storing it) and while a facility declaration
 * is checked against existing snapshots and stored, so that a declaration a snapshot is built from cannot be
 * replaced in between. Taken after engine lock when both are needed.
 */
Mutex g_kpiSnapshotLock(MutexType::FAST);

#define SNAPSHOT_INFO_COLUMNS L"id,facility_id,reporting_year,version,supersedes,set_id,set_version,frozen_at,frozen_by,reason"

/**
 * Read snapshot header from query result
 */
static void ReadSnapshotInfo(DB_RESULT hResult, int row, KpiSnapshotInfo *s)
{
   s->id = DBGetFieldULong(hResult, row, 0);
   s->facilityId = DBGetFieldULong(hResult, row, 1);
   s->reportingYear = DBGetFieldLong(hResult, row, 2);
   s->version = DBGetFieldLong(hResult, row, 3);
   s->supersedes = DBGetFieldULong(hResult, row, 4);
   DBGetField(hResult, row, 5, s->setId, 32);
   DBGetField(hResult, row, 6, s->setVersion, 32);
   s->frozenAt = static_cast<time_t>(DBGetFieldInt64(hResult, row, 7));
   s->frozenBy = DBGetFieldULong(hResult, row, 8);
   DBGetField(hResult, row, 9, s->reason, 1024);
}

/**
 * Read headers of all annual snapshots of given facility, ordered by reporting year and version.
 * Returns false on database failure.
 */
bool ReadKpiSnapshots(uint32_t facilityId, std::vector<KpiSnapshotInfo> *snapshots)
{
   snapshots->clear();

   wchar_t query[256];
   nx_swprintf(query, 256, L"SELECT " SNAPSHOT_INFO_COLUMNS L" FROM kpi_annual_snapshots WHERE facility_id=%u ORDER BY reporting_year,version", facilityId);
   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
   DB_RESULT hResult = DBSelect(hdb, query);
   if (hResult != nullptr)
   {
      int count = DBGetNumRows(hResult);
      for(int i = 0; i < count; i++)
      {
         KpiSnapshotInfo s;
         ReadSnapshotInfo(hResult, i, &s);
         snapshots->push_back(s);
      }
      DBFreeResult(hResult);
   }
   DBConnectionPoolReleaseConnection(hdb);
   return hResult != nullptr;
}

/**
 * Read annual snapshot by ID: header and content (JSON document in UTF-8, to be freed by caller).
 * Returns false if snapshot does not exist or on database failure.
 */
bool ReadKpiSnapshot(uint32_t id, KpiSnapshotInfo *info, char **content)
{
   wchar_t query[256];
   nx_swprintf(query, 256, L"SELECT " SNAPSHOT_INFO_COLUMNS L",content FROM kpi_annual_snapshots WHERE id=%u", id);
   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
   DB_RESULT hResult = DBSelect(hdb, query);
   bool success = false;
   if (hResult != nullptr)
   {
      if (DBGetNumRows(hResult) > 0)
      {
         ReadSnapshotInfo(hResult, 0, info);
         *content = DBGetFieldUTF8(hResult, 0, 10, nullptr, 0);
         success = (*content != nullptr);
      }
      DBFreeResult(hResult);
   }
   DBConnectionPoolReleaseConnection(hdb);
   return success;
}

/**
 * Get name of snapshot state
 */
const wchar_t *KpiSnapshotStateName(KpiSnapshotState state)
{
   static const wchar_t *names[] = { L"NONE", L"FROZEN", L"BLOCKED" };
   int index = static_cast<int>(state);
   return ((index >= 0) && (index < 3)) ? names[index] : L"UNKNOWN";
}

/**
 * Find latest version of snapshot of given reporting year. Returns nullptr if the year has no snapshot.
 */
static const KpiSnapshotInfo *FindLatestSnapshot(const std::vector<KpiSnapshotInfo>& snapshots, int32_t year)
{
   const KpiSnapshotInfo *latest = nullptr;
   for(const KpiSnapshotInfo& s : snapshots)
      if (s.reportingYear == year)
         latest = &s;   // ordered by version within the year
   return latest;
}

/**
 * Find first day of reporting year that prevents the year from being frozen: day in operation without records
 * or with provisional records. Day is 0 if all days of the year from entry of the facility into operation are
 * settled, and -1 if facility is in design or not in operation in that year. Returns false on database failure.
 */
static bool FindFirstUnsettledDay(const Facility& facility, int32_t year, int32_t *day)
{
   int32_t lastDay = year * 10000 + 1231;
   int32_t clipDay;
   if (!GetFacilityClipDay(facility, lastDay, &clipDay))
      return false;
   if ((clipDay == -1) || (clipDay > lastDay))
   {
      *day = -1;
      return true;
   }

   std::vector<std::pair<int32_t, KpiDayState>> states;
   if (!ReadKpiDayStates(facility.getId(), &states))
      return false;

   size_t index = 0;
   for(int32_t d = std::max(year * 10000 + 101, clipDay); d <= lastDay; d = AddDaysToKpiDay(d, 1))
   {
      while((index < states.size()) && (states[index].first < d))
         index++;
      if ((index == states.size()) || (states[index].first != d) || (states[index].second != KpiDayState::SETTLED))
      {
         *day = d;
         return true;
      }
   }
   *day = 0;
   return true;
}

/**
 * Check if something a snapshot was built from was changed after given moment: daily records of the year were
 * recomputed with another result, ledger entry covering the year was added (also by superseding), or declaration
 * effective in the year was made. Times are in seconds, so change made within the second of the freeze is not seen.
 * Returns false on database failure.
 */
static bool IsSnapshotStale(uint32_t facilityId, int32_t year, time_t frozenAt, bool *stale)
{
   int32_t firstDay = year * 10000 + 101;
   int32_t lastDay = year * 10000 + 1231;
   wchar_t queries[3][256];
   nx_swprintf(queries[0], 256, L"SELECT count(*) FROM kpi_daily_records WHERE facility_id=%u AND record_day BETWEEN %d AND %d AND computed_at>" INT64_FMT,
      facilityId, firstDay, lastDay, static_cast<int64_t>(frozenAt));
   nx_swprintf(queries[1], 256, L"SELECT count(*) FROM kpi_ledger_entries WHERE facility_id=%u AND period_to>=%d AND period_from<=%d AND created_at>" INT64_FMT,
      facilityId, firstDay, lastDay, static_cast<int64_t>(frozenAt));
   nx_swprintf(queries[2], 256, L"SELECT count(*) FROM kpi_facility_declarations WHERE facility_id=%u AND effective_from<=%d AND created_at>" INT64_FMT,
      facilityId, lastDay, static_cast<int64_t>(frozenAt));

   *stale = false;
   bool success = true;
   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
   for(int i = 0; (i < 3) && success && !(*stale); i++)
   {
      DB_RESULT hResult = DBSelect(hdb, queries[i]);
      if (hResult != nullptr)
      {
         *stale = (DBGetFieldLong(hResult, 0, 0) > 0);
         DBFreeResult(hResult);
      }
      else
      {
         success = false;
      }
   }
   DBConnectionPoolReleaseConnection(hdb);
   return success;
}

/**
 * Get state of annual snapshot of given reporting year (facility-local calendar year).
 * Returns false on database failure.
 */
bool GetKpiSnapshotStatus(const Facility& facility, int32_t year, KpiSnapshotStatus *status)
{
   memset(status, 0, sizeof(KpiSnapshotStatus));

   std::vector<KpiSnapshotInfo> snapshots;
   if (!ReadKpiSnapshots(facility.getId(), &snapshots))
      return false;

   const KpiSnapshotInfo *latest = FindLatestSnapshot(snapshots, year);
   if (latest != nullptr)
   {
      status->state = KpiSnapshotState::FROZEN;
      status->snapshotId = latest->id;
      status->version = latest->version;
      status->frozenAt = latest->frozenAt;
      return IsSnapshotStale(facility.getId(), year, latest->frozenAt, &status->stale);
   }

   int32_t day;
   if (!FindFirstUnsettledDay(facility, year, &day))
      return false;
   status->state = (day == 0) ? KpiSnapshotState::NONE : KpiSnapshotState::BLOCKED;
   status->firstUnsettledDay = (day > 0) ? day : 0;
   return true;
}

/**
 * Check if declaration record of given facility with given key and day is in effect in a reporting year that
 * has a snapshot: it is effective not after the end of that year and is not replaced by a later record on the
 * first day of that year or before. Returns false on database failure.
 */
bool IsFacilityDeclarationFrozen(uint32_t facilityId, const wchar_t *key, int32_t effectiveFrom, bool *frozen)
{
   *frozen = false;

   std::vector<KpiSnapshotInfo> snapshots;
   std::vector<FacilityDeclaration> declarations;
   if (!ReadKpiSnapshots(facilityId, &snapshots))
      return false;
   if (snapshots.empty())
      return true;
   if (!LoadFacilityDeclarations(facilityId, &declarations))
      return false;

   // Declarations are ordered by key and day
   int32_t next = 0;
   for(const FacilityDeclaration& d : declarations)
      if (!wcscmp(d.key, key) && (d.effectiveFrom > effectiveFrom))
      {
         next = d.effectiveFrom;
         break;
      }

   for(const KpiSnapshotInfo& s : snapshots)
      if ((effectiveFrom <= s.reportingYear * 10000 + 1231) && ((next == 0) || (next > s.reportingYear * 10000 + 101)))
         *frozen = true;
   return true;
}

/**
 * Create JSON number or null for value that is not a number
 */
static inline json_t *NumberToJson(double value)
{
   return std::isfinite(value) ? json_real(value) : json_null();
}

/**
 * Set element of JSON object with key given as wide character string
 */
static void SetNamedElement(json_t *object, const wchar_t *name, json_t *value)
{
   char key[64];
   size_t bytes = wchar_to_utf8(name, -1, key, sizeof(key) - 1);
   key[bytes] = 0;
   json_object_set_new(object, key, value);
}

/**
 * Create JSON document from derived quantity or KPI
 */
static json_t *KpiValueToJson(const KpiValue& v)
{
   static const char *reasons[] = { "", "MISSING_INPUT", "ZERO_DENOMINATOR", "NOT_IN_SET" };
   bool defined = (v.undefined == Undefined::NONE);
   json_t *json = json_object();
   json_object_set_new(json, "value", defined ? NumberToJson(v.value) : json_null());
   json_object_set_new(json, "undefined", defined ? json_null() : json_string(reasons[static_cast<int>(v.undefined)]));
   json_object_set_new(json, "lower", (defined && v.bounded) ? NumberToJson(v.lower) : json_null());
   json_object_set_new(json, "upper", (defined && v.bounded) ? NumberToJson(v.upper) : json_null());
   return json;
}

/**
 * Create JSON document from rating class
 */
static json_t *RatingClassToJson(const RatingClass& c)
{
   if (!c.defined)
      return json_null();
   json_t *json = json_object();
   json_object_set_new(json, "value", json_stringn(&c.value, 1));
   json_object_set_new(json, "low", json_stringn(&c.low, 1));
   json_object_set_new(json, "high", json_stringn(&c.high, 1));
   json_object_set_new(json, "margin", NumberToJson(c.margin));
   return json;
}

/**
 * Create JSON document from IT energy measurement basis
 */
static json_t *EitBasisToJson(const EitBasis& basis)
{
   json_t *json = json_object();
   json_object_set_new(json, "lowest", json_integer(basis.lowest));
   json_t *shares = json_array();
   for(int i = 0; i < 4; i++)
      json_array_append_new(shares, NumberToJson(basis.share[i]));
   json_object_set_new(json, "shares", shares);
   return json;
}

/**
 * Create JSON document from KPI window
 */
static json_t *WindowToJson(const KpiWindow& w)
{
   json_t *json = json_object();
   json_object_set_new(json, "dayFrom", json_integer(w.dayFrom));
   json_object_set_new(json, "dayTo", json_integer(w.dayTo));

   json_t *components = json_object();
   for(int i = 0; i < ENERGY_COMPONENT_COUNT; i++)
   {
      const ComponentTotal& c = w.components[i];
      json_t *component = json_object();
      json_object_set_new(component, "value", NumberToJson(c.value));
      json_object_set_new(component, "quality", json_string_w(SampleQualityName(c.quality)));
      json_object_set_new(component, "lower", c.bounded ? NumberToJson(c.lower) : json_null());
      json_object_set_new(component, "upper", c.bounded ? NumberToJson(c.upper) : json_null());
      json_object_set_new(component, "completeness", NumberToJson(c.completeness));
      json_object_set_new(component, "daysTotal", json_integer(c.daysTotal));
      json_object_set_new(component, "daysMissing", json_integer(c.daysMissing));
      SetNamedElement(components, EnergyComponentName(static_cast<EnergyComponent>(i)), component);
   }
   json_object_set_new(json, "components", components);

   json_t *quantities = json_object();
   for(int i = 0; i < REG_QUANTITY_COUNT; i++)
      SetNamedElement(quantities, RegQuantityName(static_cast<RegQuantity>(i)), KpiValueToJson(w.quantities[i]));
   json_object_set_new(json, "quantities", quantities);

   json_t *kpis = json_object();
   for(int i = 0; i < KPI_COUNT; i++)
      SetNamedElement(kpis, KpiName(static_cast<KpiId>(i)), KpiValueToJson(w.kpis[i]));
   json_object_set_new(json, "kpis", kpis);

   json_object_set_new(json, "eitBasis", EitBasisToJson(w.eitBasis));
   json_object_set_new(json, "nonConformantBasis", json_boolean(w.nonConformantBasis));
   json_object_set_new(json, "classApplicable", json_boolean(w.classApplicable));
   json_object_set_new(json, "pueClass", RatingClassToJson(w.pueClass));
   json_object_set_new(json, "wueClass", RatingClassToJson(w.wueClass));
   return json;
}

/**
 * Create JSON array from daily records (ordered by day and component) and their diagnostics (ordered by day): one
 * element per day. IDs of computation methods the records refer to are added to given set.
 */
static json_t *DailyRecordsToJson(const std::vector<KpiDailyRecord>& records, const std::vector<std::pair<int32_t, ComputationDiagnostic>>& diagnostics,
      std::set<uint32_t> *methods)
{
   json_t *days = json_array();
   json_t *components = nullptr;
   int32_t day = 0;
   size_t diagnosticIndex = 0;
   for(const KpiDailyRecord& r : records)
   {
      if (r.day != day)
      {
         day = r.day;
         json_t *json = json_object();
         json_object_set_new(json, "day", json_integer(r.day));
         json_object_set_new(json, "state", json_string((r.state == KpiDayState::SETTLED) ? "SETTLED" : "PROVISIONAL"));
         json_object_set_new(json, "inputDigest", json_string(r.inputDigest));
         components = json_object();
         json_object_set_new(json, "components", components);

         while((diagnosticIndex < diagnostics.size()) && (diagnostics[diagnosticIndex].first < day))
            diagnosticIndex++;
         json_t *list = json_array();
         for(; (diagnosticIndex < diagnostics.size()) && (diagnostics[diagnosticIndex].first == day); diagnosticIndex++)
            json_array_append_new(list, ComputationDiagnosticToJson(diagnostics[diagnosticIndex].second));
         json_object_set_new(json, "diagnostics", list);

         json_array_append_new(days, json);
      }

      json_t *component = json_object();
      json_object_set_new(component, "value", NumberToJson(r.value));
      json_object_set_new(component, "quality", json_string_w(SampleQualityName(r.attributes.quality)));
      json_object_set_new(component, "lower", r.attributes.bounded ? NumberToJson(r.attributes.lower) : json_null());
      json_object_set_new(component, "upper", r.attributes.bounded ? NumberToJson(r.attributes.upper) : json_null());
      json_object_set_new(component, "completeness", NumberToJson(r.attributes.completeness));
      json_object_set_new(component, "methodId", json_integer(r.attributes.methodId));
      if (r.component == EnergyComponent::EIT)
         json_object_set_new(component, "basis", EitBasisToJson(r.basis));
      SetNamedElement(components, EnergyComponentName(r.component), component);
      methods->insert(r.attributes.methodId);
   }
   return days;
}

/**
 * Create JSON array from registry records of given computation methods. Returns nullptr on database failure.
 */
static json_t *MethodsToJson(const std::set<uint32_t>& methods)
{
   json_t *array = json_array();
   if (methods.empty())
      return array;

   StringBuffer query(L"SELECT id,method_id,version,engine,display_name,tier,coverage_level FROM kpi_methods WHERE id IN (");
   for(uint32_t id : methods)
      query.append(id).append(L",");
   query.shrink(1);
   query.append(L") ORDER BY id");

   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
   DB_RESULT hResult = DBSelect(hdb, query);
   if (hResult != nullptr)
   {
      int count = DBGetNumRows(hResult);
      for(int i = 0; i < count; i++)
      {
         wchar_t buffer[256];
         json_t *json = json_object();
         json_object_set_new(json, "id", json_integer(DBGetFieldULong(hResult, i, 0)));
         json_object_set_new(json, "methodId", json_string_w(DBGetField(hResult, i, 1, buffer, 256)));
         json_object_set_new(json, "version", json_string_w(DBGetField(hResult, i, 2, buffer, 256)));
         json_object_set_new(json, "engine", json_string_w(DBGetField(hResult, i, 3, buffer, 256)));
         json_object_set_new(json, "displayName", json_string_w(DBGetField(hResult, i, 4, buffer, 256)));
         json_object_set_new(json, "tier", json_string((DBGetFieldLong(hResult, i, 5) == 1) ? "COMMERCIAL" : "OPEN"));
         json_object_set_new(json, "coverageLevel", NumberToJson(DBGetFieldDouble(hResult, i, 6)));
         json_array_append_new(array, json);
      }
      DBFreeResult(hResult);
   }
   else
   {
      json_decref(array);
      array = nullptr;
   }
   DBConnectionPoolReleaseConnection(hdb);
   return array;
}

/**
 * Create JSON document from binding set: valid bindings, rejected candidates, and summing levels
 */
static json_t *BindingSetToJson(const BindingSet& bindings)
{
   json_t *root = json_object();

   json_t *list = json_array();
   for(const ResolvedBinding& b : bindings.bindings)
   {
      shared_ptr<DCItem> dci = FindKpiBoundItem(b.ownerId, b.dciId);
      json_t *json = ResolvedBindingToJson(b, dci.get());
      json_object_set_new(json, "slot", json_string_w(b.slotTag));
      json_object_set_new(json, "component", (static_cast<int>(b.component) >= 0) ? json_string_w(EnergyComponentName(b.component)) : json_null());
      json_object_set_new(json, "bindingObjectClass", json_integer(b.bindingObjectClass));
      json_array_append_new(list, json);
   }
   json_object_set_new(root, "valid", list);

   list = json_array();
   for(const RejectedBinding& r : bindings.rejected)
      json_array_append_new(list, RejectedBindingToJson(r));
   json_object_set_new(root, "rejected", list);

   list = json_array();
   for(const SlotLevel& l : bindings.levels)
   {
      json_t *json = json_object();
      json_object_set_new(json, "slot", json_string_w(l.slot->tag));
      json_object_set_new(json, "declared", json_boolean(l.declared));
      json_object_set_new(json, "ambiguous", json_boolean(l.ambiguous));
      json_object_set_new(json, "profileContradiction", json_boolean(l.profileContradiction));
      json_object_set_new(json, "basisBelowMinimum", json_boolean(l.basisBelowMinimum));
      json_object_set_new(json, "waterUnclassified", json_boolean(l.waterUnclassified));
      json_object_set_new(json, "nuclearUnmetered", json_boolean(l.nuclearUnmetered));
      json_object_set_new(json, "summingClass", l.ambiguous ? json_null() : json_integer(l.summingClass));
      json_object_set_new(json, "summingDomainType", (l.ambiguous || (l.summingDomainType == -1)) ? json_null() : json_integer(l.summingDomainType));
      json_array_append_new(list, json);
   }
   json_object_set_new(root, "levels", list);
   return root;
}

/**
 * Build content of annual snapshot: everything the result of the reporting year was derived from and the result
 * itself, so that the document can be read without any other record. Metering profile, bindings, time zone and
 * provider of the facility have no history, so those in effect at the moment of freeze are taken. Returns nullptr
 * on database failure.
 */
static json_t *BuildSnapshotContent(const Facility& facility, int32_t year, time_t frozenAt, const RegulatoryDefinitionSet& set, const KpiWindow& window)
{
   std::vector<KpiDailyRecord> records;
   std::vector<std::pair<int32_t, ComputationDiagnostic>> diagnostics;
   std::vector<FacilityDeclaration> declarations;
   std::vector<ProxyDeclarationRecord> proxies;
   if (!ReadKpiDailyRecords(facility.getId(), window.dayFrom, window.dayTo, &records) ||
       !ReadKpiDailyDiagnostics(facility.getId(), window.dayFrom, window.dayTo, &diagnostics) ||
       !LoadFacilityDeclarations(facility.getId(), &declarations) ||
       !LoadProxyDeclarations(facility.getId(), &proxies))
      return nullptr;

   std::set<uint32_t> methodIds;
   json_t *days = DailyRecordsToJson(records, diagnostics, &methodIds);
   json_t *methods = MethodsToJson(methodIds);
   if (methods == nullptr)
   {
      json_decref(days);
      return nullptr;
   }

   json_t *root = json_object();
   json_object_set_new(root, "format", json_integer(SNAPSHOT_FORMAT));
   json_object_set_new(root, "reportingYear", json_integer(year));

   json_t *json = json_object();
   json_object_set_new(json, "version", json_string_w(NETXMS_VERSION_STRING));
   json_object_set_new(json, "buildTag", json_string_w(NETXMS_BUILD_TAG));
   json_object_set_new(root, "server", json);

   json = json_object();
   json_object_set_new(json, "id", json_integer(facility.getId()));
   json_object_set_new(json, "name", json_string_w(facility.getName()));
   SharedString timeZone = facility.getTimeZone();
   json_object_set_new(json, "timeZone", !timeZone.isEmpty() ? json_string_w(timeZone) : json_null());
   TimeZoneRule rule;
   json_object_set_new(json, "timeZoneRule", facility.getTimeZoneRule(&rule) ? json_string(rule.toString()) : json_null());
   SharedString providerId = facility.getProviderId();
   json_object_set_new(json, "providerId", !providerId.isEmpty() ? json_string_w(providerId) : json_null());
   json_object_set_new(root, "facility", json);

   json = json_object();
   json_object_set_new(json, "id", json_string_w(set.id()));
   json_object_set_new(json, "version", json_string_w(set.version()));
   json_object_set_new(json, "parameters", DefinitionSetParametersToJson(set.parameters()));
   json_object_set_new(root, "definitionSet", json);

   json_object_set_new(root, "window", WindowToJson(window));
   json_object_set_new(root, "days", days);
   json_object_set_new(root, "methods", methods);

   BindingSet bindings;
   if (!ResolveFacilityBindings(facility, &bindings))
   {
      json_decref(root);
      return nullptr;
   }
   json_t *profile = json_array();
   for(const MeteringProfileEntry& e : bindings.profile)
   {
      json = json_object();
      json_object_set_new(json, "slot", json_string_w(e.slotTag));
      json_object_set_new(json, "state", json_string_w(SlotStateName(e.state)));
      json_object_set_new(json, "expectedBindings", json_integer(e.expectedBindings));
      json_object_set_new(json, "summingClass", json_integer(e.summingClass));
      json_object_set_new(json, "summingDomainType", json_integer(e.summingDomainType));
      json_object_set_new(json, "measurementBasis", json_integer(e.measurementBasis));
      json_array_append_new(profile, json);
   }
   json_object_set_new(root, "profile", profile);
   json_object_set_new(root, "profileAsOf", json_integer(static_cast<int64_t>(frozenAt)));
   json_object_set_new(root, "bindings", BindingSetToJson(bindings));

   // Declarations in effect on any day of the window: for each key the record in force on the first day and
   // all later records up to the last day (records are ordered by key and day)
   json_t *list = json_array();
   for(size_t i = 0; i < declarations.size(); i++)
   {
      const FacilityDeclaration& d = declarations[i];
      if (d.effectiveFrom > window.dayTo)
         continue;
      if ((i + 1 < declarations.size()) && !wcscmp(declarations[i + 1].key, d.key) && (declarations[i + 1].effectiveFrom <= window.dayFrom))
         continue;
      json = json_object();
      json_object_set_new(json, "key", json_string_w(d.key));
      json_object_set_new(json, "effectiveFrom", json_integer(d.effectiveFrom));
      json_object_set_new(json, "value", json_string_w(d.value));
      json_object_set_new(json, "createdAt", json_integer(static_cast<int64_t>(d.createdAt)));
      json_object_set_new(json, "createdBy", json_integer(d.createdBy));
      json_array_append_new(list, json);
   }
   json_object_set_new(root, "declarations", list);

   // Proxy declarations valid on any day of the window, superseded ones included: settled days are not computed
   // again, so a day may have been computed with a record that was superseded later (supersededBy and createdAt of
   // the superseding record tell when it stopped being in force)
   list = json_array();
   for(const ProxyDeclarationRecord& p : proxies)
   {
      if ((p.validFrom > window.dayTo) || ((p.validTo != 0) && (p.validTo < window.dayFrom)))
         continue;
      json = ProxyDeclarationToJson(p);
      json_object_set_new(json, "createdAt", json_integer(static_cast<int64_t>(p.createdAt)));
      json_object_set_new(json, "createdBy", json_integer(p.createdBy));
      json_object_set_new(json, "supersededBy", json_integer(p.supersededBy));
      json_array_append_new(list, json);
   }
   json_object_set_new(root, "proxyDeclarations", list);

   json_object_set_new(root, "ledger", LedgerContributionsToJson(window.ledger));
   return root;
}

/**
 * Create JSON document from snapshot header (for audit log)
 */
static json_t *SnapshotInfoToJson(const KpiSnapshotInfo& s)
{
   json_t *json = json_object();
   json_object_set_new(json, "id", json_integer(s.id));
   json_object_set_new(json, "reportingYear", json_integer(s.reportingYear));
   json_object_set_new(json, "version", json_integer(s.version));
   json_object_set_new(json, "supersedes", json_integer(s.supersedes));
   json_object_set_new(json, "setId", json_string_w(s.setId));
   json_object_set_new(json, "setVersion", json_string_w(s.setVersion));
   json_object_set_new(json, "frozenAt", json_integer(static_cast<int64_t>(s.frozenAt)));
   json_object_set_new(json, "reason", json_string_w(s.reason));
   return json;
}

/**
 * Insert snapshot with newly allocated ID. Called with engine lock held, so allocation is serial.
 */
static bool InsertSnapshot(KpiSnapshotInfo *s, const char *content)
{
   bool success = false;
   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
   DB_RESULT hResult = DBSelect(hdb, L"SELECT max(id) FROM kpi_annual_snapshots");
   if (hResult != nullptr)
   {
      s->id = DBGetFieldULong(hResult, 0, 0) + 1;
      DBFreeResult(hResult);

      DB_STATEMENT hStmt = DBPrepare(hdb, L"INSERT INTO kpi_annual_snapshots (" SNAPSHOT_INFO_COLUMNS L",content) VALUES (?,?,?,?,?,?,?,?,?,?,?)");
      if (hStmt != nullptr)
      {
         DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, s->id);
         DBBind(hStmt, 2, DB_SQLTYPE_INTEGER, s->facilityId);
         DBBind(hStmt, 3, DB_SQLTYPE_INTEGER, s->reportingYear);
         DBBind(hStmt, 4, DB_SQLTYPE_INTEGER, s->version);
         DBBind(hStmt, 5, DB_SQLTYPE_INTEGER, s->supersedes);
         DBBind(hStmt, 6, DB_SQLTYPE_VARCHAR, s->setId, DB_BIND_STATIC);
         DBBind(hStmt, 7, DB_SQLTYPE_VARCHAR, s->setVersion, DB_BIND_STATIC);
         DBBind(hStmt, 8, DB_SQLTYPE_BIGINT, static_cast<int64_t>(s->frozenAt));
         DBBind(hStmt, 9, DB_SQLTYPE_INTEGER, s->frozenBy);
         DBBind(hStmt, 10, DB_SQLTYPE_VARCHAR, s->reason, DB_BIND_STATIC);
         DBBind(hStmt, 11, DB_SQLTYPE_TEXT, DB_CTYPE_UTF8_STRING, content, DB_BIND_STATIC);
         success = DBExecute(hStmt);
         DBFreeStatement(hStmt);
      }
   }
   DBConnectionPoolReleaseConnection(hdb);
   return success;
}

/**
 * Freeze annual snapshot of given reporting year (facility-local calendar year): derive the year from daily
 * records and energy attribute ledger under definition set in force for it, and store the result with everything
 * it was derived from. Every day of the year from entry of the facility into operation must be settled. Snapshots
 * are never changed or deleted: if the year already has a snapshot, new version is stored that supersedes the
 * latest one, and reason is mandatory. Session can be null for requests made by the system or from server console.
 * Returns RCC and ID of the new snapshot; RCC_INCOMPATIBLE_OPERATION if the year cannot be frozen,
 * RCC_INVALID_ARGUMENT if year is not valid or reason is missing or too long.
 */
uint32_t FreezeKpiSnapshot(const Facility& facility, int32_t year, const wchar_t *reason, ClientSession *session, uint32_t *id)
{
   StringBuffer trimmedReason((reason != nullptr) ? reason : L"");
   trimmedReason.trim();
   if ((year < 1900) || (year > 9999) || (trimmedReason.length() > 1023))
      return RCC_INVALID_ARGUMENT;

   // Year is not read in the middle of computation, versions are allocated one at a time, and declarations
   // cannot be replaced until the snapshot is stored
   LockGuard engineLockGuard(g_kpiEngineLock);
   LockGuard snapshotLockGuard(g_kpiSnapshotLock);

   int32_t unsettledDay;
   std::vector<KpiSnapshotInfo> snapshots;
   if (!FindFirstUnsettledDay(facility, year, &unsettledDay) || !ReadKpiSnapshots(facility.getId(), &snapshots))
      return RCC_DB_FAILURE;
   if (unsettledDay != 0)
   {
      nxlog_debug_tag(DEBUG_TAG, 5, L"Facility %s [%u]: year %d cannot be frozen (%s %d)", facility.getName(), facility.getId(), year,
         (unsettledDay > 0) ? L"first unsettled day is" : L"facility is not in operation, code", unsettledDay);
      return RCC_INCOMPATIBLE_OPERATION;
   }

   const KpiSnapshotInfo *previous = FindLatestSnapshot(snapshots, year);
   if ((previous != nullptr) && trimmedReason.isEmpty())
      return RCC_INVALID_ARGUMENT;

   const RegulatoryDefinitionSet *set = DefaultDefinitionSet(year);
   KpiWindow window;
   if (!DeriveKpiWindow(facility, year * 10000 + 101, year * 10000 + 1231, set, &window))
      return RCC_DB_FAILURE;

   KpiSnapshotInfo s;
   memset(&s, 0, sizeof(s));
   s.facilityId = facility.getId();
   s.reportingYear = year;
   s.version = (previous != nullptr) ? previous->version + 1 : 1;
   s.supersedes = (previous != nullptr) ? previous->id : 0;
   wcslcpy(s.setId, set->id(), 32);
   wcslcpy(s.setVersion, set->version(), 32);
   s.frozenAt = time(nullptr);
   s.frozenBy = (session != nullptr) ? session->getUserId() : 0;
   wcslcpy(s.reason, trimmedReason, 1024);

   json_t *content = BuildSnapshotContent(facility, year, s.frozenAt, *set, window);
   if (content == nullptr)
      return RCC_DB_FAILURE;
   char *text = json_dumps(content, JSON_SORT_KEYS | JSON_COMPACT);
   json_decref(content);
   bool success = (text != nullptr) && InsertSnapshot(&s, text);
   MemFree(text);
   if (!success)
      return RCC_DB_FAILURE;

   nxlog_debug_tag(DEBUG_TAG, 4, L"Facility %s [%u]: snapshot [%u] of year %d frozen (version %d)", facility.getName(), facility.getId(), s.id, year, s.version);

   json_t *oldValue = (previous != nullptr) ? SnapshotInfoToJson(*previous) : nullptr;
   json_t *newValue = SnapshotInfoToJson(s);
   WriteAuditLogWithJsonValues(AUDIT_OBJECTS, true, s.frozenBy, (session != nullptr) ? session->getWorkstation() : nullptr,
      (session != nullptr) ? session->getId() : 0, facility.getId(), oldValue, newValue, L"Annual snapshot [%u] of facility %s frozen for year %d (version %d)",
      s.id, facility.getName(), year, s.version);
   json_decref(oldValue);
   json_decref(newValue);

   if (previous != nullptr)
   {
      EventBuilder(EVENT_KPI_SNAPSHOT_SUPERSEDED, facility.getId())
         .param(L"facility", facility.getName())
         .param(L"year", year)
         .param(L"version", s.version)
         .param(L"snapshotId", s.id)
         .param(L"supersededSnapshotId", previous->id)
         .param(L"reason", s.reason)
         .post();
   }
   else
   {
      EventBuilder(EVENT_KPI_SNAPSHOT_FROZEN, facility.getId())
         .param(L"facility", facility.getName())
         .param(L"year", year)
         .param(L"version", s.version)
         .param(L"snapshotId", s.id)
         .post();
   }

   *id = s.id;
   return RCC_SUCCESS;
}

/**
 * Freeze first snapshot of every reporting year that is complete and has none: for each facility, years with
 * settled December 31. Year that cannot be frozen yet (it has days that are not settled) is tried again on
 * the next call. Existing snapshots are never superseded here.
 */
void FreezeDueKpiSnapshots()
{
   unique_ptr<SharedObjectArray<NetObj>> facilities = g_idxObjectById.getObjects(OBJECT_FACILITY);
   for(int i = 0; (i < facilities->size()) && !IsShutdownInProgress(); i++)
   {
      const Facility& facility = static_cast<const Facility&>(*facilities->get(i));
      std::vector<std::pair<int32_t, KpiDayState>> states;
      std::vector<KpiSnapshotInfo> snapshots;
      if (!ReadKpiDayStates(facility.getId(), &states) || !ReadKpiSnapshots(facility.getId(), &snapshots))
         continue;

      for(const std::pair<int32_t, KpiDayState>& d : states)
      {
         int32_t year = d.first / 10000;
         if ((d.first % 10000 != 1231) || (d.second != KpiDayState::SETTLED) || (FindLatestSnapshot(snapshots, year) != nullptr))
            continue;
         uint32_t id;
         uint32_t rcc = FreezeKpiSnapshot(facility, year, nullptr, nullptr, &id);
         if (rcc != RCC_SUCCESS)
            nxlog_debug_tag(DEBUG_TAG, 5, L"Facility %s [%u]: snapshot of year %d was not frozen (RCC %u)", facility.getName(), facility.getId(), year, rcc);
      }
   }
}

/**
 * Scheduled task handler: automatic freeze of annual snapshots
 */
void KpiSnapshotFreezeTask(const shared_ptr<ScheduledTaskParameters>& parameters)
{
   FreezeDueKpiSnapshots();
}
