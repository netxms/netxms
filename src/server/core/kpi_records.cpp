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
** File: kpi_records.cpp
**
**/

#include "nxcore.h"
#include <cmath>

#define DEBUG_TAG L"kpi.engine"

/**
 * Component names (index = EnergyComponent)
 */
static const wchar_t *s_componentNames[ENERGY_COMPONENT_COUNT] =
{
   L"EIT", L"EDC_GROSS", L"EDC_BG", L"RES_OS", L"HU", L"WIN", L"WIN_FRE", L"REUSE"
};

/**
 * Get name of energy component
 */
const wchar_t *EnergyComponentName(EnergyComponent component)
{
   int index = static_cast<int>(component);
   return ((index >= 0) && (index < ENERGY_COMPONENT_COUNT)) ? s_componentNames[index] : L"UNKNOWN";
}

/**
 * Check if field of query result is null or empty
 */
static inline bool IsEmptyField(DB_RESULT hResult, int row, int column)
{
   wchar_t buffer[64];
   DBGetField(hResult, row, column, buffer, 64);
   return buffer[0] == 0;
}

/**
 * Read daily records of given facility for given range of facility-local days (YYYYMMDD, inclusive),
 * ordered by day and component. Returns false on database failure.
 */
bool ReadKpiDailyRecords(uint32_t facilityId, int dayFrom, int dayTo, std::vector<KpiDailyRecord> *records)
{
   records->clear();

   bool success = false;
   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
   DB_STATEMENT hStmt = DBPrepare(hdb,
      L"SELECT record_day,component,value,quality,lower_bound,upper_bound,completeness,method_id,state,basis,basis_shares,input_digest,computed_at "
      L"FROM kpi_daily_records WHERE facility_id=? AND record_day BETWEEN ? AND ? ORDER BY record_day,component");
   if (hStmt != nullptr)
   {
      DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, facilityId);
      DBBind(hStmt, 2, DB_SQLTYPE_INTEGER, static_cast<int32_t>(dayFrom));
      DBBind(hStmt, 3, DB_SQLTYPE_INTEGER, static_cast<int32_t>(dayTo));
      DB_RESULT hResult = DBSelectPrepared(hStmt);
      if (hResult != nullptr)
      {
         int count = DBGetNumRows(hResult);
         records->reserve(count);
         for(int i = 0; i < count; i++)
         {
            KpiDailyRecord r;
            r.facilityId = facilityId;
            r.day = DBGetFieldLong(hResult, i, 0);
            r.component = static_cast<EnergyComponent>(DBGetFieldLong(hResult, i, 1));
            r.attributes.quality = static_cast<SampleQuality>(DBGetFieldLong(hResult, i, 3));
            r.value = (r.attributes.quality == SampleQuality::MISSING) ? NAN : DBGetFieldDouble(hResult, i, 2);
            r.attributes.bounded = !IsEmptyField(hResult, i, 4) && !IsEmptyField(hResult, i, 5);
            r.attributes.lower = r.attributes.bounded ? DBGetFieldDouble(hResult, i, 4) : 0;
            r.attributes.upper = r.attributes.bounded ? DBGetFieldDouble(hResult, i, 5) : 0;
            r.attributes.completeness = DBGetFieldDouble(hResult, i, 6);
            r.attributes.methodId = DBGetFieldULong(hResult, i, 7);
            r.state = (DBGetFieldLong(hResult, i, 8) == 1) ? KpiDayState::SETTLED : KpiDayState::PROVISIONAL;

            r.basis.lowest = -1;
            memset(r.basis.share, 0, sizeof(r.basis.share));
            if (r.component == EnergyComponent::EIT)
            {
               if (!IsEmptyField(hResult, i, 9))
                  r.basis.lowest = static_cast<int16_t>(DBGetFieldLong(hResult, i, 9));
               wchar_t shares[64];
               DBGetField(hResult, i, 10, shares, 64);
               const wchar_t *p = shares;
               for(int n = 0; (n < 4) && (*p != 0); n++)
               {
                  wchar_t *eptr;
                  r.basis.share[n] = wcstod(p, &eptr);
                  p = (*eptr == L';') ? eptr + 1 : eptr;
               }
            }

            DBGetFieldA(hResult, i, 11, r.inputDigest, 65);
            r.computedAt = static_cast<time_t>(DBGetFieldInt64(hResult, i, 12));
            records->push_back(r);
         }
         DBFreeResult(hResult);
         success = true;
      }
      DBFreeStatement(hStmt);
   }
   DBConnectionPoolReleaseConnection(hdb);
   return success;
}

