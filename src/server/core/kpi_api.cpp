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
** File: kpi_api.cpp
**
**/

#include "nxcore.h"
#include <nxtask.h>
#include <algorithm>

/**
 * Get window of facility-local days from request parameters ("YYYY-MM-DD", nullptr or empty string for default).
 * Default last day is the day before current facility-local day, default first day is January 1 of the year of the
 * last day. Returns RCC_INVALID_ARGUMENT if a day is not valid, first day is after the last one, or window is longer
 * than KPI_MAX_DAYS_PER_REQUEST.
 */
uint32_t GetKpiDayRange(const Facility& facility, const char *from, const char *to, int32_t *dayFrom, int32_t *dayTo)
{
   if ((to != nullptr) && (*to != 0))
   {
      if (!ParseKpiDay(to, dayTo))
         return RCC_INVALID_ARGUMENT;
   }
   else
   {
      *dayTo = AddDaysToKpiDay(GetFacilityLocalDay(facility, time(nullptr)), -1);
   }

   if ((from != nullptr) && (*from != 0))
   {
      if (!ParseKpiDay(from, dayFrom))
         return RCC_INVALID_ARGUMENT;
   }
   else
   {
      *dayFrom = (*dayTo / 10000) * 10000 + 101;
   }

   if ((*dayFrom > *dayTo) || (AddDaysToKpiDay(*dayFrom, KPI_MAX_DAYS_PER_REQUEST) <= *dayTo))
      return RCC_INVALID_ARGUMENT;
   return RCC_SUCCESS;
}

/**
 * Get window of facility-local days from elements "from" and "to" of JSON document (may be null). Missing or null
 * element gives default day as in GetKpiDayRange, element of any type other than string is an error. Returns
 * RCC_INVALID_ARGUMENT with reason in errorText if window is not valid.
 */
uint32_t GetKpiDayRangeFromJson(const Facility& facility, json_t *request, int32_t *dayFrom, int32_t *dayTo, StringBuffer *errorText)
{
   json_t *from = json_object_get(request, "from");
   json_t *to = json_object_get(request, "to");
   if (((from == nullptr) || json_is_null(from) || json_is_string(from)) &&
       ((to == nullptr) || json_is_null(to) || json_is_string(to)) &&
       (GetKpiDayRange(facility, json_string_value(from), json_string_value(to), dayFrom, dayTo) == RCC_SUCCESS))
      return RCC_SUCCESS;

   if (errorText != nullptr)
      *errorText = L"Invalid window (days must be strings in format YYYY-MM-DD, first day not after the last one, 10 years at most)";
   return RCC_INVALID_ARGUMENT;
}

/**
 * Get window of facility-local days to compute or recompute from elements "from" and "to" of JSON document (may be null).
 * There are no default days: computation changes stored records, so both days must be given explicitly. Returns
 * RCC_INVALID_ARGUMENT with reason in errorText if window is not valid.
 */
uint32_t GetKpiComputationRangeFromJson(const Facility& facility, json_t *request, int32_t *dayFrom, int32_t *dayTo, StringBuffer *errorText)
{
   if ((json_object_get_string_utf8(request, "from", "")[0] == 0) || (json_object_get_string_utf8(request, "to", "")[0] == 0))
   {
      if (errorText != nullptr)
         *errorText = L"First and last day (\"from\" and \"to\") must be given as strings in format YYYY-MM-DD";
      return RCC_INVALID_ARGUMENT;
   }
   return GetKpiDayRangeFromJson(facility, request, dayFrom, dayTo, errorText);
}

/**
 * Get KPI engine status document of facility: state of the engine and state of annual snapshot of each reporting
 * year from the year of the first daily record to the current one
 */
