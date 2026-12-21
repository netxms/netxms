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
** File: kpi_ledger.cpp
**
**/

#include "nxcore.h"
#include <cmath>
#include <algorithm>

#define DEBUG_TAG L"kpi.ledger"

/**
 * Lock for allocation of ledger entry IDs
 */
static Mutex s_ledgerLock(MutexType::FAST);

#define LEDGER_ENTRY_COLUMNS L"id,facility_id,kind,energy_type,quantity,period_from,period_to,asset_commissioned,production_from,production_to,external_ref,justification,created_by,created_at,superseded_by"

/**
 * Read ledger entry from query result
 */
static void ReadLedgerEntry(DB_RESULT hResult, int row, LedgerEntry *e)
{
   wchar_t code[2];
   e->id = DBGetFieldULong(hResult, row, 0);
   e->facilityId = DBGetFieldULong(hResult, row, 1);
   DBGetField(hResult, row, 2, code, 2);
   e->kind = static_cast<LedgerEntryKind>(code[0]);
   DBGetField(hResult, row, 3, code, 2);
   e->energyType = static_cast<LedgerEnergyType>(code[0]);
   e->quantity = DBGetFieldDouble(hResult, row, 4);
   e->periodFrom = DBGetFieldLong(hResult, row, 5);
   e->periodTo = DBGetFieldLong(hResult, row, 6);
   e->assetCommissioned = DBGetFieldLong(hResult, row, 7);
   e->productionFrom = DBGetFieldLong(hResult, row, 8);
   e->productionTo = DBGetFieldLong(hResult, row, 9);
   DBGetField(hResult, row, 10, e->externalRef, 128);
   DBGetField(hResult, row, 11, e->justification, 1024);
   e->createdBy = DBGetFieldULong(hResult, row, 12);
   e->createdAt = static_cast<time_t>(DBGetFieldInt64(hResult, row, 13));
   e->supersededBy = DBGetFieldULong(hResult, row, 14);
}

/**
 * Read ledger entries selected by given condition, ordered by ID. Returns false on database failure.
 */
static bool SelectLedgerEntries(const wchar_t *condition, std::vector<LedgerEntry> *entries)
{
   entries->clear();

   wchar_t query[512];
   nx_swprintf(query, 512, L"SELECT " LEDGER_ENTRY_COLUMNS L" FROM kpi_ledger_entries WHERE %s ORDER BY id", condition);

   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
   DB_RESULT hResult = DBSelect(hdb, query);
   bool success = (hResult != nullptr);
   if (success)
   {
      int count = DBGetNumRows(hResult);
      for(int i = 0; i < count; i++)
      {
         LedgerEntry e;
         ReadLedgerEntry(hResult, i, &e);
         entries->push_back(e);
      }
      DBFreeResult(hResult);
   }
   DBConnectionPoolReleaseConnection(hdb);
   return success;
}

/**
 * Load all ledger entries of given facility (superseded ones included), ordered by ID. Returns false on database failure.
 */
bool LoadKpiLedgerEntries(uint32_t facilityId, std::vector<LedgerEntry> *entries)
{
   wchar_t condition[64];
   nx_swprintf(condition, 64, L"facility_id=%u", facilityId);
   return SelectLedgerEntries(condition, entries);
}

/**
 * Read current ledger entries of given facility with covered period that overlaps given range of facility-local
 * days (YYYYMMDD, inclusive), ordered by ID. Returns false on database failure.
 */
bool ReadKpiLedgerEntries(uint32_t facilityId, int32_t dayFrom, int32_t dayTo, std::vector<LedgerEntry> *entries)
{
   wchar_t condition[128];
   nx_swprintf(condition, 128, L"facility_id=%u AND superseded_by=0 AND period_from<=%d AND period_to>=%d", facilityId, dayTo, dayFrom);
   return SelectLedgerEntries(condition, entries);
}

/**
 * Check day (YYYYMMDD)
 */
static inline bool IsValidDay(int32_t day)
{
   int32_t number;
   return GetKpiDayNumber(day, &number);
}