/**
 * Read stored diagnostics of facility-local days (YYYYMMDD) within given range (inclusive), ordered by day and within
 * a day in the order returned by the provider. Each entry is the day and the diagnostic. Returns false on database failure.
 */
bool ReadKpiDailyDiagnostics(uint32_t facilityId, int dayFrom, int dayTo, std::vector<std::pair<int32_t, ComputationDiagnostic>> *diagnostics)
{
   diagnostics->clear();

   bool success = false;
   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
   DB_STATEMENT hStmt = DBPrepare(hdb,
      L"SELECT record_day,component,dci_id,code,time_from,time_to,detail,input_name FROM kpi_daily_diagnostics "
      L"WHERE facility_id=? AND record_day BETWEEN ? AND ? ORDER BY record_day,seq");
   if (hStmt != nullptr)
   {
      DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, facilityId);
      DBBind(hStmt, 2, DB_SQLTYPE_INTEGER, static_cast<int32_t>(dayFrom));
      DBBind(hStmt, 3, DB_SQLTYPE_INTEGER, static_cast<int32_t>(dayTo));
      DB_RESULT hResult = DBSelectPrepared(hStmt);
      if (hResult != nullptr)
      {
         int count = DBGetNumRows(hResult);
         diagnostics->reserve(count);
         for(int i = 0; i < count; i++)
         {
            ComputationDiagnostic d;
            d.component = static_cast<int16_t>(DBGetFieldLong(hResult, i, 1));
            d.dciId = DBGetFieldULong(hResult, i, 2);
            d.code = static_cast<ComputationDiagnosticCode>(DBGetFieldLong(hResult, i, 3));
            d.from = static_cast<time_t>(DBGetFieldInt64(hResult, i, 4));
            d.to = static_cast<time_t>(DBGetFieldInt64(hResult, i, 5));
            d.detail = IsEmptyField(hResult, i, 6) ? NAN : DBGetFieldDouble(hResult, i, 6);
            DBGetField(hResult, i, 7, d.inputName, MAX_MODEL_PARAMETER_NAME);
            diagnostics->push_back(std::pair<int32_t, ComputationDiagnostic>(DBGetFieldLong(hResult, i, 0), d));
         }
         DBFreeResult(hResult);
         success = true;
      }
      DBFreeStatement(hStmt);
   }
   DBConnectionPoolReleaseConnection(hdb);
   return success;
}

/**
 * Read stored diagnostics of given facility-local day (YYYYMMDD) in the order returned by the provider.
 * Returns false on database failure.
 */
bool ReadKpiDailyDiagnostics(uint32_t facilityId, int day, std::vector<ComputationDiagnostic> *diagnostics)
{
   diagnostics->clear();
   std::vector<std::pair<int32_t, ComputationDiagnostic>> entries;
   if (!ReadKpiDailyDiagnostics(facilityId, day, day, &entries))
      return false;
   diagnostics->reserve(entries.size());
   for(const std::pair<int32_t, ComputationDiagnostic>& e : entries)
      diagnostics->push_back(e.second);
   return true;
}

/**
 * Delete all rows of given facility-local day from given table
 */