uint32_t GetKpiStatusDocument(const Facility& facility, json_t **document)
{
   KpiEngineStatus status;
   std::vector<std::pair<int32_t, KpiDayState>> days;
   if (!GetKpiEngineStatus(facility, &status) || !ReadKpiDayStates(facility.getId(), &days))
      return RCC_DB_FAILURE;

   json_t *snapshots = json_array();
   if (!days.empty())
   {
      int32_t currentYear = GetFacilityLocalDay(facility, time(nullptr)) / 10000;
      for(int32_t year = std::max(days.front().first / 10000, currentYear - 50); year <= currentYear; year++)
      {
         KpiSnapshotStatus snapshotStatus;
         if (!GetKpiSnapshotStatus(facility, year, &snapshotStatus))
         {
            json_decref(snapshots);
            return RCC_DB_FAILURE;
         }
         json_array_append_new(snapshots, KpiSnapshotStatusToJson(year, snapshotStatus));
      }
   }

   *document = KpiEngineStatusToJson(status);
   json_object_set_new(*document, "facilityId", json_integer(facility.getId()));
   json_object_set_new(*document, "firstDay", !days.empty() ? KpiDayToJson(days.front().first) : json_null());
   json_object_set_new(*document, "snapshots", snapshots);
   return RCC_SUCCESS;
}

/**
 * Get daily records of facility for window of facility-local days, with or without diagnostics of each day
 */
uint32_t GetKpiDailyRecordsDocument(const Facility& facility, int32_t dayFrom, int32_t dayTo, bool diagnostics, json_t **document)
{
   std::vector<KpiDailyRecord> records;
   std::vector<std::pair<int32_t, ComputationDiagnostic>> dayDiagnostics;
   if (!ReadKpiDailyRecords(facility.getId(), dayFrom, dayTo, &records) ||
       (diagnostics && !ReadKpiDailyDiagnostics(facility.getId(), dayFrom, dayTo, &dayDiagnostics)))
      return RCC_DB_FAILURE;
   *document = KpiDailyRecordsToJson(records, diagnostics ? &dayDiagnostics : nullptr, nullptr);
   return RCC_SUCCESS;
}

/**
 * Derive KPI of facility for window of facility-local days under given definition set (set in force for the year of
 * the last day if ID is null or empty). Returns RCC_INVALID_ARGUMENT for unknown definition set and
 * RCC_INCOMPATIBLE_OPERATION if facility is in design on the last day or window lies before its entry into operation.
 */
uint32_t DeriveKpiWindowDocument(const Facility& facility, int32_t dayFrom, int32_t dayTo, const wchar_t *setId, json_t **document)
{
   const RegulatoryDefinitionSet *set = nullptr;
   if ((setId != nullptr) && (*setId != 0))
   {
      set = FindDefinitionSet(setId);
      if (set == nullptr)
         return RCC_INVALID_ARGUMENT;
   }

   int32_t start, clipDay;
   if (!GetKpiWindowStart(facility, dayFrom, dayTo, &start) || !GetFacilityClipDay(facility, dayTo, &clipDay))
      return RCC_DB_FAILURE;
   if (start == 0)
      return RCC_INCOMPATIBLE_OPERATION;

   KpiWindow window;
   if (!DeriveKpiWindow(facility, dayFrom, dayTo, set, &window))
      return RCC_DB_FAILURE;
   *document = KpiWindowToJson(window);
   json_object_set_new(*document, "facilityId", json_integer(facility.getId()));
   json_object_set_new(*document, "clipDay", KpiDayToJson(clipDay));
   return RCC_SUCCESS;
}

/**
 * Get gap map of facility for window of facility-local days as seen by given user. Returns RCC_INVALID_ARGUMENT if
 * the window starts in the future.
 */
uint32_t GetKpiGapMapDocument(const Facility& facility, int32_t dayFrom, int32_t dayTo, uint32_t userId, json_t **document)
{
   time_t from = GetFacilityLocalDayStart(facility, dayFrom);
   time_t lastDayStart = GetFacilityLocalDayStart(facility, dayTo);
   if ((from == static_cast<time_t>(-1)) || (lastDayStart == static_cast<time_t>(-1)) || (from >= time(nullptr)))
      return RCC_INVALID_ARGUMENT;

   // Window ends at the start of the day following the last one; local day is 23 to 25 hours long
   time_t to = GetFacilityLocalDayStart(facility, GetFacilityLocalDay(facility, lastDayStart + 36 * 3600));
   *document = BuildGapMap(facility, from, to, userId);
   return (*document != nullptr) ? RCC_SUCCESS : RCC_DB_FAILURE;
}

