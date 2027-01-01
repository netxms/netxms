/*
** NetXMS - Network Management System
** Copyright (C) 2023-2026 Raden Solutions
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
** File: datacoll.cpp
**/

#include "webapi.h"
#include <nxbacnet.h>
#include <map>
#include <cmath>

/**
 * Parse `tier` query parameter — auto/raw/hourly/daily, case-insensitive. Numeric values
 * matching the DciTier enum (0..3) are also accepted to mirror the NXCP wire format.
 */
static DciTier ParseDciTierParameter(const char *value)
{
   if ((value == nullptr) || (*value == 0))
      return DCI_TIER_AUTO;
   if (!stricmp(value, "raw") || !strcmp(value, "1"))
      return DCI_TIER_RAW;
   if (!stricmp(value, "hourly") || !strcmp(value, "2"))
      return DCI_TIER_HOURLY;
   if (!stricmp(value, "daily") || !strcmp(value, "3"))
      return DCI_TIER_DAILY;
   return DCI_TIER_AUTO;
}

/**
 * Parse `function` query parameter — avg/min/max/minmax, case-insensitive. Numeric values
 * matching the DciAggregationFunction enum (0..3) are also accepted.
 */
static DciAggregationFunction ParseDciAggregationFunction(const char *value)
{
   if ((value == nullptr) || (*value == 0))
      return DCI_HAGG_AVG;
   if (!stricmp(value, "min") || !strcmp(value, "1"))
      return DCI_HAGG_MIN;
   if (!stricmp(value, "max") || !strcmp(value, "2"))
      return DCI_HAGG_MAX;
   if (!stricmp(value, "minmax") || !strcmp(value, "3"))
      return DCI_HAGG_MINMAX;
   return DCI_HAGG_AVG;
}

/**
 * Format DciTier as a stable string for JSON responses.
 */
static const char* DciTierName(DciTier tier)
{
   switch(tier)
   {
      case DCI_TIER_RAW:    return "raw";
      case DCI_TIER_HOURLY: return "hourly";
      case DCI_TIER_DAILY:  return "daily";
      default:              return "auto";
   }
}
/**
 * Get cell of stored table sample as number. Returns false if cell is empty or not a finite number.
 */
static bool GetTableCellAsDouble(const Table& table, int row, int column, double *value)
{
   const wchar_t *s = table.getAsString(row, column);
   if ((s == nullptr) || (*s == 0))
      return false;
   wchar_t *eptr;
   *value = wcstod(s, &eptr);
   return (*eptr == 0) && std::isfinite(*value);
}

/**
 * Read history of one cell of table DCI (given column in row with given instance) from result of tdata select,
 * ordered newest first. Samples without given instance or column are skipped, so that the series has a gap there.
 * With bucketSizeMs > 0 numeric cell values are aggregated into buckets of that size, otherwise each sample is
 * returned as stored.
 */
static void ReadTableCellHistory(DB_UNBUFFERED_RESULT hResult, json_t *values, const wchar_t *column, const wchar_t *instance, int64_t bucketSizeMs)
{
   int64_t bucketStart = 0;
   double sum = 0, minValue = 0, maxValue = 0;
   uint32_t count = 0;
   auto flushBucket = [&] () -> void
   {
      json_t *dataPoint = json_object();
      json_object_set_new(dataPoint, "timestamp", Timestamp::fromMilliseconds(bucketStart).asJson());
      json_object_set_new(dataPoint, "avg", json_real(sum / count));
      json_object_set_new(dataPoint, "min", json_real(minValue));
      json_object_set_new(dataPoint, "max", json_real(maxValue));
      json_array_append_new(values, dataPoint);
   };

   while(DBFetch(hResult))
   {
      char *packedTable = DBGetFieldUTF8(hResult, 1, nullptr, 0);
      if (packedTable == nullptr)
         continue;
      Table *table = Table::createFromPackedXML(packedTable);
      MemFree(packedTable);
      if (table == nullptr)
         continue;

      int row = table->findRowByInstance(instance);
      int col = table->getColumnIndex(column);
      if ((row != -1) && (col != -1))
      {
         Timestamp timestamp = DBGetFieldTimestamp(hResult, 0);
         if (bucketSizeMs > 0)
         {
            double value;
            if (GetTableCellAsDouble(*table, row, col, &value))
            {
               int64_t sampleBucket = timestamp.asMilliseconds() / bucketSizeMs * bucketSizeMs;
               if ((count > 0) && (sampleBucket != bucketStart))
               {
                  flushBucket();
                  count = 0;
               }
               if (count == 0)
               {
                  bucketStart = sampleBucket;
                  sum = minValue = maxValue = value;
               }
               else
               {
                  sum += value;
                  minValue = std::min(minValue, value);
                  maxValue = std::max(maxValue, value);
               }
               count++;
            }
         }
         else
         {
            json_t *dataPoint = json_object();
            json_object_set_new(dataPoint, "timestamp", timestamp.asJson());
            json_object_set_new(dataPoint, "value", json_string_t(table->getAsString(row, col, L"")));
            json_array_append_new(values, dataPoint);
         }
      }
      delete table;
   }

   if (count > 0)
      flushBucket();
}

/**
 * Read full table history of table DCI from result of tdata select
 */
static void ReadFullTableHistory(DB_UNBUFFERED_RESULT hResult, json_t *values)
{
   while(DBFetch(hResult))
   {
      char *packedTable = DBGetFieldUTF8(hResult, 1, nullptr, 0);
      if (packedTable == nullptr)
         continue;
      Table *table = Table::createFromPackedXML(packedTable);
      MemFree(packedTable);
      if (table == nullptr)
         continue;

      json_t *dataPoint = json_object();
      json_object_set_new(dataPoint, "timestamp", DBGetFieldTimestamp(hResult, 0).asJson());
      json_object_set_new(dataPoint, "table", TableToJson(*table));
      json_array_append_new(values, dataPoint);
      delete table;
   }
}

/**
 * Handler for /v1/objects/:object-id/data-collection/:dci-id/history
 */