/**
 * Validate content of new ledger entry and trim its texts
 */
static bool ValidateLedgerEntry(LedgerEntry *e)
{
   if ((e->kind != LedgerEntryKind::PPA) && (e->kind != LedgerEntryKind::GOO) && (e->kind != LedgerEntryKind::OS_ADJ))
      return false;
   if ((e->energyType != LedgerEnergyType::RENEWABLE) && (e->energyType != LedgerEnergyType::NUCLEAR))
      return false;
   if (!std::isfinite(e->quantity) || (e->quantity < 0))
      return false;
   if (!IsValidDay(e->periodFrom) || !IsValidDay(e->periodTo) || (e->periodTo < e->periodFrom))
      return false;
   if ((e->assetCommissioned != 0) && (!IsValidDay(e->assetCommissioned) || (e->kind == LedgerEntryKind::OS_ADJ)))
      return false;
   if ((e->productionFrom != 0) || (e->productionTo != 0))
   {
      if ((e->kind != LedgerEntryKind::GOO) || !IsValidDay(e->productionFrom) || !IsValidDay(e->productionTo) || (e->productionTo < e->productionFrom))
         return false;
   }

   TrimW(e->externalRef);
   TrimW(e->justification);
   return e->justification[0] != 0;
}

/**
 * Create JSON document from ledger entry (for audit log and annual snapshots)
 */
json_t *LedgerEntryToJson(const LedgerEntry& e)
{
   json_t *json = json_object();
   json_object_set_new(json, "id", json_integer(e.id));
   json_object_set_new(json, "kind", json_string_t(LedgerEntryKindName(e.kind)));
   json_object_set_new(json, "energyType", json_string((e.energyType == LedgerEnergyType::NUCLEAR) ? "NUCLEAR" : "RENEWABLE"));
   json_object_set_new(json, "quantity", json_real(e.quantity));
   json_object_set_new(json, "periodFrom", json_integer(e.periodFrom));
   json_object_set_new(json, "periodTo", json_integer(e.periodTo));
   json_object_set_new(json, "assetCommissioned", json_integer(e.assetCommissioned));
   json_object_set_new(json, "productionFrom", json_integer(e.productionFrom));
   json_object_set_new(json, "productionTo", json_integer(e.productionTo));
   json_object_set_new(json, "externalRef", json_string_t(e.externalRef));
   json_object_set_new(json, "justification", json_string_t(e.justification));
   json_object_set_new(json, "createdBy", json_integer(e.createdBy));
   json_object_set_new(json, "createdAt", json_integer(static_cast<int64_t>(e.createdAt)));
   return json;
}

/**
 * Create JSON array from contributions of ledger entries to a window
 */
json_t *LedgerContributionsToJson(const std::vector<LedgerContribution>& contributions)
{
   json_t *array = json_array();
   for(const LedgerContribution& c : contributions)
   {
      json_t *json = json_object();
      json_object_set_new(json, "entry", LedgerEntryToJson(c.entry));
      json_object_set_new(json, "reportYear", json_integer(c.reportYear));
      json_object_set_new(json, "qualifies", json_boolean(c.qualification.quantity != -1));
      json_object_set_new(json, "quantity", (c.qualification.quantity != -1) ? json_string_t(RegQuantityName(static_cast<RegQuantity>(c.qualification.quantity))) : json_null());
      json_object_set_new(json, "newCapacity", json_boolean(c.qualification.newCapacity));
      json_object_set_new(json, "volume", json_real(c.qualification.volume));
      json_object_set_new(json, "reason", json_string_t(LedgerReasonName(c.qualification.reason)));
      json_object_set_new(json, "reasonCode", json_integer(static_cast<int>(c.qualification.reason)));
      json_object_set_new(json, "windowVolume", json_real(c.windowVolume));
      json_array_append_new(array, json);
   }
   return array;
}