/**
 * Get KPI configuration document of facility: stored metering profile, facility declarations with history (with
 * flag of declarations in effect in a frozen reporting year), proxy declarations with history, sets of model parameters
 * for all computation providers with history (with flag of sets in force on current facility-local day), and current clip
 * day. Names of objects that given user cannot read are not included.
 */
uint32_t GetKpiConfigurationDocument(const Facility& facility, uint32_t userId, json_t **document)
{
   std::vector<MeteringProfileRecord> profile;
   std::vector<FacilityDeclaration> declarations;
   std::vector<ProxyDeclarationRecord> proxies;
   std::vector<ModelParameterSetRecord> parameterSets;
   int32_t today = GetFacilityLocalDay(facility, time(nullptr));
   int32_t clipDay;
   if (!LoadMeteringProfile(facility.getId(), &profile) || !LoadFacilityDeclarations(facility.getId(), &declarations) ||
       !LoadProxyDeclarations(facility.getId(), &proxies) || !LoadModelParameterSets(facility.getId(), &parameterSets) ||
       !GetFacilityClipDay(facility, today, &clipDay))
      return RCC_DB_FAILURE;

   json_t *profileJson = json_array();
   for(const MeteringProfileRecord& r : profile)
      json_array_append_new(profileJson, MeteringProfileRecordToJson(r));

   json_t *declarationsJson = json_array();
   for(const FacilityDeclaration& d : declarations)
   {
      bool frozen;
      if (!IsFacilityDeclarationFrozen(facility.getId(), d.key, d.effectiveFrom, &frozen))
      {
         json_decref(profileJson);
         json_decref(declarationsJson);
         return RCC_DB_FAILURE;
      }
      json_t *json = FacilityDeclarationToJson(d);
      json_object_set_new(json, "frozen", json_boolean(frozen));
      json_array_append_new(declarationsJson, json);
   }

   json_t *proxiesJson = json_array();
   for(const ProxyDeclarationRecord& p : proxies)
      json_array_append_new(proxiesJson, ProxyDeclarationToJson(p));

   json_t *parameterSetsJson = json_array();
   for(const ModelParameterSetRecord& r : parameterSets)
   {
      std::vector<const ModelParameterSetRecord*> inForce = GetModelParameterSetsInForce(parameterSets, r.providerId, today);
      json_t *json = ModelParameterSetToJson(r, userId);
      json_object_set_new(json, "inForce", json_boolean(std::find(inForce.begin(), inForce.end(), &r) != inForce.end()));
      json_array_append_new(parameterSetsJson, json);
   }

   *document = json_object();
   json_object_set_new(*document, "facilityId", json_integer(facility.getId()));
   json_object_set_new(*document, "profile", profileJson);
   json_object_set_new(*document, "declarations", declarationsJson);
   json_object_set_new(*document, "proxies", proxiesJson);
   json_object_set_new(*document, "modelParameterSets", parameterSetsJson);
   json_object_set_new(*document, "inDesign", json_boolean(clipDay == -1));
   json_object_set_new(*document, "clipDay", KpiDayToJson(clipDay));
   return RCC_SUCCESS;
}

/**
 * Set reason of failed computation request
 */
static void SetComputationErrorText(uint32_t rcc, StringBuffer *errorText)
{
   if (rcc == RCC_INTERNAL_ERROR)
      SetKpiErrorText(errorText, L"Computation provider could not compute a day; days before it are computed");
   else if (rcc == RCC_INCOMPATIBLE_OPERATION)
      SetKpiErrorText(errorText, L"KPI engine does not process the facility");
   else if (rcc == RCC_OPERATION_IN_PROGRESS)
      SetKpiErrorText(errorText, L"Computation of daily KPI records is already running for the facility");
}

/**
 * Check that KPI engine can process given facility
 */
