/*
** NetXMS - Network Management System
** Copyright (C) 2003-2026 Raden Solutions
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
** File: dci_data_query.cpp
**
**/

#include "nxcore.h"
#include <cmath>

#define SELECTION_COLUMNS (historicalDataType != HDT_RAW) ? tablePrefix : _T(""), (historicalDataType == HDT_RAW_AND_PROCESSED) ? _T("_value,raw_value") : ((historicalDataType == HDT_PROCESSED) || (historicalDataType == HDT_FULL_TABLE)) ?  _T("_value") : _T("raw_value")

/**
 * Prepare statement for reading data of given DCI from idata/tdata table
 */
DB_STATEMENT NXCORE_EXPORTABLE PrepareDataSelect(DB_HANDLE hdb, const DCObject& dci, uint32_t maxRows, HistoricalDataType historicalDataType, const TCHAR *condition)
{
   uint32_t nodeId = dci.getOwnerId();
   const TCHAR *tablePrefix = (dci.getType() == DCO_TYPE_ITEM) ? _T("idata") : _T("tdata");
   TCHAR query[512];
   if (g_flags & AF_SINGLE_TABLE_PERF_DATA)
   {
      switch(g_dbSyntax)
      {
         case DB_SYNTAX_MSSQL:
            _sntprintf(query, 512, _T("SELECT TOP %u %s_timestamp,%s%s FROM %s WHERE item_id=?%s ORDER BY %s_timestamp DESC"),
                     maxRows, tablePrefix, SELECTION_COLUMNS,
                     tablePrefix, condition, tablePrefix);
            break;
         case DB_SYNTAX_ORACLE:
            _sntprintf(query, 512, _T("SELECT * FROM (SELECT %s_timestamp,%s%s FROM %s WHERE item_id=?%s ORDER BY %s_timestamp DESC) WHERE ROWNUM<=%u"),
                     tablePrefix, SELECTION_COLUMNS,
                     tablePrefix, condition, tablePrefix, maxRows);
            break;
         case DB_SYNTAX_MYSQL:
         case DB_SYNTAX_PGSQL:
         case DB_SYNTAX_SQLITE:
            _sntprintf(query, 512, _T("SELECT %s_timestamp,%s%s FROM %s WHERE item_id=?%s ORDER BY %s_timestamp DESC LIMIT %u"),
                     tablePrefix, SELECTION_COLUMNS,
                     tablePrefix, condition, tablePrefix, maxRows);
            break;
         case DB_SYNTAX_TSDB:
            _sntprintf(query, 512, _T("SELECT timestamptz_to_ms(%s_timestamp),%s%s FROM %s WHERE item_id=?%s ORDER BY %s_timestamp DESC LIMIT %u"),
                     tablePrefix, SELECTION_COLUMNS,
                     dci.getCollectedDataTable().cstr(), condition, tablePrefix, maxRows);
            break;
         case DB_SYNTAX_DB2:
            _sntprintf(query, 512, _T("SELECT %s_timestamp,%s%s FROM %s WHERE item_id=?%s ORDER BY %s_timestamp DESC FETCH FIRST %u ROWS ONLY"),
                     tablePrefix, SELECTION_COLUMNS,
                     tablePrefix, condition, tablePrefix, maxRows);
            break;
         default:
            nxlog_write(NXLOG_WARNING, _T("INTERNAL ERROR: unsupported database in PrepareDataSelect"));
            return nullptr;
      }
   }
   else
   {
      switch(g_dbSyntax)
      {
         case DB_SYNTAX_MSSQL:
            _sntprintf(query, 512, _T("SELECT TOP %u %s_timestamp,%s%s FROM %s_%u WHERE item_id=?%s ORDER BY %s_timestamp DESC"),
                     maxRows, tablePrefix, SELECTION_COLUMNS,
                     tablePrefix, nodeId, condition, tablePrefix);
            break;
         case DB_SYNTAX_ORACLE:
            _sntprintf(query, 512, _T("SELECT * FROM (SELECT %s_timestamp,%s%s FROM %s_%u WHERE item_id=?%s ORDER BY %s_timestamp DESC) WHERE ROWNUM<=%u"),
                     tablePrefix, SELECTION_COLUMNS,
                     tablePrefix, nodeId, condition, tablePrefix, maxRows);
            break;
         case DB_SYNTAX_MYSQL:
         case DB_SYNTAX_PGSQL:
         case DB_SYNTAX_SQLITE:
         case DB_SYNTAX_TSDB:
            _sntprintf(query, 512, _T("SELECT %s_timestamp,%s%s FROM %s_%u WHERE item_id=?%s ORDER BY %s_timestamp DESC LIMIT %u"),
                     tablePrefix, SELECTION_COLUMNS,
                     tablePrefix, nodeId, condition, tablePrefix, maxRows);
            break;
         case DB_SYNTAX_DB2:
            _sntprintf(query, 512, _T("SELECT %s_timestamp,%s%s FROM %s_%u WHERE item_id=?%s ORDER BY %s_timestamp DESC FETCH FIRST %u ROWS ONLY"),
                     tablePrefix, SELECTION_COLUMNS,
                     tablePrefix, nodeId, condition, tablePrefix, maxRows);
            break;
         default:
            nxlog_write(NXLOG_WARNING, _T("INTERNAL ERROR: unsupported database in PrepareDataSelect"));
            return nullptr;
      }
   }
   return DBPrepare(hdb, query);
}