static bool DeleteDay(DB_HANDLE hdb, const wchar_t *table, uint32_t facilityId, int32_t day)
{
   wchar_t query[128];
   nx_swprintf(query, 128, L"DELETE FROM %s WHERE facility_id=%u AND record_day=%d", table, facilityId, day);
   return DBQuery(hdb, query);
}

/**
 * Insert daily record. Columns without a value are written as NULL.
 */
static bool InsertRecord(DB_HANDLE hdb, const KpiDailyRecord& r)
{
   bool hasValue = (r.attributes.quality != SampleQuality::MISSING);
   bool isEit = (r.component == EnergyComponent::EIT);

   StringBuffer query(L"INSERT INTO kpi_daily_records (facility_id,record_day,component,quality,completeness,method_id,state,input_digest,computed_at,value,lower_bound,upper_bound,basis,basis_shares) VALUES (?,?,?,?,?,?,?,?,?,");
   query.append(hasValue ? L"?," : L"NULL,");
   query.append((hasValue && r.attributes.bounded) ? L"?,?," : L"NULL,NULL,");
   query.append(isEit ? L"?,?)" : L"NULL,NULL)");

   DB_STATEMENT hStmt = DBPrepare(hdb, query);
   if (hStmt == nullptr)
      return false;

   wchar_t state[2] = { static_cast<wchar_t>(r.state), 0 };
   DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, r.facilityId);
   DBBind(hStmt, 2, DB_SQLTYPE_INTEGER, r.day);
   DBBind(hStmt, 3, DB_SQLTYPE_INTEGER, static_cast<int32_t>(r.component));
   DBBind(hStmt, 4, DB_SQLTYPE_INTEGER, static_cast<int32_t>(r.attributes.quality));
   DBBind(hStmt, 5, DB_SQLTYPE_DOUBLE, r.attributes.completeness);
   DBBind(hStmt, 6, DB_SQLTYPE_INTEGER, r.attributes.methodId);
   DBBind(hStmt, 7, DB_SQLTYPE_VARCHAR, state, DB_BIND_STATIC);
   DBBind(hStmt, 8, DB_SQLTYPE_VARCHAR, DB_CTYPE_UTF8_STRING, r.inputDigest, DB_BIND_STATIC);
   DBBind(hStmt, 9, DB_SQLTYPE_BIGINT, static_cast<int64_t>(r.computedAt));

   int pos = 10;
   if (hasValue)
   {
      DBBind(hStmt, pos++, DB_SQLTYPE_DOUBLE, r.value);
      if (r.attributes.bounded)
      {
         DBBind(hStmt, pos++, DB_SQLTYPE_DOUBLE, r.attributes.lower);
         DBBind(hStmt, pos++, DB_SQLTYPE_DOUBLE, r.attributes.upper);
      }
   }

   wchar_t shares[64];
   if (isEit)
   {
      nx_swprintf(shares, 64, L"%.6f;%.6f;%.6f;%.6f", r.basis.share[0], r.basis.share[1], r.basis.share[2], r.basis.share[3]);
      DBBind(hStmt, pos++, DB_SQLTYPE_INTEGER, static_cast<int32_t>(r.basis.lowest));
      DBBind(hStmt, pos++, DB_SQLTYPE_VARCHAR, shares, DB_BIND_STATIC);
   }

   bool success = DBExecute(hStmt);
   DBFreeStatement(hStmt);
   return success;
}

/**
 * Insert diagnostic entry of daily computation
 */