static uint32_t CheckEngineState(const Facility& facility, StringBuffer *errorText)
{
   KpiEngineStatus status;
   if (!GetKpiEngineStatus(facility, &status))
      return RCC_DB_FAILURE;
   if (status.skipReason != KpiSkipReason::NONE)
   {
      if (errorText != nullptr)
      {
         *errorText = L"KPI engine does not process the facility (";
         errorText->append(KpiSkipReasonName(status.skipReason));
         errorText->append(L")");
      }
      return RCC_INCOMPATIBLE_OPERATION;
   }
   return RCC_SUCCESS;
}

/**
 * Run computation of given range of days, synchronously for windows of up to KPI_MAX_DAYS_PER_CYCLE days and as
 * background task otherwise. Background tasks for the same facility are executed one after another. Document has ID of the background task (null for synchronous run) and, for
 * synchronous computation of missing days, number of computed days.
 */
static uint32_t RunKpiComputation(const shared_ptr<Facility>& facility, int32_t dayFrom, int32_t dayTo, const wchar_t *reason,
      const GenericClientSession *session, json_t **document, StringBuffer *errorText)
{
   uint32_t rcc = CheckEngineState(*facility, errorText);
   if (rcc != RCC_SUCCESS)
      return rcc;

   bool recompute = (reason != nullptr);
   if (AddDaysToKpiDay(dayFrom, KPI_MAX_DAYS_PER_CYCLE) > dayTo)
   {
      int32_t computedDays = 0;
      rcc = recompute ? RecomputeKpiDays(*facility, dayFrom, dayTo, reason, session) : ComputeKpiDays(*facility, dayFrom, dayTo, &computedDays);
      if (rcc != RCC_SUCCESS)
      {
         SetComputationErrorText(rcc, errorText);
         return rcc;
      }
      *document = json_object();
      json_object_set_new(*document, "taskId", json_null());
      if (!recompute)
         json_object_set_new(*document, "computedDays", json_integer(computedDays));
      return RCC_SUCCESS;
   }

   shared_ptr<DetachedClientSession> taskSession = make_shared<DetachedClientSession>(session);
   shared_ptr<StringBuffer> taskReason = recompute ? make_shared<StringBuffer>(reason) : shared_ptr<StringBuffer>();
   StringBuffer description(recompute ? L"Recompute KPI days of facility " : L"Compute missing KPI days of facility ");
   description.append(facility->getName());
   wchar_t key[64];
   nx_swprintf(key, 64, L"kpi-computation-%u", facility->getId());
   shared_ptr<BackgroundTask> task = CreateSerializedBackgroundTask(g_mainThreadPool, key,
      [facility, dayFrom, dayTo, taskSession, taskReason] (BackgroundTask *task) -> bool
      {
         int32_t computedDays;
         uint32_t rcc = (taskReason != nullptr) ? RecomputeKpiDays(*facility, dayFrom, dayTo, *taskReason, taskSession.get()) :
               ComputeKpiDays(*facility, dayFrom, dayTo, &computedDays);
         if (rcc == RCC_OPERATION_CANCELLED)
            return task->failure(L"KPI computation interrupted by server shutdown");
         if (rcc == RCC_OPERATION_IN_PROGRESS)
            return task->failure(L"Another KPI computation is running for the facility");
         if (rcc != RCC_SUCCESS)
            return task->failure(L"KPI computation failed (RCC %u)", rcc);
         return true;
      }, description, (session != nullptr) ? session->getUserId() : 0, facility->getId());

   *document = json_object();
   json_object_set_new(*document, "taskId", json_integer(task->getId()));
   return RCC_SUCCESS;
}

/**
 * Compute days of facility that have no records (see ComputeKpiDays)
 */
uint32_t StartKpiComputation(const shared_ptr<Facility>& facility, int32_t dayFrom, int32_t dayTo, const GenericClientSession *session,
      json_t **document, StringBuffer *errorText)
{
   return RunKpiComputation(facility, dayFrom, dayTo, nullptr, session, document, errorText);
}

/**
 * Recompute days of facility (see RecomputeKpiDays). Reason is mandatory.
 */