/**
 * Read collected DCI data for given time range (inclusive) together with sample attributes. Samples are returned
 * ordered by timestamp, newest first. Samples without stored attributes get default ones; samples with
 * quality MISSING have no collected value and are returned with value set to NaN.
 */
bool NXCORE_EXPORTABLE ReadAttributedSamples(const DCItem& dci, Timestamp from, Timestamp to, std::vector<AttributedSample>& samples)
{
   samples.clear();

   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();

   // Sample attributes, newest first
   std::vector<AttributedSample> attributes;
   bool success = false;
   DB_STATEMENT hStmt = DBPrepare(hdb,
      L"SELECT sample_timestamp,quality,flags,lower_bound,upper_bound,completeness,method_id "
      L"FROM dci_sample_attributes WHERE item_id=? AND sample_timestamp>=? AND sample_timestamp<=? ORDER BY sample_timestamp DESC");
   if (hStmt != nullptr)
   {
      DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, dci.getId());
      DBBind(hStmt, 2, DB_SQLTYPE_BIGINT, from);
      DBBind(hStmt, 3, DB_SQLTYPE_BIGINT, to);
      DB_UNBUFFERED_RESULT hResult = DBSelectPreparedUnbuffered(hStmt);
      if (hResult != nullptr)
      {
         while(DBFetch(hResult))
         {
            AttributedSample s;
            s.timestamp = DBGetFieldTimestamp(hResult, 0);
            s.value = NAN;
            s.attributes.quality = static_cast<SampleQuality>(DBGetFieldLong(hResult, 1));
            s.attributes.bounded = (DBGetFieldULong(hResult, 2) & SAMPLE_ATTR_FLAG_BOUNDED) != 0;
            if (s.attributes.bounded)
            {
               s.attributes.lower = DBGetFieldDouble(hResult, 3);
               s.attributes.upper = DBGetFieldDouble(hResult, 4);
            }
            s.attributes.completeness = DBGetFieldDouble(hResult, 5);
            s.attributes.methodId = DBGetFieldULong(hResult, 6);
            attributes.push_back(s);
         }
         DBFreeResult(hResult);
         success = true;
      }
      DBFreeStatement(hStmt);
   }

   if (success)
   {
      success = false;
      hStmt = PrepareDataSelect(hdb, dci, 0x7FFFFFFF, HDT_PROCESSED,
         ((g_dbSyntax == DB_SYNTAX_TSDB) && (g_flags & AF_SINGLE_TABLE_PERF_DATA)) ?
            L" AND idata_timestamp>=ms_to_timestamptz(?) AND idata_timestamp<=ms_to_timestamptz(?)" :
            L" AND idata_timestamp>=? AND idata_timestamp<=?");
      if (hStmt != nullptr)
      {
         DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, dci.getId());
         DBBind(hStmt, 2, DB_SQLTYPE_BIGINT, from);
         DBBind(hStmt, 3, DB_SQLTYPE_BIGINT, to);
         DB_UNBUFFERED_RESULT hResult = DBSelectPreparedUnbuffered(hStmt);
         if (hResult != nullptr)
         {
            // Merge values with attributes, both are ordered by timestamp, newest first
            size_t ai = 0;
            while(DBFetch(hResult))
            {
               AttributedSample s;
               s.timestamp = DBGetFieldTimestamp(hResult, 0);
               s.value = DBGetFieldDouble(hResult, 1);

               // Attribute records newer than current value have no matching value
               while((ai < attributes.size()) && (attributes[ai].timestamp > s.timestamp))
               {
                  if (attributes[ai].attributes.quality == SampleQuality::MISSING)
                     samples.push_back(attributes[ai]);
                  ai++;
               }

               if ((ai < attributes.size()) && (attributes[ai].timestamp == s.timestamp))
               {
                  s.attributes = attributes[ai].attributes;
                  if (s.attributes.quality == SampleQuality::MISSING)
                     s.value = NAN;
                  ai++;
               }
               samples.push_back(s);
            }
            for(; ai < attributes.size(); ai++)
            {
               if (attributes[ai].attributes.quality == SampleQuality::MISSING)
                  samples.push_back(attributes[ai]);
            }
            DBFreeResult(hResult);
            success = true;
         }
         DBFreeStatement(hStmt);
      }
   }

   DBConnectionPoolReleaseConnection(hdb);

   if (!success)
      samples.clear();
   return success;
}