int H_DataCollectionHistory(Context *context)
{
   uint32_t objectId = context->getPlaceholderValueAsUInt32(_T("object-id"));
   if (objectId == 0)
      return 400;

   shared_ptr<NetObj> object = FindObjectById(objectId);
   if (object == nullptr)
      return 404;

   if (!object->checkAccessRights(context->getUserId(), OBJECT_ACCESS_READ))
      return 403;

   if (!object->isDataCollectionTarget())
   {
      context->setErrorResponse("Object is not data collection target");
      return 400;
   }

   uint32_t dciId = context->getPlaceholderValueAsUInt32(_T("dci-id"));
   if (dciId == 0)
      return 400;

   shared_ptr<DCObject> dci = static_cast<DataCollectionTarget&>(*object).getDCObjectById(dciId, context->getUserId());
   if (dci == nullptr)
   {
      context->setErrorResponse("Invalid DCI ID");
      return 404;
   }

   int dciType = dci->getType();
   if ((dciType != DCO_TYPE_ITEM) && (dciType != DCO_TYPE_TABLE))
   {
      context->setErrorResponse("This endpoint can be used only for single-value and table DCIs");
      return 400;
   }

   int32_t historicalDataTypeCode = context->getQueryParameterAsInt32("historicalDataType", HDT_PROCESSED);
   if ((historicalDataTypeCode < HDT_PROCESSED) || (historicalDataTypeCode > HDT_FULL_TABLE))
   {
      context->setErrorResponse("Invalid historical data type");
      return 400;
   }
   HistoricalDataType historicalDataType = static_cast<HistoricalDataType>(historicalDataTypeCode);

   const char *columnParameter = context->getQueryParameter("column");
   const char *instanceParameter = context->getQueryParameter("instance");
   if (dciType == DCO_TYPE_ITEM)
   {
      if (historicalDataType == HDT_FULL_TABLE)
      {
         context->setErrorResponse("Full table history is available only for table DCIs");
         return 400;
      }
   }
   else
   {
      if ((historicalDataType == HDT_RAW) || (historicalDataType == HDT_RAW_AND_PROCESSED))
      {
         context->setErrorResponse("Raw values are not available for table DCIs");
         return 400;
      }
      if ((historicalDataType == HDT_PROCESSED) && ((columnParameter == nullptr) || (*columnParameter == 0) || (instanceParameter == nullptr)))
      {
         context->setErrorResponse("Parameters column and instance are required for table DCI history");
         return 400;
      }
   }
   String column(CHECK_NULL_EX_A(columnParameter), "utf8");
   String instance(CHECK_NULL_EX_A(instanceParameter), "utf8");

   uint32_t maxRows = context->getQueryParameterAsUInt32("maxRows");
   uint32_t maxDataPoints = context->getQueryParameterAsUInt32("maxDataPoints");
   Timestamp timeFrom = Timestamp::fromTime(context->getQueryParameterAsTime("timeFrom"));
   Timestamp timeTo = Timestamp::fromTime(context->getQueryParameterAsTime("timeTo"));
   DciTier requestedTier = ParseDciTierParameter(context->getQueryParameter("tier"));
   DciAggregationFunction aggFunction = ParseDciAggregationFunction(context->getQueryParameter("function"));

   if ((maxRows == 0) || (maxRows > MAX_DCI_DATA_RECORDS))
      maxRows = MAX_DCI_DATA_RECORDS;

   // Tier dispatch: identical heuristic to the NXCP path so behavior matches the desktop client.
   // Table DCIs are always served from the raw tier. Hourly and daily tiers hold aggregates of
   // processed values only, so requests for raw values are served from the raw tier as well.
   int autoSelectThreshold = ConfigReadInt(L"DataCollection.Aggregation.MaxAutoSelectPoints", 5000);
   DciTier resolvedTier = ResolveDciTier((historicalDataType == HDT_PROCESSED) ? requestedTier : DCI_TIER_RAW, *dci, dciType,
            timeFrom.isNull() ? 0 : timeFrom.asMilliseconds(),
            timeTo.isNull() ? 0 : timeTo.asMilliseconds(),
            static_cast<DataCollectionTarget&>(*object).getRuntimeFlags(), autoSelectThreshold);

   // On-the-fly bucketing only applies to the raw path. Tier reads pull pre-rolled buckets.
   // Raw values are bucketed by their own data type; raw and processed values together are not bucketed.
   bool isNumeric;
   if (dciType == DCO_TYPE_ITEM)
   {
      if (historicalDataType == HDT_PROCESSED)
         isNumeric = (static_cast<DCItem&>(*dci).getTransformedDataType() != DCI_DT_STRING);
      else if (historicalDataType == HDT_RAW)
         isNumeric = (static_cast<DCItem&>(*dci).getDataType() != DCI_DT_STRING);
      else
         isNumeric = false;
   }
   else
      isNumeric = (historicalDataType == HDT_PROCESSED) && (static_cast<DCTable&>(*dci).getColumnDataType(column) != DCI_DT_STRING);
   bool useAggregation = (resolvedTier == DCI_TIER_RAW) && (maxDataPoints > 0) && isNumeric &&
      !timeFrom.isNull() && !timeTo.isNull() &&
      (timeTo.asMilliseconds() > timeFrom.asMilliseconds());

   // Table samples are bucketed while reading, so all samples in the time range are needed
   if (useAggregation && (dciType == DCO_TYPE_TABLE))
      maxRows = MAX_DCI_DATA_RECORDS;

   Timestamp lastValueTimestamp = Timestamp::fromTime(0);
   shared_ptr<Table> lastValue = (dciType == DCO_TYPE_TABLE) ? static_cast<DCTable&>(*dci).getLastValue(&lastValueTimestamp) : shared_ptr<Table>();

   json_t *response = json_object();
   json_object_set_new(response, "description", json_string_t(dci->getDescription()));
   if (dciType == DCO_TYPE_ITEM)
   {
      json_object_set_new(response, "unitName", json_string_t(static_cast<DCItem&>(*dci).getUnitName()));
   }
   else
   {
      int unitColumn = (lastValue != nullptr) ? lastValue->getColumnIndex(column) : -1;
      json_object_set_new(response, "unitName", json_string_t((unitColumn != -1) ? lastValue->getColumnDefinition(unitColumn)->getUnitName() : L""));
   }
   json_object_set_new(response, "tierServed", json_string(DciTierName(resolvedTier)));

   // Interval for gap detection: push, OTLP and computed DCIs have no polling interval
   int dataSource = dci->getDataSource();
   json_object_set_new(response, "pollingInterval",
      json_integer(((dataSource != DS_PUSH_AGENT) && (dataSource != DS_OTLP) && (dataSource != DS_COMPUTED)) ? dci->getEffectivePollingInterval() : 0));
   json_object_set_new(response, "storeChangesOnly", json_boolean(dci->isStoreChangesOnly()));

   // Retention time by storage tier, only for tiers that hold data for this DCI
   DciRetentionInfo retentionInfo = GetDciRetentionInfo(*dci, static_cast<DataCollectionTarget&>(*object).getRuntimeFlags());
   json_t *retention = json_object();
   if (retentionInfo.raw > 0)
      json_object_set_new(retention, "raw", json_integer(retentionInfo.raw));
   if (retentionInfo.hourly > 0)
      json_object_set_new(retention, "hourly", json_integer(retentionInfo.hourly));
   if (retentionInfo.daily > 0)
      json_object_set_new(retention, "daily", json_integer(retentionInfo.daily));
   json_object_set_new(response, "retention", retention);

   // Sparse list of samples with non-default attributes (quality, bounds, completeness, method)
   if (context->getQueryParameterAsBoolean("attributes") && (dciType == DCO_TYPE_ITEM))
   {
      json_t *attributes = ReadSampleAttributesAsJson(dci->getId(), timeFrom.isNull() ? 0 : timeFrom.asMilliseconds(),
            timeTo.isNull() ? INT64_MAX : timeTo.asMilliseconds(), MAX_DCI_DATA_RECORDS);
      if (attributes == nullptr)
      {
         json_decref(response);
         context->setErrorResponse("Database failure");
         return 500;
      }
      json_object_set_new(response, "sampleAttributes", attributes);
   }

   json_t *values = json_array();
   json_object_set_new(response, "values", values);

   // If only last value requested, try to get it from cache first (raw path only)
   if ((resolvedTier == DCI_TIER_RAW) && !useAggregation && (maxRows == 1) && timeTo.isNull() && (historicalDataType == HDT_PROCESSED))
   {
      if (dciType == DCO_TYPE_ITEM)
      {
         ItemValue *v = static_cast<DCItem&>(*dci).getInternalLastValue();
         if (v != nullptr)
         {
            json_t *dataPoint = json_object();
            json_object_set_new(dataPoint, "timestamp", v->getTimeStamp().asJson());
            json_object_set_new(dataPoint, "value", json_string_t(v->getString()));
            json_array_append_new(values, dataPoint);
            delete v;

            context->setResponseData(response);
            json_decref(response);
            return 200;
         }
      }
      else if (lastValue != nullptr)
      {
         int row = lastValue->findRowByInstance(instance);
         int col = lastValue->getColumnIndex(column);
         if ((row != -1) && (col != -1))
         {
            json_t *dataPoint = json_object();
            json_object_set_new(dataPoint, "timestamp", lastValueTimestamp.asJson());
            json_object_set_new(dataPoint, "value", json_string_t(lastValue->getAsString(row, col, L"")));
            json_array_append_new(values, dataPoint);

            context->setResponseData(response);
            json_decref(response);
            return 200;
         }
      }
   }

   // Tier reads filter on bucket_start (idata_1h_<N>/idata_1d_<N> or unified TSDB views) which is
   // stored as a millisecond bigint on non-TSDB and timestamptz on TSDB. The raw path keeps the
   // existing idata_timestamp/tdata_timestamp predicates so on-the-fly bucketing and full-table reads still work.
   wchar_t condition[256] = L"";
   if (resolvedTier != DCI_TIER_RAW)
   {
      if (g_dbSyntax == DB_SYNTAX_TSDB)
      {
         if (!timeFrom.isNull())
            wcscpy(condition, L" AND bucket_start>=ms_to_timestamptz(?)");
         if (!timeTo.isNull())
            wcscat(condition, L" AND bucket_start<=ms_to_timestamptz(?)");
      }
      else
      {
         if (!timeFrom.isNull())
            wcscpy(condition, L" AND bucket_start>=?");
         if (!timeTo.isNull())
            wcscat(condition, L" AND bucket_start<=?");
      }
   }
   else
   {
      const wchar_t *timestampColumn = (dciType == DCO_TYPE_TABLE) ? L"tdata_timestamp" : L"idata_timestamp";
      const wchar_t *placeholder = ((g_dbSyntax == DB_SYNTAX_TSDB) && (g_flags & AF_SINGLE_TABLE_PERF_DATA)) ? L"ms_to_timestamptz(?)" : L"?";
      size_t len = 0;
      if (!timeFrom.isNull())
         len = _sntprintf(condition, 256, L" AND %s>=%s", timestampColumn, placeholder);
      if (!timeTo.isNull())
         _sntprintf(&condition[len], 256 - len, L" AND %s<=%s", timestampColumn, placeholder);
   }

   bool success = false;
   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();

   DB_STATEMENT hStmt;
   int64_t bucketSizeMs = useAggregation ? CalculateAggregationBucketSize(timeFrom.asMilliseconds(), timeTo.asMilliseconds(), maxDataPoints) : 0;
   if (resolvedTier != DCI_TIER_RAW)
   {
      hStmt = PrepareTieredDataSelect(hdb, objectId, resolvedTier, aggFunction, maxRows, condition);
   }
   else if (useAggregation && (dciType == DCO_TYPE_ITEM))
   {
      hStmt = PrepareAggregatedDataSelect(hdb, *dci, bucketSizeMs, historicalDataType, condition);
   }
   else
   {
      hStmt = PrepareDataSelect(hdb, *dci, maxRows, historicalDataType, condition);
   }

   if (hStmt != nullptr)
   {
      int pos = 1;
      DBBind(hStmt, pos++, DB_SQLTYPE_INTEGER, dci->getId());
      if (!timeFrom.isNull())
         DBBind(hStmt, pos++, DB_SQLTYPE_BIGINT, timeFrom);
      if (!timeTo.isNull())
         DBBind(hStmt, pos++, DB_SQLTYPE_BIGINT, timeTo);

      DB_UNBUFFERED_RESULT hResult = DBSelectPreparedUnbuffered(hStmt);
      if (hResult != nullptr)
      {
         if (useAggregation)
         {
            json_object_set_new(response, "aggregated", json_true());
            json_object_set_new(response, "bucketSize", json_integer(bucketSizeMs));
         }

         if (resolvedTier != DCI_TIER_RAW)
         {
            // Tier shape: bucket_start (ms), value(s), sample_count. Column index of sample_count
            // depends on whether MINMAX returned one or three value columns — see GetTierColumnList.
            json_object_set_new(response, "aggregated", json_true());
            const char *valueKey = "avg";
            if (aggFunction == DCI_HAGG_MIN)
               valueKey = "min";
            else if (aggFunction == DCI_HAGG_MAX)
               valueKey = "max";
            int sampleCountColumn = (aggFunction == DCI_HAGG_MINMAX) ? 4 : 2;
            while(DBFetch(hResult))
            {
               json_t *dataPoint = json_object();
               json_object_set_new(dataPoint, "timestamp", DBGetFieldTimestamp(hResult, 0).asJson());
               if (aggFunction == DCI_HAGG_MINMAX)
               {
                  json_object_set_new(dataPoint, "avg", json_real(DBGetFieldDouble(hResult, 1)));
                  json_object_set_new(dataPoint, "min", json_real(DBGetFieldDouble(hResult, 2)));
                  json_object_set_new(dataPoint, "max", json_real(DBGetFieldDouble(hResult, 3)));
               }
               else
               {
                  json_object_set_new(dataPoint, valueKey, json_real(DBGetFieldDouble(hResult, 1)));
               }
               json_object_set_new(dataPoint, "sampleCount", json_integer(DBGetFieldLong(hResult, sampleCountColumn)));
               json_array_append_new(values, dataPoint);
            }
         }
         else if (dciType == DCO_TYPE_TABLE)
         {
            if (historicalDataType == HDT_FULL_TABLE)
               ReadFullTableHistory(hResult, values);
            else
               ReadTableCellHistory(hResult, values, column, instance, bucketSizeMs);
         }
         else if (useAggregation)
         {
            while(DBFetch(hResult))
            {
               json_t *dataPoint = json_object();
               json_object_set_new(dataPoint, "timestamp", DBGetFieldTimestamp(hResult, 0).asJson());
               json_object_set_new(dataPoint, "avg", json_real(DBGetFieldDouble(hResult, 1)));
               json_object_set_new(dataPoint, "min", json_real(DBGetFieldDouble(hResult, 2)));
               json_object_set_new(dataPoint, "max", json_real(DBGetFieldDouble(hResult, 3)));
               json_array_append_new(values, dataPoint);
            }
         }
         else
         {
            wchar_t textBuffer[MAX_DCI_STRING_VALUE];
            while(DBFetch(hResult))
            {
               json_t *dataPoint = json_object();
               json_object_set_new(dataPoint, "timestamp", DBGetFieldTimestamp(hResult, 0).asJson());
               json_object_set_new(dataPoint, "value", json_string_t(DBGetField(hResult, 1, textBuffer, MAX_DCI_STRING_VALUE)));
               if (historicalDataType == HDT_RAW_AND_PROCESSED)
                  json_object_set_new(dataPoint, "rawValue", json_string_t(DBGetField(hResult, 2, textBuffer, MAX_DCI_STRING_VALUE)));
               json_array_append_new(values, dataPoint);
            }
         }
         DBFreeResult(hResult);
         success = true;
      }
      DBFreeStatement(hStmt);
   }
   DBConnectionPoolReleaseConnection(hdb);

   if (!success)
   {
      context->setErrorResponse("Database failure");
      json_decref(response);
      return 500;
   }

   context->setResponseData(response);
   json_decref(response);
   return 200;
}