uint32_t StartKpiRecomputation(const shared_ptr<Facility>& facility, int32_t dayFrom, int32_t dayTo, const wchar_t *reason,
      const GenericClientSession *session, json_t **document, StringBuffer *errorText)
{
   StringBuffer trimmedReason(CHECK_NULL_EX(reason));
   trimmedReason.trim();
   if (trimmedReason.isEmpty())
   {
      SetKpiErrorText(errorText, L"Reason is mandatory");
      return RCC_INVALID_ARGUMENT;
   }
   return RunKpiComputation(facility, dayFrom, dayTo, trimmedReason, session, document, errorText);
}

/**
 * Set metering profile record of given slot from JSON request (see MeteringProfileRecordFromJson)
 */
uint32_t SetKpiProfileRecordFromJson(const Facility& facility, const wchar_t *slotTag, json_t *request, const GenericClientSession *session, StringBuffer *errorText)
{
   MeteringProfileRecord record;
   uint32_t rcc = MeteringProfileRecordFromJson(request, slotTag, &record, errorText);
   return (rcc == RCC_SUCCESS) ? SetMeteringProfileRecord(facility, record, session, errorText) : rcc;
}

/**
 * Set facility declaration from JSON request {"key", "effectiveFrom", "value"}. Declaration without effective day is
 * effective from the current facility-local day.
 */
uint32_t SetKpiDeclarationFromJson(const Facility& facility, json_t *request, const GenericClientSession *session, StringBuffer *errorText)
{
   String key = json_object_get_string(request, "key", L"");
   String value = json_object_get_string(request, "value", L"");
   int32_t effectiveFrom;
   json_t *day = json_object_get(request, "effectiveFrom");
   if ((day == nullptr) || json_is_null(day))
   {
      effectiveFrom = GetFacilityLocalDay(facility, time(nullptr));
   }
   else if (!KpiDayFromJson(request, "effectiveFrom", &effectiveFrom))
   {
      SetKpiErrorText(errorText, L"Effective day is not a valid day (YYYY-MM-DD)");
      return RCC_INVALID_ARGUMENT;
   }
   return SetFacilityDeclaration(facility, key, effectiveFrom, value, session, errorText);
}

/**
 * Add proxy declaration from JSON request (see ProxyDeclarationFromJson)
 */
uint32_t AddKpiProxyFromJson(const Facility& facility, json_t *request, const GenericClientSession *session, uint32_t *id, StringBuffer *errorText)
{
   ProxyDeclarationRecord r;
   uint32_t rcc = ProxyDeclarationFromJson(request, &r, errorText);
   if (rcc != RCC_SUCCESS)
      return rcc;
   return AddProxyDeclaration(facility, r.slotTag, r.kind, r.dailyQuantity, r.validFrom, r.validTo, r.justification, session, id, errorText);
}

/**
 * Supersede proxy declaration with content from JSON request (see ProxyDeclarationFromJson; slot and kind are kept)
 */
uint32_t SupersedeKpiProxyFromJson(const Facility& facility, uint32_t id, json_t *request, const GenericClientSession *session, uint32_t *newId, StringBuffer *errorText)
{
   ProxyDeclarationRecord r;
   uint32_t rcc = ProxyDeclarationFromJson(request, &r, errorText);
   if (rcc != RCC_SUCCESS)
      return rcc;
   return SupersedeProxyDeclaration(facility, id, r.dailyQuantity, r.validFrom, r.validTo, r.justification, session, newId, errorText);
}

/**
 * End proxy declaration on last day given in JSON request {"lastDay"}
 */
uint32_t EndKpiProxyFromJson(const Facility& facility, uint32_t id, json_t *request, const GenericClientSession *session, uint32_t *newId, StringBuffer *errorText)
{
   int32_t lastDay;
   if (!KpiDayFromJson(request, "lastDay", &lastDay))
   {
      SetKpiErrorText(errorText, L"Last day is missing or is not a valid day (YYYY-MM-DD)");
      return RCC_INVALID_ARGUMENT;
   }
   return EndProxyDeclaration(facility, id, lastDay, session, newId, errorText);
}

/**
 * Add set of model parameters from JSON request (see ModelParameterSetFromJson). Set without values ends the one in force.
 */