/**
 * Read attributes of samples of given DCI that have non-default attributes (quality other than MEASURED, bounds,
 * completeness or method) within given time range (milliseconds, inclusive), oldest first, as JSON array. At most
 * given number of samples is returned. Returns nullptr on database failure.
 */
json_t NXCORE_EXPORTABLE *ReadSampleAttributesAsJson(uint32_t dciId, int64_t from, int64_t to, uint32_t maxSamples)
{
   json_t *samples = nullptr;
   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
   DB_STATEMENT hStmt = DBPrepare(hdb,
      L"SELECT sample_timestamp,quality,flags,lower_bound,upper_bound,completeness,method_id "
      L"FROM dci_sample_attributes WHERE item_id=? AND sample_timestamp>=? AND sample_timestamp<=? ORDER BY sample_timestamp");
   if (hStmt != nullptr)
   {
      DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, dciId);
      DBBind(hStmt, 2, DB_SQLTYPE_BIGINT, from);
      DBBind(hStmt, 3, DB_SQLTYPE_BIGINT, to);
      DB_UNBUFFERED_RESULT hResult = DBSelectPreparedUnbuffered(hStmt);
      if (hResult != nullptr)
      {
         samples = json_array();
         uint32_t count = 0;
         while(DBFetch(hResult) && (count < maxSamples))
         {
            json_t *sample = json_object();
            json_object_set_new(sample, "timestamp", json_time_string_ms(DBGetFieldInt64(hResult, 0)));
            json_object_set_new(sample, "quality", json_string_w(SampleQualityName(static_cast<SampleQuality>(DBGetFieldLong(hResult, 1)))));
            bool bounded = (DBGetFieldULong(hResult, 2) & SAMPLE_ATTR_FLAG_BOUNDED) != 0;
            json_object_set_new(sample, "lower", bounded ? json_real(DBGetFieldDouble(hResult, 3)) : json_null());
            json_object_set_new(sample, "upper", bounded ? json_real(DBGetFieldDouble(hResult, 4)) : json_null());
            json_object_set_new(sample, "completeness", json_real(DBGetFieldDouble(hResult, 5)));
            uint32_t methodId = DBGetFieldULong(hResult, 6);
            json_object_set_new(sample, "methodId", (methodId != 0) ? json_integer(methodId) : json_null());
            json_array_append_new(samples, sample);
            count++;
         }
         DBFreeResult(hResult);
      }
      DBFreeStatement(hStmt);
   }
   DBConnectionPoolReleaseConnection(hdb);
   return samples;
}

/**
 * Format predicate that excludes idata rows whose value in given column (idata_value or raw_value)
 * cannot be cast to a number.
 * A numeric DCI may still have empty-string rows (e.g. failed collections), and strict
 * dialects (PostgreSQL, MSSQL, MySQL strict mode, Oracle, DB2) error on those casts.
 * Mirrors the regex used by the TSDB continuous aggregates in sql/dbinit_tsdb.sql.
 */