static bool InsertDiagnostic(DB_HANDLE hdb, uint32_t facilityId, int32_t day, int32_t seq, const ComputationDiagnostic& d)
{
   DB_STATEMENT hStmt = DBPrepare(hdb, std::isnan(d.detail) ?
      L"INSERT INTO kpi_daily_diagnostics (facility_id,record_day,seq,component,dci_id,code,time_from,time_to,input_name,detail) VALUES (?,?,?,?,?,?,?,?,?,NULL)" :
      L"INSERT INTO kpi_daily_diagnostics (facility_id,record_day,seq,component,dci_id,code,time_from,time_to,input_name,detail) VALUES (?,?,?,?,?,?,?,?,?,?)");
   if (hStmt == nullptr)
      return false;

   DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, facilityId);
   DBBind(hStmt, 2, DB_SQLTYPE_INTEGER, day);
   DBBind(hStmt, 3, DB_SQLTYPE_INTEGER, seq);
   DBBind(hStmt, 4, DB_SQLTYPE_INTEGER, static_cast<int32_t>(d.component));
   DBBind(hStmt, 5, DB_SQLTYPE_INTEGER, d.dciId);
   DBBind(hStmt, 6, DB_SQLTYPE_INTEGER, static_cast<int32_t>(d.code));
   DBBind(hStmt, 7, DB_SQLTYPE_BIGINT, static_cast<int64_t>(d.from));
   DBBind(hStmt, 8, DB_SQLTYPE_BIGINT, static_cast<int64_t>(d.to));
   DBBind(hStmt, 9, DB_SQLTYPE_VARCHAR, (d.inputName[0] != 0) ? d.inputName : nullptr, DB_BIND_STATIC);
   if (!std::isnan(d.detail))
      DBBind(hStmt, 10, DB_SQLTYPE_DOUBLE, d.detail);
   bool success = DBExecute(hStmt);
   DBFreeStatement(hStmt);
   return success;
}

/**
 * Write records of one facility-local day (one record per component, ENERGY_COMPONENT_COUNT in total, all for the same
 * facility and day) with diagnostics of the computation. Existing records and diagnostics of that day are replaced
 * in the same transaction. Returns false on database failure.
 */
bool WriteKpiDailyRecords(const KpiDailyRecord *records, const std::vector<ComputationDiagnostic>& diagnostics)
{
   uint32_t facilityId = records[0].facilityId;
   int32_t day = records[0].day;

   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
   bool success = DBBegin(hdb);
   if (success)
   {
      success = DeleteDay(hdb, L"kpi_daily_records", facilityId, day) && DeleteDay(hdb, L"kpi_daily_diagnostics", facilityId, day);
      for(int i = 0; success && (i < ENERGY_COMPONENT_COUNT); i++)
         success = InsertRecord(hdb, records[i]);
      for(size_t i = 0; success && (i < diagnostics.size()); i++)
         success = InsertDiagnostic(hdb, facilityId, day, static_cast<int32_t>(i), diagnostics[i]);

      if (success)
         success = DBCommit(hdb);
      else
         DBRollback(hdb);
   }
   DBConnectionPoolReleaseConnection(hdb);

   if (!success)
      nxlog_debug_tag(DEBUG_TAG, 3, L"Cannot write daily records of facility [%u] for day %d", facilityId, day);
   return success;
}

/**
 * Mark records of given facility-local day as settled. Returns false on database failure.
 */
bool SettleKpiDay(uint32_t facilityId, int32_t day)
{
   wchar_t query[128];
   nx_swprintf(query, 128, L"UPDATE kpi_daily_records SET state='1' WHERE facility_id=%u AND record_day=%d", facilityId, day);
   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
   bool success = DBQuery(hdb, query);
   DBConnectionPoolReleaseConnection(hdb);
   return success;
}

/**
 * Read state of every facility-local day for which given facility has records, ordered by day.
 * Returns false on database failure.
 */