uint32_t AddKpiModelParameterSetFromJson(const Facility& facility, json_t *request, const GenericClientSession *session, uint32_t *id, StringBuffer *errorText)
{
   ModelParameterSetRecord r;
   uint32_t rcc = ModelParameterSetFromJson(request, &r, errorText);
   if (rcc != RCC_SUCCESS)
      return rcc;
   if (r.providerId[0] == 0)
   {
      SetKpiErrorText(errorText, L"Computation provider ID is missing");
      return RCC_INVALID_ARGUMENT;
   }
   return AddModelParameterSet(facility, r.providerId, r.objectId, r.effectiveFrom, r.values, r.justification, session, id, errorText);
}

/**
 * Supersede set of model parameters with content from JSON request (see ModelParameterSetFromJson; provider and object
 * are kept)
 */
uint32_t SupersedeKpiModelParameterSetFromJson(const Facility& facility, uint32_t id, json_t *request, const GenericClientSession *session, uint32_t *newId, StringBuffer *errorText)
{
   ModelParameterSetRecord r;
   uint32_t rcc = ModelParameterSetFromJson(request, &r, errorText);
   if (rcc != RCC_SUCCESS)
      return rcc;
   return SupersedeModelParameterSet(facility, id, r.effectiveFrom, r.values, r.justification, session, newId, errorText);
}

/**
 * Get energy attribute ledger document of facility: every entry (current and superseded) with covered period
 * overlapping given range of reporting years (0 for no limit), ordered by ID
 */
uint32_t GetKpiLedgerDocument(const Facility& facility, int32_t yearFrom, int32_t yearTo, json_t **document)
{
   std::vector<LedgerEntry> entries;
   if (!LoadKpiLedgerEntries(facility.getId(), &entries))
      return RCC_DB_FAILURE;

   json_t *list = json_array();
   for(const LedgerEntry& e : entries)
   {
      if (((yearFrom != 0) && (e.periodTo / 10000 < yearFrom)) || ((yearTo != 0) && (e.periodFrom / 10000 > yearTo)))
         continue;
      json_array_append_new(list, LedgerEntryToJson(e));
   }
   *document = json_object();
   json_object_set_new(*document, "facilityId", json_integer(facility.getId()));
   json_object_set_new(*document, "entries", list);
   return RCC_SUCCESS;
}

/**
 * Qualify current energy attribute ledger entries of facility for reporting year under given definition set (set in
 * force for the year if ID is null or empty): contribution of each entry covering days of the year in operation
 * (volume qualifying in the year and volume counted for days in operation), and qualifying volumes counted for days in
 * operation by regulatory quantity. Days in operation are null and contributions empty if the facility is not in
 * operation in the year. Returns RCC_INVALID_ARGUMENT for invalid year or unknown definition set.
 */
uint32_t QualifyKpiLedger(const Facility& facility, int32_t year, const wchar_t *setId, json_t **document)
{
   if ((year < 1900) || (year > 9999))
      return RCC_INVALID_ARGUMENT;
   const RegulatoryDefinitionSet *set = ((setId != nullptr) && (*setId != 0)) ? FindDefinitionSet(setId) : DefaultDefinitionSet(year);
   if (set == nullptr)
      return RCC_INVALID_ARGUMENT;

   // Only days in operation count, as in window derivation and annual snapshot
   int32_t start;
   if (!GetKpiWindowStart(facility, year * 10000 + 101, year * 10000 + 1231, &start))
      return RCC_DB_FAILURE;
   LedgerTotals totals;
   std::vector<LedgerContribution> contributions;
   if ((start != 0) && !ReadKpiLedgerContributions(facility.getId(), start, year * 10000 + 1231, *set, &totals, &contributions))
      return RCC_DB_FAILURE;

   json_t *volumes = json_object();
   json_object_set_new(volumes, "ERES_PPA", json_real(totals.eresPpa));
   json_object_set_new(volumes, "ERES_PPA_NC", json_real(totals.eresPpaNc));
   json_object_set_new(volumes, "ERES_GOO", json_real(totals.eresGoo));
   json_object_set_new(volumes, "ERES_GOO_NC", json_real(totals.eresGooNc));
   json_object_set_new(volumes, "ENUC_PPA", json_real(totals.enucPpa));
   json_object_set_new(volumes, "ENUC_PPA_NC", json_real(totals.enucPpaNc));
   json_object_set_new(volumes, "ENUC_GOO", json_real(totals.enucGoo));
   json_object_set_new(volumes, "ENUC_GOO_NC", json_real(totals.enucGooNc));
   json_object_set_new(volumes, "ERES_OS_ADJ", json_real(totals.osAdjRes));
   json_object_set_new(volumes, "ENUC_OS_ADJ", json_real(totals.osAdjNuc));

   *document = json_object();
   json_object_set_new(*document, "facilityId", json_integer(facility.getId()));
   json_object_set_new(*document, "year", json_integer(year));
   json_object_set_new(*document, "dayFrom", KpiDayToJson(start));
   json_object_set_new(*document, "dayTo", (start != 0) ? KpiDayToJson(year * 10000 + 1231) : json_null());
   json_object_set_new(*document, "setId", json_string_w(set->id()));
   json_object_set_new(*document, "setVersion", json_string_w(set->version()));
   json_object_set_new(*document, "contributions", LedgerContributionsToJson(contributions));
   json_object_set_new(*document, "volumes", volumes);
   return RCC_SUCCESS;
}