static void FormatNumericFilter(wchar_t *buffer, size_t size, const wchar_t *column)
{
   switch(g_dbSyntax)
   {
      case DB_SYNTAX_PGSQL:
      case DB_SYNTAX_TSDB:
         _sntprintf(buffer, size, L" AND %s ~ '^[-+]?[0-9]*[.]?[0-9]+([eE][-+]?[0-9]+)?$'", column);
         break;
      case DB_SYNTAX_MYSQL:
         _sntprintf(buffer, size, L" AND %s REGEXP '^[-+]?[0-9]*\\\\.?[0-9]+([eE][-+]?[0-9]+)?$'", column);
         break;
      case DB_SYNTAX_ORACLE:
      case DB_SYNTAX_DB2:
         _sntprintf(buffer, size, L" AND REGEXP_LIKE(%s, '^[-+]?[0-9]*\\.?[0-9]+([eE][-+]?[0-9]+)?$')", column);
         break;
      case DB_SYNTAX_MSSQL:
         _sntprintf(buffer, size, L" AND TRY_CAST(%s AS float) IS NOT NULL", column);
         break;
      default:
         _sntprintf(buffer, size, L" AND %s<>''", column);
         break;
   }
}

/**
 * Calculate bucket size for on-the-fly aggregation of the time range [timeFrom, timeTo].
 * Requires maxDataPoints > 0 and timeTo > timeFrom. Number of data points is capped at MAX_DCI_DATA_RECORDS
 * and bucket size is rounded up, so aggregation over any range produces at most MAX_DCI_DATA_RECORDS + 1
 * buckets (range boundaries need not be aligned to bucket size).
 */
int64_t NXCORE_EXPORTABLE CalculateAggregationBucketSize(int64_t timeFrom, int64_t timeTo, uint32_t maxDataPoints)
{
   uint64_t span = static_cast<uint64_t>(timeTo) - static_cast<uint64_t>(timeFrom);
   uint64_t points = std::min(maxDataPoints, static_cast<uint32_t>(MAX_DCI_DATA_RECORDS));
   uint64_t bucketSize = span / points + ((span % points != 0) ? 1 : 0);
   return (bucketSize > static_cast<uint64_t>(INT64_MAX)) ? INT64_MAX : static_cast<int64_t>(bucketSize);
}

/**
 * Prepare statement for reading aggregated data of given DCI from idata table (numeric DCIs only).
 * Returns time-bucketed AVG/MIN/MAX of raw values for HDT_RAW and of processed values for
 * any other historical data type. Bucket size is formatted directly into the query string
 * (server-computed value, no injection risk).
 */
