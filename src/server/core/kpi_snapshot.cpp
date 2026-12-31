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
#define SNAPSHOT_FORMAT 4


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
         json_object_set_new(json, "coverageLevel", json_real(DBGetFieldDouble(hResult, i, 6)));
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
   std::vector<ModelParameterSetRecord> parameterSets;
   if (!ReadKpiDailyRecords(facility.getId(), window.dayFrom, window.dayTo, &records) ||
       !ReadKpiDailyDiagnostics(facility.getId(), window.dayFrom, window.dayTo, &diagnostics) ||
       !LoadFacilityDeclarations(facility.getId(), &declarations) ||
       !LoadProxyDeclarations(facility.getId(), &proxies) ||
       !LoadModelParameterSets(facility.getId(), &parameterSets))
      return nullptr;

   std::set<uint32_t> methodIds;
   json_t *days = KpiDailyRecordsToJson(records, &diagnostics, &methodIds);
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

   json_object_set_new(root, "window", KpiWindowToJson(window));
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
      json_array_append_new(profile, MeteringProfileEntryToJson(e));
   json_object_set_new(root, "profile", profile);
   json_object_set_new(root, "profileAsOf", json_time_string(frozenAt));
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
      json_array_append_new(list, FacilityDeclarationToJson(d));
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
      json_array_append_new(list, ProxyDeclarationToJson(p));
   }
   json_object_set_new(root, "proxyDeclarations", list);

   // Sets of model parameters effective before the end of the window. Superseded and replaced ones are included, because
   // a settled day may have been computed before the record that supersedes or replaces them was made
   list = json_array();
   for(const ModelParameterSetRecord& r : parameterSets)
   {
      if (r.effectiveFrom <= window.dayTo)
         json_array_append_new(list, ModelParameterSetToJson(r));
   }
   json_object_set_new(root, "modelParameterSets", list);
   return root;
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
 * latest one, and reason is mandatory. Session can be null for requests made by the system or from the local server console.
 * Returns RCC and ID of the new snapshot; RCC_INCOMPATIBLE_OPERATION if the year cannot be frozen,
 * RCC_OPERATION_IN_PROGRESS if computation for the facility is running, RCC_INVALID_ARGUMENT if year is not valid or
 * reason is missing or too long.
 */
uint32_t FreezeKpiSnapshot(const Facility& facility, int32_t year, const wchar_t *reason, const GenericClientSession *session, uint32_t *id, StringBuffer *errorText)
{
   StringBuffer trimmedReason((reason != nullptr) ? reason : L"");
   trimmedReason.trim();
   if ((year < 1900) || (year > 9999))
   {
      SetKpiErrorText(errorText, L"Invalid reporting year");
      return RCC_INVALID_ARGUMENT;
   }
   if (trimmedReason.length() > 1023)
   {
      SetKpiErrorText(errorText, L"Reason is too long (at most 1023 characters)");
      return RCC_INVALID_ARGUMENT;
   }

   // Year is not read in the middle of computation, versions are allocated one at a time, and declarations
   // cannot be replaced until the snapshot is stored
   KpiComputationLock computationLock(facility, KPI_COMPUTATION_LOCK_TIMEOUT);
   if (!computationLock.isAcquired())
   {
      SetKpiErrorText(errorText, L"Computation of daily KPI records is running for the facility");
      return RCC_OPERATION_IN_PROGRESS;
   }
   LockGuard snapshotLockGuard(g_kpiSnapshotLock);

   int32_t unsettledDay;
   std::vector<KpiSnapshotInfo> snapshots;
   if (!FindFirstUnsettledDay(facility, year, &unsettledDay) || !ReadKpiSnapshots(facility.getId(), &snapshots))
      return RCC_DB_FAILURE;
   if (unsettledDay != 0)
   {
      if (errorText != nullptr)
      {
         if (unsettledDay > 0)
            errorText->appendFormattedString(L"Year cannot be frozen: day %04d-%02d-%02d has no settled records", unsettledDay / 10000, (unsettledDay / 100) % 100, unsettledDay % 100);
         else
            *errorText = L"Year cannot be frozen: facility is in design or not in operation in that year";
      }
      nxlog_debug_tag(DEBUG_TAG, 5, L"Facility %s [%u]: year %d cannot be frozen (%s %d)", facility.getName(), facility.getId(), year,
         (unsettledDay > 0) ? L"first unsettled day is" : L"facility is not in operation, code", unsettledDay);
      return RCC_INCOMPATIBLE_OPERATION;
   }

   const KpiSnapshotInfo *previous = FindLatestSnapshot(snapshots, year);
   if ((previous != nullptr) && trimmedReason.isEmpty())
   {
      SetKpiErrorText(errorText, L"Reason is required to supersede existing snapshot");
      return RCC_INVALID_ARGUMENT;
   }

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

   json_t *oldValue = (previous != nullptr) ? KpiSnapshotInfoToJson(*previous) : nullptr;
   json_t *newValue = KpiSnapshotInfoToJson(s);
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