/**
 * Add energy attribute ledger entry from JSON request (see LedgerEntryFromJson)
 */
uint32_t AddKpiLedgerEntryFromJson(const Facility& facility, json_t *request, const GenericClientSession *session, uint32_t *id, StringBuffer *errorText)
{
   LedgerEntry e;
   uint32_t rcc = LedgerEntryFromJson(request, &e, errorText);
   return (rcc == RCC_SUCCESS) ? AddKpiLedgerEntry(facility, e, session, id, errorText) : rcc;
}

/**
 * Supersede energy attribute ledger entry with content from JSON request (see LedgerEntryFromJson)
 */
uint32_t SupersedeKpiLedgerEntryFromJson(const Facility& facility, uint32_t id, json_t *request, const GenericClientSession *session, uint32_t *newId, StringBuffer *errorText)
{
   LedgerEntry e;
   uint32_t rcc = LedgerEntryFromJson(request, &e, errorText);
   return (rcc == RCC_SUCCESS) ? SupersedeKpiLedgerEntry(facility, id, e, session, newId, errorText) : rcc;
}

/**
 * Get annual snapshots document of facility: headers of all snapshots (every version) ordered by reporting year and
 * version, and state of annual snapshot of each reporting year from the year of the first daily record to the current one
 */
uint32_t GetKpiSnapshotsDocument(const Facility& facility, json_t **document)
{
   std::vector<KpiSnapshotInfo> snapshots;
   if (!ReadKpiSnapshots(facility.getId(), &snapshots))
      return RCC_DB_FAILURE;

   json_t *status;
   uint32_t rcc = GetKpiStatusDocument(facility, &status);
   if (rcc != RCC_SUCCESS)
      return rcc;

   json_t *list = json_array();
   for(const KpiSnapshotInfo& s : snapshots)
      json_array_append_new(list, KpiSnapshotInfoToJson(s));

   *document = json_object();
   json_object_set_new(*document, "facilityId", json_integer(facility.getId()));
   json_object_set_new(*document, "snapshots", list);
   json_object_set_new(*document, "years", json_incref(json_object_get(status, "snapshots")));
   json_decref(status);
   return RCC_SUCCESS;
}

/**
 * Get annual snapshot of facility: header as JSON document and content exactly as stored (UTF-8 JSON text, to be
 * freed by caller). Returns RCC_INVALID_ARGUMENT if facility has no snapshot with given ID.
 */
uint32_t GetKpiSnapshot(const Facility& facility, uint32_t id, json_t **header, char **content)
{
   KpiSnapshotInfo info;
   if (!ReadKpiSnapshot(id, &info, content))
   {
      // ReadKpiSnapshot does not distinguish missing snapshot from database failure
      return RCC_INVALID_ARGUMENT;
   }
   if (info.facilityId != facility.getId())
   {
      MemFreeAndNull(*content);
      return RCC_INVALID_ARGUMENT;
   }
   *header = KpiSnapshotInfoToJson(info);
   return RCC_SUCCESS;
}