bool ReadKpiDayStates(uint32_t facilityId, std::vector<std::pair<int32_t, KpiDayState>> *days)
{
   days->clear();

   wchar_t query[160];
   nx_swprintf(query, 160, L"SELECT record_day,max(state) FROM kpi_daily_records WHERE facility_id=%u GROUP BY record_day ORDER BY record_day", facilityId);
   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
   DB_RESULT hResult = DBSelect(hdb, query);
   if (hResult != nullptr)
   {
      int count = DBGetNumRows(hResult);
      days->reserve(count);
      for(int i = 0; i < count; i++)
         days->push_back(std::make_pair(DBGetFieldLong(hResult, i, 0), (DBGetFieldLong(hResult, i, 1) == 1) ? KpiDayState::SETTLED : KpiDayState::PROVISIONAL));
      DBFreeResult(hResult);
   }
   DBConnectionPoolReleaseConnection(hdb);
   return hResult != nullptr;
}

/**
 * Read last facility-local day for which given facility has records (0 if there are none). Returns false on database failure.
 */
bool ReadLastKpiDay(uint32_t facilityId, int32_t *day)
{
   wchar_t query[128];
   nx_swprintf(query, 128, L"SELECT max(record_day) FROM kpi_daily_records WHERE facility_id=%u", facilityId);
   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
   DB_RESULT hResult = DBSelect(hdb, query);
   if (hResult != nullptr)
   {
      *day = DBGetFieldLong(hResult, 0, 0);
      DBFreeResult(hResult);
   }
   DBConnectionPoolReleaseConnection(hdb);
   return hResult != nullptr;
}

/**
 * Read first field of query result as integer (0 if it is null). Returns false on database failure.
 */
static bool SelectInteger(DB_HANDLE hdb, const wchar_t *query, int32_t *value)
{
   DB_RESULT hResult = DBSelect(hdb, query);
   if (hResult == nullptr)
      return false;
   *value = DBGetFieldLong(hResult, 0, 0);
   DBFreeResult(hResult);
   return true;
}

/**
 * Read days (YYYYMMDD) lost by given component in the outage that includes given day: days without a value between the last
 * day on or before given one that has a value (or on which the slot was not declared) and the next day that has a value,
 * but not after end day (exclusive). Returns false on database failure.
 */