DB_STATEMENT NXCORE_EXPORTABLE PrepareAggregatedDataSelect(DB_HANDLE hdb, const DCObject& dci, int64_t bucketSizeMs, HistoricalDataType historicalDataType,
         const TCHAR *condition)
{
   uint32_t nodeId = dci.getOwnerId();
   const wchar_t *valueColumn = (historicalDataType == HDT_RAW) ? L"raw_value" : L"idata_value";
   wchar_t numericFilter[128];
   FormatNumericFilter(numericFilter, 128, valueColumn);
   TCHAR query[1024];
   if (g_flags & AF_SINGLE_TABLE_PERF_DATA)
   {
      switch(g_dbSyntax)
      {
         case DB_SYNTAX_TSDB:
            _sntprintf(query, 1024,
               _T("SELECT timestamptz_to_ms(time_bucket(") INT64_FMT _T("*interval '1 millisecond',idata_timestamp)),")
               _T("AVG(%s::double precision),MIN(%s::double precision),MAX(%s::double precision) ")
               _T("FROM %s WHERE item_id=?%s%s GROUP BY 1 ORDER BY 1 DESC"),
               bucketSizeMs, valueColumn, valueColumn, valueColumn, dci.getCollectedDataTable().cstr(), condition, numericFilter);
            break;
         case DB_SYNTAX_PGSQL:
         case DB_SYNTAX_SQLITE:
            _sntprintf(query, 1024,
               _T("SELECT (idata_timestamp/") INT64_FMT _T(")*") INT64_FMT _T(",")
               _T("AVG(CAST(%s AS double precision)),MIN(CAST(%s AS double precision)),MAX(CAST(%s AS double precision)) ")
               _T("FROM idata WHERE item_id=?%s%s GROUP BY 1 ORDER BY 1 DESC"),
               bucketSizeMs, bucketSizeMs, valueColumn, valueColumn, valueColumn, condition, numericFilter);
            break;
         case DB_SYNTAX_MYSQL:
            _sntprintf(query, 1024,
               _T("SELECT (idata_timestamp DIV ") INT64_FMT _T(")*") INT64_FMT _T(",")
               _T("AVG(CAST(%s AS DECIMAL(30,10))),MIN(CAST(%s AS DECIMAL(30,10))),MAX(CAST(%s AS DECIMAL(30,10))) ")
               _T("FROM idata WHERE item_id=?%s%s GROUP BY 1 ORDER BY 1 DESC"),
               bucketSizeMs, bucketSizeMs, valueColumn, valueColumn, valueColumn, condition, numericFilter);
            break;
         case DB_SYNTAX_MSSQL:
            _sntprintf(query, 1024,
               _T("SELECT (idata_timestamp/CAST(") INT64_FMT _T(" AS bigint))*CAST(") INT64_FMT _T(" AS bigint),")
               _T("AVG(CAST(%s AS float)),MIN(CAST(%s AS float)),MAX(CAST(%s AS float)) ")
               _T("FROM idata WHERE item_id=?%s%s GROUP BY (idata_timestamp/CAST(") INT64_FMT _T(" AS bigint))*CAST(") INT64_FMT _T(" AS bigint) ORDER BY 1 DESC"),
               bucketSizeMs, bucketSizeMs, valueColumn, valueColumn, valueColumn, condition, numericFilter, bucketSizeMs, bucketSizeMs);
            break;
         case DB_SYNTAX_ORACLE:
            _sntprintf(query, 1024,
               _T("SELECT TRUNC(idata_timestamp/") INT64_FMT _T(")*") INT64_FMT _T(",")
               _T("AVG(TO_NUMBER(%s)),MIN(TO_NUMBER(%s)),MAX(TO_NUMBER(%s)) ")
               _T("FROM idata WHERE item_id=?%s%s GROUP BY TRUNC(idata_timestamp/") INT64_FMT _T(")*") INT64_FMT _T(" ORDER BY 1 DESC"),
               bucketSizeMs, bucketSizeMs, valueColumn, valueColumn, valueColumn, condition, numericFilter, bucketSizeMs, bucketSizeMs);
            break;
         case DB_SYNTAX_DB2:
            _sntprintf(query, 1024,
               _T("SELECT (idata_timestamp/") INT64_FMT _T(")*") INT64_FMT _T(",")
               _T("AVG(CAST(%s AS DOUBLE)),MIN(CAST(%s AS DOUBLE)),MAX(CAST(%s AS DOUBLE)) ")
               _T("FROM idata WHERE item_id=?%s%s GROUP BY (idata_timestamp/") INT64_FMT _T(")*") INT64_FMT _T(" ORDER BY 1 DESC"),
               bucketSizeMs, bucketSizeMs, valueColumn, valueColumn, valueColumn, condition, numericFilter, bucketSizeMs, bucketSizeMs);
            break;
         default:
            nxlog_write(NXLOG_WARNING, _T("INTERNAL ERROR: unsupported database in PrepareAggregatedDataSelect"));
            return nullptr;
      }
   }
   else
   {
      switch(g_dbSyntax)
      {
         case DB_SYNTAX_PGSQL:
         case DB_SYNTAX_SQLITE:
         case DB_SYNTAX_TSDB:
            _sntprintf(query, 1024,
               _T("SELECT (idata_timestamp/") INT64_FMT _T(")*") INT64_FMT _T(",")
               _T("AVG(CAST(%s AS double precision)),MIN(CAST(%s AS double precision)),MAX(CAST(%s AS double precision)) ")
               _T("FROM idata_%u WHERE item_id=?%s%s GROUP BY 1 ORDER BY 1 DESC"),
               bucketSizeMs, bucketSizeMs, valueColumn, valueColumn, valueColumn, nodeId, condition, numericFilter);
            break;
         case DB_SYNTAX_MYSQL:
            _sntprintf(query, 1024,
               _T("SELECT (idata_timestamp DIV ") INT64_FMT _T(")*") INT64_FMT _T(",")
               _T("AVG(CAST(%s AS DECIMAL(30,10))),MIN(CAST(%s AS DECIMAL(30,10))),MAX(CAST(%s AS DECIMAL(30,10))) ")
               _T("FROM idata_%u WHERE item_id=?%s%s GROUP BY 1 ORDER BY 1 DESC"),
               bucketSizeMs, bucketSizeMs, valueColumn, valueColumn, valueColumn, nodeId, condition, numericFilter);
            break;
         case DB_SYNTAX_MSSQL:
            _sntprintf(query, 1024,
               _T("SELECT (idata_timestamp/CAST(") INT64_FMT _T(" AS bigint))*CAST(") INT64_FMT _T(" AS bigint),")
               _T("AVG(CAST(%s AS float)),MIN(CAST(%s AS float)),MAX(CAST(%s AS float)) ")
               _T("FROM idata_%u WHERE item_id=?%s%s GROUP BY (idata_timestamp/CAST(") INT64_FMT _T(" AS bigint))*CAST(") INT64_FMT _T(" AS bigint) ORDER BY 1 DESC"),
               bucketSizeMs, bucketSizeMs, valueColumn, valueColumn, valueColumn, nodeId, condition, numericFilter, bucketSizeMs, bucketSizeMs);
            break;
         case DB_SYNTAX_ORACLE:
            _sntprintf(query, 1024,
               _T("SELECT TRUNC(idata_timestamp/") INT64_FMT _T(")*") INT64_FMT _T(",")
               _T("AVG(TO_NUMBER(%s)),MIN(TO_NUMBER(%s)),MAX(TO_NUMBER(%s)) ")
               _T("FROM idata_%u WHERE item_id=?%s%s GROUP BY TRUNC(idata_timestamp/") INT64_FMT _T(")*") INT64_FMT _T(" ORDER BY 1 DESC"),
               bucketSizeMs, bucketSizeMs, valueColumn, valueColumn, valueColumn, nodeId, condition, numericFilter, bucketSizeMs, bucketSizeMs);
            break;
         case DB_SYNTAX_DB2:
            _sntprintf(query, 1024,
               _T("SELECT (idata_timestamp/") INT64_FMT _T(")*") INT64_FMT _T(",")
               _T("AVG(CAST(%s AS DOUBLE)),MIN(CAST(%s AS DOUBLE)),MAX(CAST(%s AS DOUBLE)) ")
               _T("FROM idata_%u WHERE item_id=?%s%s GROUP BY (idata_timestamp/") INT64_FMT _T(")*") INT64_FMT _T(" ORDER BY 1 DESC"),
               bucketSizeMs, bucketSizeMs, valueColumn, valueColumn, valueColumn, nodeId, condition, numericFilter, bucketSizeMs, bucketSizeMs);
            break;
         default:
            nxlog_write(NXLOG_WARNING, _T("INTERNAL ERROR: unsupported database in PrepareAggregatedDataSelect"));
            return nullptr;
      }
   }
   return DBPrepare(hdb, query);
}