/**
 * Handler for /v1/objects/:object-id/data-collection/:dci-id/table-value
 * Returns last collected value of table DCI
 */
int H_DataCollectionTableValue(Context *context)
{
   uint32_t objectId = context->getPlaceholderValueAsUInt32(_T("object-id"));
   if (objectId == 0)
      return 400;

   shared_ptr<NetObj> object = FindObjectById(objectId);
   if (object == nullptr)
      return 404;

   if (!object->checkAccessRights(context->getUserId(), OBJECT_ACCESS_READ))
      return 403;

   if (!object->isDataCollectionTarget())
   {
      context->setErrorResponse("Object is not data collection target");
      return 400;
   }

   uint32_t dciId = context->getPlaceholderValueAsUInt32(_T("dci-id"));
   if (dciId == 0)
      return 400;

   shared_ptr<DCObject> dci = static_cast<DataCollectionTarget&>(*object).getDCObjectById(dciId, context->getUserId());
   if (dci == nullptr)
   {
      context->setErrorResponse("Invalid DCI ID");
      return 404;
   }

   if (dci->getType() != DCO_TYPE_TABLE)
   {
      context->setErrorResponse("This endpoint can be used only for table DCIs");
      return 400;
   }

   Timestamp timestamp = Timestamp::fromTime(0);
   shared_ptr<Table> table = static_cast<DCTable&>(*dci).getLastValue(&timestamp);

   json_t *response = json_object();
   json_object_set_new(response, "id", json_integer(dciId));
   json_object_set_new(response, "description", json_string_t(dci->getDescription()));
   json_object_set_new(response, "status", json_integer(dci->matchClusterResource() ? dci->getStatus() : ITEM_STATUS_DISABLED)); // show resource-bound DCIs as inactive if cluster resource is not on this node
   json_object_set_new(response, "errorCount", json_integer(dci->getErrorCount()));
   json_object_set_new(response, "lastCollectionError", json_string(DataCollectionErrorName(dci->getLastCollectionError())));
   json_object_set_new(response, "noValue", json_boolean(!dci->hasValue()));
   if (table != nullptr)
   {
      json_object_set_new(response, "timestamp", timestamp.asJson());
      json_object_set_new(response, "table", TableToJson(*table));
   }
   else
   {
      json_object_set_new(response, "timestamp", json_null());
      json_object_set_new(response, "table", json_null());
   }

   context->setResponseData(response);
   json_decref(response);
   return 200;
}