/**
 * Store new ledger entry with newly allocated ID. If ID of superseded entry is given, that entry is marked as
 * superseded by the new one in the same transaction; it must still be current at that moment.
 * Returns RCC; RCC_INVALID_ARGUMENT if entry to supersede is not current.
 */
static uint32_t StoreLedgerEntry(LedgerEntry *e, uint32_t supersededId)
{
   LockGuard lockGuard(s_ledgerLock);

   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
   uint32_t rcc = RCC_DB_FAILURE;
   DB_RESULT hResult = DBSelect(hdb, L"SELECT max(id) FROM kpi_ledger_entries");
   if (hResult != nullptr)
   {
      e->id = DBGetFieldULong(hResult, 0, 0) + 1;
      DBFreeResult(hResult);

      if (DBBegin(hdb))
      {
         bool success = false;
         DB_STATEMENT hStmt = DBPrepare(hdb, L"INSERT INTO kpi_ledger_entries (" LEDGER_ENTRY_COLUMNS L") VALUES (?,?,?,?,?,?,?,?,?,?,?,?,?,?,0)");
         if (hStmt != nullptr)
         {
            wchar_t kind[2] = { static_cast<wchar_t>(e->kind), 0 };
            wchar_t energyType[2] = { static_cast<wchar_t>(e->energyType), 0 };
            DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, e->id);
            DBBind(hStmt, 2, DB_SQLTYPE_INTEGER, e->facilityId);
            DBBind(hStmt, 3, DB_SQLTYPE_VARCHAR, kind, DB_BIND_STATIC);
            DBBind(hStmt, 4, DB_SQLTYPE_VARCHAR, energyType, DB_BIND_STATIC);
            DBBind(hStmt, 5, DB_SQLTYPE_DOUBLE, e->quantity);
            DBBind(hStmt, 6, DB_SQLTYPE_INTEGER, e->periodFrom);
            DBBind(hStmt, 7, DB_SQLTYPE_INTEGER, e->periodTo);
            DBBind(hStmt, 8, DB_SQLTYPE_INTEGER, e->assetCommissioned);
            DBBind(hStmt, 9, DB_SQLTYPE_INTEGER, e->productionFrom);
            DBBind(hStmt, 10, DB_SQLTYPE_INTEGER, e->productionTo);
            DBBind(hStmt, 11, DB_SQLTYPE_VARCHAR, e->externalRef, DB_BIND_STATIC);
            DBBind(hStmt, 12, DB_SQLTYPE_VARCHAR, e->justification, DB_BIND_STATIC);
            DBBind(hStmt, 13, DB_SQLTYPE_INTEGER, e->createdBy);
            DBBind(hStmt, 14, DB_SQLTYPE_BIGINT, static_cast<int64_t>(e->createdAt));
            success = DBExecute(hStmt);
            DBFreeStatement(hStmt);
         }

         bool stale = false;
         if (success && (supersededId != 0))
         {
            // Guarded by current state, so that an entry is never superseded twice
            success = false;
            hStmt = DBPrepare(hdb, L"UPDATE kpi_ledger_entries SET superseded_by=? WHERE id=? AND superseded_by=0");
            if (hStmt != nullptr)
            {
               DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, e->id);
               DBBind(hStmt, 2, DB_SQLTYPE_INTEGER, supersededId);
               success = DBExecute(hStmt);
               DBFreeStatement(hStmt);
            }
            if (success)
            {
               wchar_t query[128];
               nx_swprintf(query, 128, L"SELECT superseded_by FROM kpi_ledger_entries WHERE id=%u", supersededId);
               success = false;
               hResult = DBSelect(hdb, query);
               if (hResult != nullptr)
               {
                  success = true;
                  stale = (DBGetNumRows(hResult) == 0) || (DBGetFieldULong(hResult, 0, 0) != e->id);
                  DBFreeResult(hResult);
               }
            }
         }

         if (success && !stale)
         {
            if (DBCommit(hdb))
               rcc = RCC_SUCCESS;
         }
         else
         {
            DBRollback(hdb);
            if (success)
               rcc = RCC_INVALID_ARGUMENT;
         }
      }
   }
   DBConnectionPoolReleaseConnection(hdb);
   return rcc;
}