/**
 * Build the SELECT column list for a tier read, given the requested aggregation function.
 * MINMAX returns three columns (avg,min,max) so band charts can draw the central line from
 * the true average; single-function modes return one. sample_count is always appended as
 * the trailing column so the client can surface it in tooltips.
 */
static const wchar_t* GetTierColumnList(DciAggregationFunction function)
{
   switch (function)
   {
      case DCI_HAGG_MIN:
         return L"min_value,sample_count";
      case DCI_HAGG_MAX:
         return L"max_value,sample_count";
      case DCI_HAGG_MINMAX:
         return L"avg_value,min_value,max_value,sample_count";
      case DCI_HAGG_AVG:
      default:
         return L"avg_value,sample_count";
   }
}

/**
 * Prepare statement for reading aggregated data from a tier table (idata_1h_<N> / idata_1d_<N>
 * on non-TSDB; idata_1h / idata_1d unified views on TSDB).
 *
 * `condition` carries the same bucket_start range predicates the caller produces for the raw
 * path, with `bucket_start` substituted for `idata_timestamp` (TSDB wraps via ms_to_timestamptz).
 *
 * Returns rows: (bucket_start_ms, value) for AVG/MIN/MAX or (bucket_start_ms, avg, min, max) for
 * MINMAX, ordered by bucket_start DESC, capped at maxRows. sample_count is the trailing column.
 */