/**
 * Handler for /v1/objects/:object-id/data-collection/current-values
 * Returns current values for all DCIs of given object
 */
int H_DataCollectionCurrentValues(Context *context)
{
   uint32_t objectId = context->getPlaceholderValueAsUInt32(_T("object-id"));
   if (objectId == 0)
      return 400;

   shared_ptr<NetObj> object = FindObjectById(objectId);
   if (object == nullptr)
      return 404;

   if (!object->checkAccessRights(context->getUserId(), OBJECT_ACCESS_READ))
      return 403;

   if (!object->isDataCollectionTarget())
   {
      context->setErrorResponse("Object is not data collection target");
      return 400;
   }

   json_t *response = json_object();
   json_object_set_new(response, "objectId", json_integer(objectId));
   json_object_set_new(response, "objectName", json_string_t(object->getName()));

   json_t *values = json_array();
   static_cast<DataCollectionTarget&>(*object).getDataCollectionSummary(values, false, false, false, context->getUserId());
   json_object_set_new(response, "values", values);

   context->setResponseData(response);
   json_decref(response);
   return 200;
}

/**
 * Maximum number of items accepted by POST /v1/data-collection/current-values
 */
#define MAX_BULK_DCI_ITEMS   500

/**
 * Get positive 32 bit identifier from given JSON object field (0 if missing or invalid)
 */