/**
 * Write audit record for new ledger entry. Takes ownership of JSON documents.
 */
static void AuditLedgerEntry(const NetObj& facility, ClientSession *session, json_t *oldValue, json_t *newValue, const wchar_t *action, uint32_t id)
{
   WriteAuditLogWithJsonValues(AUDIT_OBJECTS, true, (session != nullptr) ? session->getUserId() : 0, (session != nullptr) ? session->getWorkstation() : nullptr,
      (session != nullptr) ? session->getId() : 0, facility.getId(), oldValue, newValue, L"Energy attribute ledger entry [%u] of facility %s %s", id, facility.getName(), action);
   json_decref(oldValue);
   json_decref(newValue);
}

/**
 * Add entry to energy attribute ledger of given facility. ID, facility, creation data and superseded state of given
 * entry are ignored. Ledger is append only: an entry is corrected or withdrawn (quantity 0) by superseding it.
 * Session can be null for changes made by the system or from server console. Returns RCC and ID of the new entry.
 */
uint32_t AddKpiLedgerEntry(const Facility& facility, const LedgerEntry& entry, ClientSession *session, uint32_t *id)
{
   LedgerEntry e = entry;
   e.facilityId = facility.getId();
   e.createdBy = (session != nullptr) ? session->getUserId() : 0;
   e.createdAt = time(nullptr);
   e.supersededBy = 0;
   if (!ValidateLedgerEntry(&e))
      return RCC_INVALID_ARGUMENT;

   uint32_t rcc = StoreLedgerEntry(&e, 0);
   if (rcc != RCC_SUCCESS)
      return rcc;

   nxlog_debug_tag(DEBUG_TAG, 4, L"Facility %s [%u]: ledger entry [%u] added", facility.getName(), facility.getId(), e.id);
   AuditLedgerEntry(facility, session, nullptr, LedgerEntryToJson(e), L"added", e.id);
   *id = e.id;
   return RCC_SUCCESS;
}

/**
 * Supersede current ledger entry with a new one for the same facility. ID, facility, creation data and superseded
 * state of given entry are ignored. Returns RCC and ID of the new entry; RCC_INVALID_ARGUMENT if entry does not exist,
 * is already superseded, or new content is not valid.
 */
uint32_t SupersedeKpiLedgerEntry(uint32_t id, const LedgerEntry& entry, ClientSession *session, uint32_t *newId)
{
   wchar_t condition[32];
   nx_swprintf(condition, 32, L"id=%u", id);
   std::vector<LedgerEntry> current;
   if (!SelectLedgerEntries(condition, &current))
      return RCC_DB_FAILURE;
   if (current.empty() || (current[0].supersededBy != 0))
      return RCC_INVALID_ARGUMENT;

   shared_ptr<NetObj> facility = FindObjectById(current[0].facilityId, OBJECT_FACILITY);
   if (facility == nullptr)
      return RCC_INVALID_OBJECT_ID;

   LedgerEntry e = entry;
   e.facilityId = current[0].facilityId;
   e.createdBy = (session != nullptr) ? session->getUserId() : 0;
   e.createdAt = time(nullptr);
   e.supersededBy = 0;
   if (!ValidateLedgerEntry(&e))
      return RCC_INVALID_ARGUMENT;

   uint32_t rcc = StoreLedgerEntry(&e, id);
   if (rcc != RCC_SUCCESS)
      return rcc;

   nxlog_debug_tag(DEBUG_TAG, 4, L"Facility %s [%u]: ledger entry [%u] superseded by [%u]", facility->getName(), facility->getId(), id, e.id);
   AuditLedgerEntry(*facility, session, LedgerEntryToJson(current[0]), LedgerEntryToJson(e), L"superseded", id);
   *newId = e.id;
   return RCC_SUCCESS;
}