DB_STATEMENT NXCORE_EXPORTABLE PrepareTieredDataSelect(DB_HANDLE hdb, uint32_t nodeId, DciTier tier,
         DciAggregationFunction function, uint32_t maxRows, const wchar_t *condition)
{
   if ((tier != DCI_TIER_HOURLY) && (tier != DCI_TIER_DAILY))
   {
      nxlog_write(NXLOG_WARNING, L"INTERNAL ERROR: PrepareTieredDataSelect called with non-tier value");
      return nullptr;
   }

   const wchar_t *suffix = (tier == DCI_TIER_HOURLY) ? L"1h" : L"1d";
   const wchar_t *columns = GetTierColumnList(function);
   wchar_t query[1024];

   if (g_dbSyntax == DB_SYNTAX_TSDB)
   {
      // TSDB unified views (idata_1h / idata_1d) expose bucket_start as timestamptz.
      _sntprintf(query, 1024,
         L"SELECT timestamptz_to_ms(bucket_start),%ls FROM idata_%ls WHERE item_id=?%ls "
         L"ORDER BY bucket_start DESC LIMIT %u",
         columns, suffix, condition, maxRows);
   }
   else
   {
      switch(g_dbSyntax)
      {
         case DB_SYNTAX_MSSQL:
            _sntprintf(query, 1024,
               L"SELECT TOP %u bucket_start,%ls FROM idata_%ls_%u WHERE item_id=?%ls "
               L"ORDER BY bucket_start DESC",
               maxRows, columns, suffix, nodeId, condition);
            break;
         case DB_SYNTAX_ORACLE:
            _sntprintf(query, 1024,
               L"SELECT * FROM (SELECT bucket_start,%ls FROM idata_%ls_%u WHERE item_id=?%ls "
               L"ORDER BY bucket_start DESC) WHERE ROWNUM<=%u",
               columns, suffix, nodeId, condition, maxRows);
            break;
         case DB_SYNTAX_MYSQL:
         case DB_SYNTAX_PGSQL:
         case DB_SYNTAX_SQLITE:
            _sntprintf(query, 1024,
               L"SELECT bucket_start,%ls FROM idata_%ls_%u WHERE item_id=?%ls "
               L"ORDER BY bucket_start DESC LIMIT %u",
               columns, suffix, nodeId, condition, maxRows);
            break;
         case DB_SYNTAX_DB2:
            _sntprintf(query, 1024,
               L"SELECT bucket_start,%ls FROM idata_%ls_%u WHERE item_id=?%ls "
               L"ORDER BY bucket_start DESC FETCH FIRST %u ROWS ONLY",
               columns, suffix, nodeId, condition, maxRows);
            break;
         default:
            nxlog_write(NXLOG_WARNING, L"INTERNAL ERROR: unsupported database in PrepareTieredDataSelect");
            return nullptr;
      }
   }
   return DBPrepare(hdb, query);
}

/**
 * Get retention time of DCI data in each storage tier. Retention time of a tier that holds no data for the DCI is 0:
 *   - all tiers when data storage is disabled for the DCI
 *   - hourly and daily tiers for table DCIs and DCIs with string values (aggregates are numeric single-value only)
 *   - hourly and daily tiers when global DataCollection.Aggregation.Enabled switch is off. Aggregate tables are then
 *     either missing (fresh install) or stale (toggled off after a previous enable)
 *   - hourly and daily tiers when DCI is not aggregation-eligible (per-DCI opt-out, non-numeric, or polling interval > 12h)
 *   - hourly tier when polling interval is above 1800 s (half of the bucket)
 *   - aggregate tier on non-TSDB database when the per-object aggregate table does not exist
 *
 * runtimeFlags is the data collection target's runtime flag bitmask (used to check
 * ODF_HAS_IDATA_1H_TABLE / ODF_HAS_IDATA_1D_TABLE on non-TSDB). On TSDB the unified views
 * always exist when aggregation is enabled, so the flags are not consulted.
 */