static uint32_t GetPositiveId(json_t *object, const char *tag)
{
   json_t *value = json_object_get(object, tag);
   json_int_t id = json_is_integer(value) ? json_integer_value(value) : 0;
   return ((id > 0) && (id <= static_cast<json_int_t>(UINT32_MAX))) ? static_cast<uint32_t>(id) : 0;
}

/**
 * Replace data type, value, and timestamp in last value document with the value of given table
 * cell. Missing cell is reported the same way as DCI without collected value.
 */
static void SetTableCellValue(json_t *value, DCTable *table, const char *column, const char *instance)
{
   Timestamp timestamp;
   shared_ptr<Table> lastValue = table->getLastValue(&timestamp);
   int columnIndex = -1, rowIndex = -1;
   if (lastValue != nullptr)
   {
      wchar_t columnName[MAX_COLUMN_NAME], instanceName[1024];
      utf8_to_wchar(column, -1, columnName, MAX_COLUMN_NAME);
      utf8_to_wchar(instance, -1, instanceName, 1024);
      columnIndex = lastValue->getColumnIndex(columnName);
      rowIndex = lastValue->findRowByInstance(instanceName);
   }
   if ((columnIndex < 0) || (rowIndex < 0))
   {
      json_object_set_new(value, "timestamp", json_null());
      return;
   }

   json_object_set_new(value, "dataType", json_string_w(CodeToText(lastValue->getColumnDataType(columnIndex), g_dciDataTypeNames, L"int32")));
   json_object_set_new(value, "value", json_string_t(lastValue->getAsString(rowIndex, columnIndex, L"")));
   json_object_set_new(value, "timestamp", timestamp.asJson());
}

/**
 * Item of bulk DCI last values request
 */
struct BulkDciItem
{
   uint32_t objectId;
   uint32_t dciId;
   const char *column;     // Empty if table cell is not selected
   const char *instance;   // Empty if table cell is not selected
};

/**
 * Object referenced by bulk DCI last values request and caller's access to it
 */
struct BulkDciObject
{
   shared_ptr<NetObj> object;
   bool read;
   bool delegatedRead;
};

/**
 * Add entry for request item that cannot be served to error list
 */
static void AddBulkDciError(json_t *errors, int index, const char *reason)
{
   json_t *error = json_object();
   json_object_set_new(error, "index", json_integer(index));
   json_object_set_new(error, "reason", json_string(reason));
   json_array_append_new(errors, error);
}

/**
 * Handler for POST /v1/data-collection/current-values - last values of given list of DCIs
 */
int H_DataCollectionCurrentValuesBulk(Context *context)
{
   json_t *request = context->getRequestDocument();
   if (request == nullptr)
   {
      nxlog_debug_tag(DEBUG_TAG_WEBAPI, 6, L"H_DataCollectionCurrentValuesBulk: empty request");
      return 400;
   }

   json_t *items = json_object_get(request, "items");
   if (!json_is_array(items))
   {
      context->setErrorResponse("Missing or invalid \"items\" array");
      return 400;
   }
   if (json_array_size(items) > MAX_BULK_DCI_ITEMS)
   {
      char message[64];
      snprintf(message, sizeof(message), "Too many items (maximum is %d)", MAX_BULK_DCI_ITEMS);
      context->setErrorResponse(message);
      return 400;
   }

   StructArray<BulkDciItem> requestItems(static_cast<int>(json_array_size(items)));
   size_t index;
   json_t *item;
   json_array_foreach(items, index, item)
   {
      BulkDciItem *requestItem = requestItems.addPlaceholder();
      requestItem->objectId = GetPositiveId(item, "objectId");
      requestItem->dciId = GetPositiveId(item, "dciId");
      if ((requestItem->objectId == 0) || (requestItem->dciId == 0))
      {
         context->setErrorResponse("Each item must have positive integer \"objectId\" and \"dciId\"");
         return 400;
      }
      requestItem->column = json_object_get_string_utf8(item, "column", "");
      requestItem->instance = json_object_get_string_utf8(item, "instance", "");
      if ((*requestItem->column == 0) != (*requestItem->instance == 0))
      {
         context->setErrorResponse("Table cell selection requires both \"column\" and \"instance\"");
         return 400;
      }
   }

   uint32_t userId = context->getUserId();

   shared_ptr<NetObj> delegate;
   json_t *delegateValue = json_object_get(request, "delegate");
   if ((delegateValue != nullptr) && !json_is_null(delegateValue))
   {
      uint32_t delegateId = GetPositiveId(request, "delegate");
      if (delegateId == 0)
      {
         context->setErrorResponse("Invalid \"delegate\" object ID");
         return 400;
      }
      delegate = FindObjectById(delegateId);
      if (delegate == nullptr)
      {
         context->setErrorResponse("Delegate object not found");
         return 404;
      }
      if (!delegate->checkAccessRights(userId, OBJECT_ACCESS_READ))
      {
         context->writeAuditLog(AUDIT_OBJECTS, false, delegateId, L"Access denied on reading DCI values through network map or dashboard");
         return 403;
      }
      if (!delegate->isDelegate())
      {
         context->setErrorResponse("Delegate object must be a network map or dashboard");
         return 400;
      }
   }

   std::map<uint32_t, BulkDciObject> objects;
   json_t *values = json_array();
   json_t *errors = json_array();
   for(int i = 0; i < requestItems.size(); i++)
   {
      BulkDciItem *requestItem = requestItems.get(i);

      auto it = objects.find(requestItem->objectId);
      if (it == objects.end())
      {
         BulkDciObject entry;
         entry.object = FindObjectById(requestItem->objectId);
         entry.read = (entry.object != nullptr) && entry.object->checkAccessRights(userId, OBJECT_ACCESS_READ);
         entry.delegatedRead = !entry.read && (delegate != nullptr) && (entry.object != nullptr) && entry.object->checkAccessRights(userId, OBJECT_ACCESS_DELEGATED_READ);
         it = objects.insert(std::make_pair(requestItem->objectId, entry)).first;
      }
      const BulkDciObject& o = it->second;

      if (o.object == nullptr)
      {
         AddBulkDciError(errors, i, "Object not found");
         continue;
      }
      if (!o.read && !(o.delegatedRead && delegate->getAsDelegate()->containsDci(requestItem->dciId)))
      {
         AddBulkDciError(errors, i, "Access denied");
         continue;
      }
      if (!o.object->isDataCollectionTarget())
      {
         AddBulkDciError(errors, i, "Object is not data collection target");
         continue;
      }

      shared_ptr<DCObject> dco = static_cast<DataCollectionTarget&>(*o.object).getDCObjectById(requestItem->dciId, userId);
      if (dco == nullptr)
      {
         AddBulkDciError(errors, i, "DCI not found");
         continue;
      }

      json_t *value = dco->lastValueToJSON();
      json_object_set_new(value, "index", json_integer(i));
      if ((*requestItem->column != 0) && (dco->getType() == DCO_TYPE_TABLE))
         SetTableCellValue(value, static_cast<DCTable*>(dco.get()), requestItem->column, requestItem->instance);
      json_array_append_new(values, value);
   }

   json_t *output = json_object();
   json_object_set_new(output, "values", values);
   json_object_set_new(output, "errors", errors);
   context->setResponseData(output);
   json_decref(output);
   return 200;
}