bool ReadKpiLostDays(uint32_t facilityId, EnergyComponent component, int32_t day, int32_t endDay, int32_t *firstDay, int32_t *lastDay, int32_t *count)
{
   wchar_t query[256];
   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();

   int32_t valueBefore = 0, absentBefore = 0, valueAfter = 0;
   nx_swprintf(query, 256, L"SELECT max(record_day) FROM kpi_daily_records WHERE facility_id=%u AND component=%d AND quality<>%d AND record_day<=%d",
      facilityId, static_cast<int>(component), static_cast<int>(SampleQuality::MISSING), day);
   bool success = SelectInteger(hdb, query, &valueBefore);
   if (success)
   {
      nx_swprintf(query, 256, L"SELECT max(record_day) FROM kpi_daily_diagnostics WHERE facility_id=%u AND component=%d AND code=%d AND record_day<=%d",
         facilityId, static_cast<int>(component), static_cast<int>(ComputationDiagnosticCode::SLOT_ABSENT), day);
      success = SelectInteger(hdb, query, &absentBefore);
   }
   if (success)
   {
      nx_swprintf(query, 256, L"SELECT min(record_day) FROM kpi_daily_records WHERE facility_id=%u AND component=%d AND quality<>%d AND record_day>%d",
         facilityId, static_cast<int>(component), static_cast<int>(SampleQuality::MISSING), day);
      success = SelectInteger(hdb, query, &valueAfter);
   }
   if (success)
   {
      nx_swprintf(query, 256, L"SELECT count(*),min(record_day),max(record_day) FROM kpi_daily_records WHERE facility_id=%u AND component=%d AND record_day>%d AND record_day<%d",
         facilityId, static_cast<int>(component), std::max(valueBefore, absentBefore), (valueAfter != 0) ? std::min(valueAfter, endDay) : endDay);
      DB_RESULT hResult = DBSelect(hdb, query);
      if (hResult != nullptr)
      {
         *count = DBGetFieldLong(hResult, 0, 0);
         *firstDay = DBGetFieldLong(hResult, 0, 1);
         *lastDay = DBGetFieldLong(hResult, 0, 2);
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
 * Get name of sample quality
 */
const wchar_t *SampleQualityName(SampleQuality quality)
{
   static const wchar_t *names[] = { L"MEASURED", L"PROXY", L"ESTIMATED", L"INTERPOLATED", L"MISSING" };
   int index = static_cast<int>(quality);
   return ((index >= 0) && (index < 5)) ? names[index] : L"UNKNOWN";
}

/**
 * Get name of computation diagnostic code
 */
const wchar_t *ComputationDiagnosticCodeName(ComputationDiagnosticCode code)
{
   switch(code)
   {
      case ComputationDiagnosticCode::DUPLICATE_TIMESTAMP: return L"DUPLICATE_TIMESTAMP";
      case ComputationDiagnosticCode::TOO_FEW_SAMPLES: return L"TOO_FEW_SAMPLES";
      case ComputationDiagnosticCode::NON_MEASURED_SAMPLE: return L"NON_MEASURED_SAMPLE";
      case ComputationDiagnosticCode::NEGATIVE_VALUE: return L"NEGATIVE_VALUE";
      case ComputationDiagnosticCode::GAP_NOT_BRIDGED: return L"GAP_NOT_BRIDGED";
      case ComputationDiagnosticCode::COUNTER_DECREASE: return L"COUNTER_DECREASE";
      case ComputationDiagnosticCode::IMPLAUSIBLE_INCREMENT: return L"IMPLAUSIBLE_INCREMENT";
      case ComputationDiagnosticCode::UNRESOLVED_BOUNDARY: return L"UNRESOLVED_BOUNDARY";
      case ComputationDiagnosticCode::INTERVAL_WITHOUT_START: return L"INTERVAL_WITHOUT_START";
      case ComputationDiagnosticCode::INTERVAL_AFTER_GAP: return L"INTERVAL_AFTER_GAP";
      case ComputationDiagnosticCode::UNCOVERED_TIME: return L"UNCOVERED_TIME";
      case ComputationDiagnosticCode::INSUFFICIENT_COVERAGE: return L"INSUFFICIENT_COVERAGE";
      case ComputationDiagnosticCode::PROFILE_INVALID: return L"PROFILE_INVALID";
      case ComputationDiagnosticCode::SLOT_ABSENT: return L"SLOT_ABSENT";
      case ComputationDiagnosticCode::SLOT_LEVEL_AMBIGUOUS: return L"SLOT_LEVEL_AMBIGUOUS";
      case ComputationDiagnosticCode::BINDING_COUNT_MISMATCH: return L"BINDING_COUNT_MISMATCH";
      case ComputationDiagnosticCode::INPUT_REFUSED: return L"INPUT_REFUSED";
      case ComputationDiagnosticCode::SUBSET_UNRESOLVED: return L"SUBSET_UNRESOLVED";
      case ComputationDiagnosticCode::NEGATIVE_RESULT: return L"NEGATIVE_RESULT";
      case ComputationDiagnosticCode::NO_VALID_PROXY: return L"NO_VALID_PROXY";
      case ComputationDiagnosticCode::DEDUCTION_WITHOUT_MEASUREMENT: return L"DEDUCTION_WITHOUT_MEASUREMENT";
      case ComputationDiagnosticCode::PROXY_IGNORED_STATE: return L"PROXY_IGNORED_STATE";
      case ComputationDiagnosticCode::PROXY_USED: return L"PROXY_USED";
      case ComputationDiagnosticCode::CONTEXT_INPUT_MISSING: return L"CONTEXT_INPUT_MISSING";
      case ComputationDiagnosticCode::MODEL_PARAMETER_MISSING: return L"MODEL_PARAMETER_MISSING";
   }
   return L"UNKNOWN";
}