DciRetentionInfo NXCORE_EXPORTABLE GetDciRetentionInfo(const DCObject& dci, uint32_t runtimeFlags)
{
   DciRetentionInfo info = { 0, 0, 0 };
   if (!dci.isDataStorageEnabled())
      return info;

   info.raw = dci.getEffectiveRetentionTime();

   if (dci.getType() != DCO_TYPE_ITEM)
      return info;
   const DCItem& item = static_cast<const DCItem&>(dci);
   if ((item.getTransformedDataType() == DCI_DT_STRING) || !ConfigReadBoolean(L"DataCollection.Aggregation.Enabled", false) || !item.isAggregationEligible())
      return info;

   bool tsdb = (g_dbSyntax == DB_SYNTAX_TSDB);
   if ((tsdb || ((runtimeFlags & ODF_HAS_IDATA_1H_TABLE) != 0)) && item.isHourlyAggregationEligible())
      info.hourly = item.getEffectiveHourlyRetention();
   if (tsdb || ((runtimeFlags & ODF_HAS_IDATA_1D_TABLE) != 0))
      info.daily = item.getEffectiveDailyRetention();
   return info;
}

/**
 * Resolve DciTier from caller request to the actual tier the dispatcher will read.
 *
 * Explicit tiers are honored when the tier holds data for the DCI (see GetDciRetentionInfo) and are
 * downgraded to RAW otherwise.
 *
 * AUTO heuristic: pick the densest tier whose point count fits within autoSelectThreshold and that
 * still keeps data for the start of the requested period, so that a period in the past beyond raw data
 * retention time is served from aggregates. Daily tier is not limited by point count. When start of the
 * period is older than data in every such tier, the one with the longest retention time is used.
 */
DciTier NXCORE_EXPORTABLE ResolveDciTier(DciTier requested, const DCObject& dci, int dciType, int64_t timeFrom, int64_t timeTo,
         uint32_t runtimeFlags, int autoSelectThreshold)
{
   // Aggregates are numeric single-value DCIs only
   if (dciType != DCO_TYPE_ITEM)
      return DCI_TIER_RAW;

   if (requested == DCI_TIER_RAW)
      return DCI_TIER_RAW;

   DciRetentionInfo retention = GetDciRetentionInfo(dci, runtimeFlags);
   const bool hourlyAvailable = (retention.hourly > 0);
   const bool dailyAvailable = (retention.daily > 0);
   if (!hourlyAvailable && !dailyAvailable)
      return DCI_TIER_RAW;

   if (requested == DCI_TIER_HOURLY)
      return hourlyAvailable ? DCI_TIER_HOURLY : DCI_TIER_RAW;
   if (requested == DCI_TIER_DAILY)
      return dailyAvailable ? DCI_TIER_DAILY : DCI_TIER_RAW;

   // AUTO. Time arithmetic on the wire is in milliseconds.
   if ((timeFrom <= 0) || (timeTo <= timeFrom))
      return DCI_TIER_RAW;

   int64_t spanMs = timeTo - timeFrom;
   int32_t pollingInterval = dci.getEffectivePollingInterval();
   if (pollingInterval <= 0)
      pollingInterval = 60;   // Defensive: guard against div-by-zero with sensible default

   // Tiers from densest to coarsest. Margin is added to retention time when checking if the tier keeps data
   // for the start of the period: within one bucket of the next coarser tier that tier could add one point
   // at most, and request for the last N days with N equal to retention time should stay on the denser tier.
   struct TierCandidate
   {
      DciTier tier;
      int32_t retentionTime;
      int64_t margin;
      bool usable;
   };
   const TierCandidate candidates[] =
   {
      { DCI_TIER_RAW, retention.raw, 3600000LL, spanMs / (static_cast<int64_t>(pollingInterval) * 1000) <= autoSelectThreshold },
      { DCI_TIER_HOURLY, retention.hourly, 86400000LL, hourlyAvailable && (spanMs / 3600000LL <= autoSelectThreshold) },
      { DCI_TIER_DAILY, retention.daily, 0, dailyAvailable }
   };

   int64_t now = GetCurrentTimeMs();
   const TierCandidate *longest = nullptr;
   for(const TierCandidate& c : candidates)
   {
      if (!c.usable)
         continue;
      if (timeFrom >= now - c.retentionTime * 86400000LL - c.margin)
         return c.tier;
      if ((longest == nullptr) || (c.retentionTime > longest->retentionTime))
         longest = &c;
   }
   if (longest != nullptr)
      return longest->tier;

   // Too many points for raw and hourly tiers and no daily tier
   return hourlyAvailable ? DCI_TIER_HOURLY : DCI_TIER_RAW;
}