/**
 * Handler for /v1/objects/:object-id/data-collection/performance-view
 * Returns list of DCIs configured for performance view
 */
int H_PerformanceViewDCIs(Context *context)
{
   uint32_t objectId = context->getPlaceholderValueAsUInt32(_T("object-id"));
   if (objectId == 0)
      return 400;

   shared_ptr<NetObj> object = FindObjectById(objectId);
   if (object == nullptr)
      return 404;

   if (!object->checkAccessRights(context->getUserId(), OBJECT_ACCESS_READ))
      return 403;

   if (!object->isDataCollectionTarget())
   {
      context->setErrorResponse("Object is not data collection target");
      return 400;
   }

   json_t *response = json_object();
   json_t *dcis = json_array();
   static_cast<DataCollectionTarget&>(*object).getPerfTabDCIList(dcis, context->getUserId());
   json_object_set_new(response, "dcis", dcis);

   context->setResponseData(response);
   json_decref(response);
   return 200;
}

/**
 * Get metrics with given origin available for data collection on object
 */
static int GetAvailableMetrics(Context *context, int origin)
{
   uint32_t objectId = context->getPlaceholderValueAsUInt32(_T("object-id"));
   if (objectId == 0)
      return 400;

   shared_ptr<NetObj> object = FindObjectById(objectId);
   if (object == nullptr)
      return 404;

   if (!object->checkAccessRights(context->getUserId(), OBJECT_ACCESS_READ))
      return 403;

   json_t *response = GetAvailableMetricsAsJson(*object, origin);
   if (response == nullptr)
   {
      context->setErrorResponse("Object does not provide metric lists");
      return 400;
   }

   context->setResponseData(response);
   json_decref(response);
   return 200;
}

/**
 * Handler for /v1/objects/:object-id/data-collection/available-metrics/agent
 */
int H_AvailableAgentMetrics(Context *context)
{
   return GetAvailableMetrics(context, DS_NATIVE_AGENT);
}

/**
 * Handler for /v1/objects/:object-id/data-collection/available-metrics/device-driver
 */
int H_AvailableDeviceDriverMetrics(Context *context)
{
   return GetAvailableMetrics(context, DS_DEVICE_DRIVER);
}

/**
 * Handler for /v1/objects/:object-id/data-collection/available-metrics/bacnet
 * Reads objects of BACnet device represented by node or sensor
 */
int H_AvailableBACnetMetrics(Context *context)
{
   uint32_t objectId = context->getPlaceholderValueAsUInt32(L"object-id");
   if (objectId == 0)
      return 400;

   shared_ptr<NetObj> object = FindObjectById(objectId);
   if (object == nullptr)
      return 404;

   if (!object->checkAccessRights(context->getUserId(), OBJECT_ACCESS_READ_AGENT))
      return 403;

   ObjectArray<BACnetObjectInfo> objects(64, 64, Ownership::True);
   uint32_t rcc = ReadBACnetDeviceObjects(*object, &objects);
   if (rcc == RCC_INCOMPATIBLE_OPERATION)
   {
      context->setErrorResponse("Object is not a BACnet device");
      return 400;
   }
   if (rcc != RCC_SUCCESS)
   {
      context->setErrorResponse("Cannot read objects of BACnet device");
      return 502;
   }

   json_t *list = json_array();
   for(int i = 0; i < objects.size(); i++)
   {
      BACnetObjectInfo *o = objects.get(i);
      json_t *json = json_object();
      json_object_set_new(json, "reference", json_string_t(o->id.toString()));
      json_object_set_new(json, "type", json_integer(o->id.type));
      const wchar_t *typeName = BACnetObjectTypeName(o->id.type);
      json_object_set_new(json, "typeName", (typeName != nullptr) ? json_string_t(typeName) : json_null());
      json_object_set_new(json, "instance", json_integer(o->id.instance));
      json_object_set_new(json, "name", json_string_t(o->name));
      json_object_set_new(json, "description", json_string_t(o->description));
      json_object_set_new(json, "units", (o->units >= 0) ? json_integer(o->units) : json_null());
      const wchar_t *unitsName = (o->units >= 0) ? BACnetEngineeringUnitsName(o->units) : nullptr;
      json_object_set_new(json, "unitsName", (unitsName != nullptr) ? json_string_t(unitsName) : json_null());
      json_object_set_new(json, "presentValue", json_string_t(o->presentValue));
      json_object_set_new(json, "dataType", json_string_w(CodeToText(GetBACnetObjectDataType(o->id.type), g_dciDataTypeNames, L"string")));
      json_array_append_new(list, json);
   }

   json_t *response = json_object();
   json_object_set_new(response, "objects", list);
   context->setResponseData(response);
   json_decref(response);
   return 200;
}