/**
 * Read current ledger entries of facility that cover days of window of facility-local days (YYYYMMDD, inclusive),
 * qualify them under given definition set and sum their qualifying volumes over the window (see SumLedgerEntries).
 * Window is taken as given: caller clips it at entry of the facility into operation (GetKpiWindowStart).
 * Returns false on database failure.
 */
bool ReadKpiLedgerContributions(uint32_t facilityId, int32_t dayFrom, int32_t dayTo, const RegulatoryDefinitionSet& set,
      LedgerTotals *totals, std::vector<LedgerContribution> *contributions)
{
   std::vector<LedgerEntry> entries;
   std::vector<FacilityDeclaration> declarations;
   if (!ReadKpiLedgerEntries(facilityId, dayFrom, dayTo, &entries) || !LoadFacilityDeclarations(facilityId, &declarations))
      return false;
   SumLedgerEntries(entries, declarations, set, dayFrom, dayTo, totals, contributions);
   return true;
}

/**
 * Sum qualifying volumes of ledger entries over window of facility-local days (YYYYMMDD, inclusive). Each current
 * entry is qualified under given definition set for every reporting year that both the window and the covered
 * period of the entry touch; of the volume qualifying in a year, the window gets the share of days of the entry in
 * that year that lie in the window. Window equal to a calendar year so gets exactly the volume qualifying in that
 * year. Superseded entries are ignored. One contribution is returned for each entry and year, also for entries
 * that do not qualify.
 */
void SumLedgerEntries(const std::vector<LedgerEntry>& entries, const std::vector<FacilityDeclaration>& declarations,
      const RegulatoryDefinitionSet& set, int32_t dayFrom, int32_t dayTo, LedgerTotals *totals, std::vector<LedgerContribution> *contributions)
{
   *totals = LedgerTotals();
   contributions->clear();

   for(const LedgerEntry& e : entries)
   {
      if (e.supersededBy != 0)
         continue;

      for(int32_t year = dayFrom / 10000; year <= dayTo / 10000; year++)
      {
         // Days of the entry in the year, and those of them in the window
         int32_t from = std::max(e.periodFrom, year * 10000 + 101);
         int32_t to = std::min(e.periodTo, year * 10000 + 1231);
         int32_t windowFrom = std::max(from, dayFrom);
         int32_t windowTo = std::min(to, dayTo);
         int32_t first, last, windowFirst, windowLast;
         if ((windowFrom > windowTo) || !GetKpiDayNumber(from, &first) || !GetKpiDayNumber(to, &last) ||
             !GetKpiDayNumber(windowFrom, &windowFirst) || !GetKpiDayNumber(windowTo, &windowLast))
            continue;

         LedgerContribution c;
         c.entry = e;
         c.reportYear = year;
         c.qualification = set.qualify(e, year, declarations);
         c.windowVolume = (c.qualification.quantity != -1) ? c.qualification.volume * (windowLast - windowFirst + 1) / (last - first + 1) : 0;
         contributions->push_back(c);

         switch(static_cast<RegQuantity>(c.qualification.quantity))
         {
            case RegQuantity::ERES_PPA:
               totals->eresPpa += c.windowVolume;
               if (c.qualification.newCapacity)
                  totals->eresPpaNc += c.windowVolume;
               break;
            case RegQuantity::ERES_GOO:
               totals->eresGoo += c.windowVolume;
               if (c.qualification.newCapacity)
                  totals->eresGooNc += c.windowVolume;
               break;
            case RegQuantity::ENUC_PPA:
               totals->enucPpa += c.windowVolume;
               if (c.qualification.newCapacity)
                  totals->enucPpaNc += c.windowVolume;
               break;
            case RegQuantity::ENUC_GOO:
               totals->enucGoo += c.windowVolume;
               if (c.qualification.newCapacity)
                  totals->enucGooNc += c.windowVolume;
               break;
            case RegQuantity::ERES_OS:
               totals->osAdjRes += c.windowVolume;
               break;
            case RegQuantity::ENUC_OS:
               totals->osAdjNuc += c.windowVolume;
               break;
            default:
               break;
         }
      }
   }
}