/**
 * Validate common parameters of metric or table query request (object ID, origin and name). On success returns
 * data collection target and fills origin and name. On failure returns nullptr and writes HTTP status code to *httpCode.
 */
static shared_ptr<DataCollectionTarget> PrepareMetricQuery(Context *context, int *origin, wchar_t *name, int *httpCode)
{
   uint32_t objectId = context->getPlaceholderValueAsUInt32(L"object-id");
   if (objectId == 0)
   {
      *httpCode = 400;
      return shared_ptr<DataCollectionTarget>();
   }

   const char *originName = context->getQueryParameter("origin");
   const char *metricName = context->getQueryParameter("name");
   if ((originName == nullptr) || (*originName == 0) || (metricName == nullptr) || (*metricName == 0))
   {
      context->setErrorResponse("Both origin and name query parameters are required");
      *httpCode = 400;
      return shared_ptr<DataCollectionTarget>();
   }

   *origin = CodeFromText(String(originName, "utf8"), g_dciOriginNames, -1);
   if (*origin == -1)
   {
      context->setErrorResponse("Invalid origin");
      *httpCode = 400;
      return shared_ptr<DataCollectionTarget>();
   }

   shared_ptr<NetObj> object = FindObjectById(objectId);
   if (object == nullptr)
   {
      *httpCode = 404;
      return shared_ptr<DataCollectionTarget>();
   }

   if (!object->checkAccessRights(context->getUserId(), OBJECT_ACCESS_READ))
   {
      *httpCode = 403;
      return shared_ptr<DataCollectionTarget>();
   }

   if (!object->isDataCollectionTarget())
   {
      context->setErrorResponse("Object is not data collection target");
      *httpCode = 400;
      return shared_ptr<DataCollectionTarget>();
   }

   utf8_to_wchar(metricName, -1, name, MAX_PARAM_NAME - 1);
   name[MAX_PARAM_NAME - 1] = 0;
   return static_pointer_cast<DataCollectionTarget>(object);
}

/**
 * Convert RCC returned by metric or table query to HTTP status code (0 on success) and set error response
 */
static int MetricQueryResultToHttpCode(Context *context, uint32_t rcc)
{
   switch(rcc)
   {
      case RCC_SUCCESS:
         return 0;
      case RCC_ACCESS_DENIED:
         return 403;
      case RCC_INCOMPATIBLE_OPERATION:
         context->setErrorResponse("Origin is not supported for this object");
         return 400;
      case RCC_DCI_NOT_SUPPORTED:
         context->setErrorResponse("Metric is not supported");
         return 404;
      case RCC_NO_SUCH_INSTANCE:
         context->setErrorResponse("No such instance");
         return 404;
      case RCC_COMM_FAILURE:
         context->setErrorResponse("Cannot communicate with data source");
         return 503;
      default:
         context->setErrorResponse("Cannot read metric value from data source");
         return 502;
   }
}

/**
 * Handler for GET /v1/objects/:object-id/data-collection/query-metric
 * Reads current value of a single metric directly from its source, bypassing data collection
 */
int H_QueryMetric(Context *context)
{
   int origin, httpCode;
   wchar_t name[MAX_PARAM_NAME];
   shared_ptr<DataCollectionTarget> target = PrepareMetricQuery(context, &origin, name, &httpCode);
   if (target == nullptr)
      return httpCode;

   wchar_t value[MAX_RESULT_LENGTH];
   httpCode = MetricQueryResultToHttpCode(context, target->getMetricForClient(origin, context->getUserId(), name, value, MAX_RESULT_LENGTH));
   if (httpCode != 0)
      return httpCode;

   json_t *response = json_object();
   json_object_set_new(response, "value", json_string_w(value));
   context->setResponseData(response);
   json_decref(response);
   return 200;
}

/**
 * Handler for GET /v1/objects/:object-id/data-collection/query-table
 * Reads current value of a table metric directly from its source, bypassing data collection
 */
int H_QueryTable(Context *context)
{
   int origin, httpCode;
   wchar_t name[MAX_PARAM_NAME];
   shared_ptr<DataCollectionTarget> target = PrepareMetricQuery(context, &origin, name, &httpCode);
   if (target == nullptr)
      return httpCode;

   shared_ptr<Table> table;
   httpCode = MetricQueryResultToHttpCode(context, target->getTableForClient(origin, context->getUserId(), name, &table));
   if (httpCode != 0)
      return httpCode;

   json_t *response = json_object();
   json_object_set_new(response, "table", (table != nullptr) ? TableToJson(*table) : json_null());
   context->setResponseData(response);
   json_decref(response);
   return 200;
}

/**
 * Set error response for given element of data push request and return HTTP status code to be
 * returned by handler. Element index allows client to identify offending element in a batch.
 */
int PushDataError(Context *context, size_t index, int httpCode, const char *reason)
{
   json_t *response = json_object();
   json_object_set_new(response, "reason", json_string(reason));
   json_object_set_new(response, "index", json_integer(static_cast<json_int_t>(index)));
   context->setResponseData(response);
   json_decref(response);
   return httpCode;
}

/**
 * Convert "value" property of data push request element into DCI value. Returns nullptr if
 * property is missing or has unsupported type.
 */
static wchar_t *GetPushDataValue(json_t *element)
{
   json_t *value = json_object_get(element, "value");

   wchar_t *s;
   if (json_is_string(value))
   {
      s = WideStringFromUTF8String(json_string_value(value));
   }
   else
   {
      wchar_t buffer[64];
      if (json_is_integer(value))
         IntegerToString(static_cast<int64_t>(json_integer_value(value)), buffer);
      else if (json_is_real(value))
         nx_swprintf(buffer, 64, L"%.15g", json_real_value(value));
      else
         return nullptr;
      s = MemCopyStringW(buffer);
   }

   if (wcslen(s) >= MAX_DCI_STRING_VALUE)
      s[MAX_DCI_STRING_VALUE - 1] = 0;
   return s;
}

/**
 * Read optional "timestamp" property of data push request element. Returns false if property is
 * present but cannot be interpreted as a valid timestamp.
 */
static bool GetPushDataTimestamp(json_t *element, Timestamp *timestamp)
{
   json_t *value = json_object_get(element, "timestamp");
   if ((value == nullptr) || json_is_null(value))
      return true;   // Left as null timestamp, server time will be used

   time_t t;
   if (json_is_integer(value))
      t = static_cast<time_t>(json_integer_value(value));
   else if (json_is_string(value))
      t = ParseTimestamp(json_string_value(value), -1);
   else
      return false;

   // Timestamps are stored in database as 32 bit values
   if ((t <= 0) || (t > 0x7FFFFFFF))
      return false;

   *timestamp = Timestamp::fromTime(t);
   return true;
}

/**
 * Check element of data push request (DCI identified by "dciId" or "dciName", "value", optional "timestamp") for given
 * target and add it to the list of values to be pushed. DCI is accessed on behalf of given user. Returns 0 on success;
 * on failure sets error response that includes element index and returns HTTP status code to be sent to the client.
 * DCI created through instance discovery for element addressed by name is not removed if a later check fails.
 */
int AddPushDataElement(Context *context, size_t index, json_t *element, const shared_ptr<DataCollectionTarget>& target, uint32_t userId, ObjectArray<PushDataElement> *values)
{
   // Find DCI either by ID or by name
   shared_ptr<DCObject> dci;
   json_t *dciId = json_object_get(element, "dciId");
   if (json_is_integer(dciId))
   {
      json_int_t id = json_integer_value(dciId);
      if ((id <= 0) || (id > UINT32_MAX))
         return PushDataError(context, index, 400, "Invalid DCI identifier");
      dci = target->getDCObjectById(static_cast<uint32_t>(id), userId);
   }
   else if (json_object_get(element, "dciName") != nullptr)
   {
      wchar_t name[MAX_ITEM_NAME] = L"";
      if (!json_object_update_string(element, "dciName", name, MAX_ITEM_NAME) || (name[0] == 0))
         return PushDataError(context, index, 400, "Invalid DCI name");
      dci = target->getDCObjectByName(name, userId);
      if (dci == nullptr)
      {
         nxlog_debug_tag(DEBUG_TAG_WEBAPI, 5, L"AddPushDataElement: DCI \"%s\" not found on object %s [%u], trying to create one using instance discovery",
            name, target->getName(), target->getId());
         dci = target->createPushDciInstance(name);
      }
   }
   else
   {
      return PushDataError(context, index, 400, "Integer dciId or string dciName must be provided");
   }

   if (dci == nullptr)
      return PushDataError(context, index, 404, "DCI not found");
   if (dci->getType() != DCO_TYPE_ITEM)
      return PushDataError(context, index, 400, "Data can be pushed only to single value DCIs");
   if (dci->getDataSource() != DS_PUSH_AGENT)
      return PushDataError(context, index, 400, "DCI is not configured for data push");

   Timestamp timestamp = Timestamp::fromTime(0);
   if (!GetPushDataTimestamp(element, &timestamp))
      return PushDataError(context, index, 400, "Invalid timestamp");

   wchar_t *value = GetPushDataValue(element);
   if (value == nullptr)
      return PushDataError(context, index, 400, "Value must be a string or a number");

   values->add(new PushDataElement(target, dci, value, timestamp));
   return 0;
}

/**
 * Push checked values to their DCIs
 */
void PushData(const ObjectArray<PushDataElement>& values)
{
   shared_ptr<Table> tableValue;   // Empty pointer to pass to processNewDCValue()
   for(int i = 0; i < values.size(); i++)
   {
      PushDataElement *e = values.get(i);
      Timestamp t = e->timestamp;
      if (t.isNull())
      {
         t = Timestamp::now();
         if (e->dci->getLastValueTimestamp() == t)
         {
            // Prevent multiple values with the same timestamp
            ThreadSleepMs(1);
            t = Timestamp::now();
         }
      }
      e->target->processNewDCValue(e->dci, t, e->value, tableValue, true);
      if (t > e->dci->getLastPollTime())
         e->dci->setLastPollTime(t);
   }
}

/**
 * Handler for POST /v1/push-data
 * Request body is a JSON array of elements, each identifying target object by "objectId" or
 * "objectName", DCI by "dciId" or "dciName", and carrying "value" and optional "timestamp".
 * Whole batch is validated before any value is pushed, so values are either applied completely or
 * not at all. DCIs created through instance discovery for elements addressed by name are created
 * during validation and are not removed if a later element fails.
 */
int H_PushData(Context *context)
{
   json_t *request = context->getRequestDocument();
   if (!json_is_array(request) || (json_array_size(request) == 0))
   {
      context->setErrorResponse("Request body must be a non-empty JSON array");
      return 400;
   }

   ObjectArray<PushDataElement> values(static_cast<int>(json_array_size(request)), 16, Ownership::True);

   size_t index;
   json_t *element;
   json_array_foreach(request, index, element)
   {
      if (!json_is_object(element))
         return PushDataError(context, index, 400, "Push element must be a JSON object");

      // Find target object either by ID or by name
      shared_ptr<DataCollectionTarget> object;
      json_t *objectId = json_object_get(element, "objectId");
      if (json_is_integer(objectId))
      {
         json_int_t id = json_integer_value(objectId);
         if ((id <= 0) || (id > UINT32_MAX))
            return PushDataError(context, index, 400, "Invalid object identifier");
         shared_ptr<NetObj> o = FindObjectById(static_cast<uint32_t>(id));
         if (o == nullptr)
            return PushDataError(context, index, 404, "Target object not found");
         if (!o->isDataCollectionTarget())
            return PushDataError(context, index, 400, "Target object is not a data collection target");
         object = static_pointer_cast<DataCollectionTarget>(o);
      }
      else if (json_object_get(element, "objectName") != nullptr)
      {
         wchar_t name[MAX_OBJECT_NAME] = L"";
         if (!json_object_update_string(element, "objectName", name, MAX_OBJECT_NAME) || (name[0] == 0))
            return PushDataError(context, index, 400, "Invalid object name");
         object = FindDataCollectionTargetByName(name);
         if (object == nullptr)
            return PushDataError(context, index, 404, "Target object not found");
      }
      else
      {
         return PushDataError(context, index, 400, "Integer objectId or string objectName must be provided");
      }

      if (!object->checkAccessRights(context->getUserId(), OBJECT_ACCESS_PUSH_DATA))
         return PushDataError(context, index, 403, "Access denied");

      int httpCode = AddPushDataElement(context, index, element, object, context->getUserId(), &values);
      if (httpCode != 0)
         return httpCode;
   }

   PushData(values);
   return 204;
}
