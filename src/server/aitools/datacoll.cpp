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
** File: datacoll.cpp
**
**/

#include "aitools.h"
#include <nxevent.h>

/**
 * Helper: Find DCI by name or numeric ID
 */
static shared_ptr<DCObject> FindDCIByNameOrId(DataCollectionTarget *target, const char *nameOrId, uint32_t userId)
{
   // Try as numeric ID first
   char *endptr;
   uint32_t id = strtoul(nameOrId, &endptr, 10);
   if (*endptr == 0)
      return target->getDCObjectById(id, userId);

   // Try as name
   String name(nameOrId, "utf-8");
   return target->getDCObjectByName(name, userId);
}

/**
 * Helper: Set or clear a flag on a DCObject based on a boolean argument
 */
static void ApplyFlagFromArguments(DCObject *dco, json_t *arguments, const char *argName, uint32_t flag)
{
   json_t *value = json_object_get(arguments, argName);
   if (value != nullptr)
   {
      if (json_is_true(value))
         dco->setFlag(flag);
      else
         dco->clearFlag(flag);
   }
}

/**
 * Error message for invalid anomaly detection mode
 */
static const char *s_invalidAnomalyDetectionMode =
   "Invalid anomaly detection mode specified. Supported: none, enabled, tuned (enabled, with detection settings tuned by LLM). "
   "Modes iforest, ai and both are no longer available: use enabled instead of iforest, and tuned instead of ai or both.";

/**
 * Helper: Convert anomaly detection mode name to DCI flags. Returns false if mode name is not valid.
 */
static bool ParseAnomalyDetectionMode(const char *mode, uint32_t *flags)
{
   if (!stricmp(mode, "none"))
      *flags = 0;
   else if (!stricmp(mode, "enabled"))
      *flags = DCF_DETECT_ANOMALIES;
   else if (!stricmp(mode, "tuned"))
      *flags = DCF_DETECT_ANOMALIES | DCF_ANOMALY_LLM_TUNING;
   else
      return false;
   return true;
}

/**
 * Error message for invalid anomaly detection settings
 */
static const char *s_invalidAnomalyDetectionSettings =
   "Invalid anomaly detection settings specified. Expected object with any of the following elements: "
   "sensitivity (number above 0 and up to 100), direction (both, up, down), mode (auto, value, rate), "
   "minTrainingDays (integer from 1 to 30), hardBounds (object with numbers min and max, min not greater than max), "
   "detector (object with numbers k, 0 or above, and h, above 0)";

/**
 * Helper: Apply anomaly detection settings from tool arguments, if present. Only settings present in
 * arguments are changed. Returns false, without changing anything, if settings are not valid.
 */
static bool ApplyAnomalySettingsFromArguments(DCItem *dci, json_t *arguments)
{
   json_t *value = json_object_get(arguments, "anomalyDetectionSettings");
   if ((value == nullptr) || json_is_null(value))
      return true;

   json_t *settings = json_object_get_object_ex(arguments, "anomalyDetectionSettings");
   if (settings == nullptr)
      return false;

   bool success = dci->updateAnomalySettings(settings);
   json_decref(settings);
   return success;
}

/**
 * Helper: check that anomaly detection model can be trained with given storage settings of a metric (model is
 * trained on stored values and needs every collected value). Returns error message or nullptr if settings are suitable.
 */
static const char *CheckAnomalyDetectionStorage(bool storageEnabled, bool storeChangesOnly)
{
   if (!storageEnabled)
      return "Anomaly detection cannot be enabled for this metric because collected values are not stored (retention is set to \"do not store\"). "
             "Set retentionTime in the same call to store collected values, or leave anomaly detection disabled.";
   if (storeChangesOnly)
      return "Anomaly detection cannot be used together with storeChangesOnly, because it is trained on stored values and needs every collected value. "
             "Set storeChangesOnly to false in the same call, or leave anomaly detection disabled.";
   return nullptr;
}

/**
 * Get detailed configuration of a single metric
 */
AIToolResult F_GetMetricDetails(json_t *arguments, uint32_t userId)
{
   const char *metricNameOrId = json_object_get_string_utf8(arguments, "metric", nullptr);
   if ((metricNameOrId == nullptr) || (metricNameOrId[0] == 0))
      return AIToolResult::error("Metric name or ID must be provided");

   shared_ptr<NetObj> object = FindObjectByNameOrId(arguments, "object");
   if (object == nullptr)
      return AIToolResult::error("Object not found");
   if (!object->checkAccessRights(userId, OBJECT_ACCESS_READ | OBJECT_ACCESS_READ_DC_CONFIG))
      return AIToolResult::error("Access denied");

   if (!object->isDataCollectionTarget())
      return AIToolResult::error("Object is not a data collection target");

   DataCollectionTarget *target = static_cast<DataCollectionTarget*>(object.get());
   shared_ptr<DCObject> dco = FindDCIByNameOrId(target, metricNameOrId, userId);
   if (dco == nullptr)
      return AIToolResult::error("Metric not found");

   json_t *output = json_object();
   json_object_set_new(output, "id", json_integer(dco->getId()));
   json_object_set_new(output, "name", json_string_t(dco->getName().cstr()));
   json_object_set_new(output, "description", json_string_t(dco->getDescription().cstr()));
   json_object_set_new(output, "type", json_string(dco->getType() == DCO_TYPE_ITEM ? "item" : "table"));
   json_object_set_new(output, "origin", json_string_w(CodeToText(dco->getDataSource(), g_dciOriginNames, L"unknown")));
   json_object_set_new(output, "status", json_string(dco->getStatus() == ITEM_STATUS_ACTIVE ? "active" : (dco->getStatus() == ITEM_STATUS_DISABLED ? "disabled" : "notSupported")));

   // Polling settings
   if (dco->getPollingScheduleType() == DC_POLLING_SCHEDULE_DEFAULT)
      json_object_set_new(output, "pollingInterval", json_string("default"));
   else
      json_object_set_new(output, "pollingInterval", json_integer(dco->getEffectivePollingInterval()));

   // Retention settings
   if (!dco->isDataStorageEnabled())
   {
      json_object_set_new(output, "retentionTime", json_string("none"));
   }
   else
   {
      json_object_set_new(output, "retentionTime", json_integer(dco->getEffectiveRetentionTime()));
      unique_ptr<RetentionPolicy> policy = (dco->getRetentionType() == DC_RETENTION_POLICY) ? FindRetentionPolicyById(dco->getRetentionPolicyId()) : unique_ptr<RetentionPolicy>();
      if (policy != nullptr)
         json_object_set_new(output, "retentionPolicy", json_string_t(policy->getName()));
   }

   // Comments, tags
   SharedString comments = dco->getComments();
   if (!comments.isEmpty())
      json_object_set_new(output, "comments", json_string_t(comments.cstr()));

   SharedString userTag = dco->getUserTag();
   if (!userTag.isEmpty())
      json_object_set_new(output, "userTag", json_string_t(userTag.cstr()));

   SharedString systemTag = dco->getSystemTag();
   if (!systemTag.isEmpty())
      json_object_set_new(output, "systemTag", json_string_t(systemTag.cstr()));

   // Proxy/source node
   if (dco->getSourceNode() != 0)
      json_object_set_new(output, "sourceNode", json_integer(dco->getSourceNode()));

   // SNMP settings
   if (dco->getSnmpPort() != 0)
      json_object_set_new(output, "snmpPort", json_integer(dco->getSnmpPort()));

   // Transformation script
   SharedString transformScript = dco->getTransformationScriptSource();
   if (!transformScript.isEmpty())
      json_object_set_new(output, "transformationScript", json_string_t(transformScript.cstr()));

   // Template info
   if (dco->getTemplateId() != 0)
   {
      json_object_set_new(output, "templateId", json_integer(dco->getTemplateId()));
      json_object_set_new(output, "templateItemId", json_integer(dco->getTemplateItemId()));
   }

   // Related object
   if (dco->getRelatedObject() != 0)
      json_object_set_new(output, "relatedObject", json_integer(dco->getRelatedObject()));

   // Instance discovery
   if (dco->getInstanceDiscoveryMethod() != IDM_NONE)
   {
      json_object_set_new(output, "instanceDiscoveryMethod", json_integer(dco->getInstanceDiscoveryMethod()));
      SharedString instData = dco->getInstanceDiscoveryData();
      if (!instData.isEmpty())
         json_object_set_new(output, "instanceDiscoveryData", json_string_t(instData.cstr()));
   }

   // Flags
   json_t *flags = json_object();
   json_object_set_new(flags, "showOnObjectTooltip", json_boolean(dco->isShowOnObjectTooltip()));
   json_object_set_new(flags, "showInObjectOverview", json_boolean(dco->isShowInObjectOverview()));
   json_object_set_new(flags, "aggregateOnCluster", json_boolean(dco->isAggregateOnCluster()));
   json_object_set_new(flags, "calculateNodeStatus", json_boolean(dco->isStatusDCO()));
   json_object_set_new(flags, "aggregateWithErrors", json_boolean(dco->isAggregateWithErrors()));
   json_object_set_new(flags, "storeChangesOnly", json_boolean(dco->isStoreChangesOnly()));
   json_object_set_new(flags, "unsupportedAsError", json_boolean(dco->isUnsupportedAsError()));
   json_object_set_new(flags, "hideOnLastValuesPage", json_boolean((dco->getFlags() & DCF_HIDE_ON_LAST_VALUES_PAGE) != 0));
   json_object_set_new(output, "flags", flags);

   // Last poll/value timestamps
   if (!dco->getLastPollTime().isNull())
      json_object_set_new(output, "lastPollTime", dco->getLastPollTime().asJson());
   if (!dco->getLastValueTimestamp().isNull())
      json_object_set_new(output, "lastValueTimestamp", dco->getLastValueTimestamp().asJson());
   json_object_set_new(output, "errorCount", json_integer(dco->getErrorCount()));
   json_object_set_new(output, "lastCollectionError", json_string(DataCollectionErrorName(dco->getLastCollectionError())));

   // DCItem-specific fields
   if (dco->getType() == DCO_TYPE_ITEM)
   {
      DCItem *dci = static_cast<DCItem*>(dco.get());
      json_object_set_new(output, "dataType", json_string_w(CodeToText(dci->getDataType(), g_dciDataTypeNames, L"unknown")));
      json_object_set_new(output, "deltaCalculation", json_string_w(CodeToText(dci->getDeltaCalculationMethod(), g_dciDeltaCalculationNames, L"unknown")));
      json_object_set_new(output, "sampleCount", json_integer(dci->getSampleCount()));

      if (dci->getMultiplier() != 0)
         json_object_set_new(output, "multiplier", json_integer(dci->getMultiplier()));

      SharedString unitName = dci->getUnitName();
      if (!unitName.isEmpty())
         json_object_set_new(output, "unitName", json_string_t(unitName.cstr()));

      if (dci->getSampleSaveInterval() > 1)
         json_object_set_new(output, "sampleSaveInterval", json_integer(dci->getSampleSaveInterval()));

      // Anomaly detection
      if (dci->isAnomalyDetectionEnabled())
      {
         json_object_set_new(output, "anomalyDetection", json_string(dci->isAnomalyTuningEnabled() ? "tuned" : "enabled"));
         json_object_set_new(output, "anomalyDetectionSettings", dci->getAnomalySettings().toJson());
         json_object_set_new(output, "anomalyDetectionState", dci->anomalyDetectionStateToJson());
      }
      else
      {
         json_object_set_new(output, "anomalyDetection", json_string("none"));
      }

      // Thresholds summary
      int thresholdCount = dci->getThresholdCount();
      json_object_set_new(output, "thresholdCount", json_integer(thresholdCount));
   }

   return JsonToString(output);
}

/**
 * Get data collection items and their current values for given object
 */
AIToolResult F_GetMetrics(json_t *arguments, uint32_t userId)
{
   shared_ptr<NetObj> object = FindObjectByNameOrId(arguments, "object");
   if (object == nullptr)
      return AIToolResult::error("Object not found");
   if (!object->checkAccessRights(userId, OBJECT_ACCESS_READ))
      return AIToolResult::error("Access denied");

   if (!object->isDataCollectionTarget())
      return AIToolResult::error("Object is not a data collection target");

   String filter(json_object_get_string_utf8(arguments, "filter", ""), "utf-8");
   std::function<bool(DCObject*)> dciFilter;
   if (!filter.isEmpty())
      dciFilter = [&filter](DCObject *dci) { return (wcsistr(dci->getName(), filter) != nullptr) || (wcsistr(dci->getDescription(), filter) != nullptr); };

   json_t *output = json_array();
   static_cast<DataCollectionTarget&>(*object).getDataCollectionSummary(output, false, false, true, userId, dciFilter);
   return JsonToString(output);
}

/**
 * Get historical data for data collection item
 */
AIToolResult F_GetHistoricalData(json_t *arguments, uint32_t userId)
{
   String metricName(json_object_get_string_utf8(arguments, "metric", nullptr), "utf-8");
   if (metricName.isEmpty())
      return AIToolResult::error("Metric name must be provided");

   shared_ptr<NetObj> object = FindObjectByNameOrId(arguments, "object");
   if (object == nullptr)
      return AIToolResult::error("Object not found");
   if (!object->checkAccessRights(userId, OBJECT_ACCESS_READ))
      return AIToolResult::error("Access denied");

   if (!object->isDataCollectionTarget())
      return AIToolResult::error("Object is not a data collection target");

   DataCollectionTarget *target = static_cast<DataCollectionTarget*>(object.get());

   // Find the DCI by name
   shared_ptr<DCObject> dci = target->getDCObjectByName(metricName, userId);
   if (dci == nullptr)
      return AIToolResult::error("Metric not found");

   if (dci->getType() != DCO_TYPE_ITEM)
   {
      char buffer[256];
      snprintf(buffer, 256, "Metric \"%ls\" is not a data collection item", metricName.cstr());
      return AIToolResult::error(buffer);
   }

   // Parse time range
   const char *timeFromStr = json_object_get_string_utf8(arguments, "timeFrom", "-1440"); // Default to last 24 hours
   const char *timeToStr = json_object_get_string_utf8(arguments, "timeTo", nullptr);

   Timestamp timeTo;
   if (timeToStr != nullptr)
   {
      timeTo = Timestamp::fromTime(ParseTimestamp(timeToStr));
      if (timeTo.isNull())
      {
         char buffer[256];
         snprintf(buffer, 256, "Invalid time format: \"%s\"", timeToStr);
         return AIToolResult::error(buffer);
      }
   }
   else
   {
      timeTo = Timestamp::now();
   }

   Timestamp timeFrom = Timestamp::fromTime(ParseTimestamp(timeFromStr));
   if (timeFrom.isNull())
   {
      char buffer[256];
      snprintf(buffer, 256, "Invalid time format: \"%s\"", timeFromStr);
      return AIToolResult::error(buffer);
   }

   // Parse maxDataPoints (default 500 for AI requests)
   int maxDataPoints = json_object_get_int32(arguments, "maxDataPoints", 500);

   // Determine if aggregation is applicable (numeric DCIs with valid time range)
   bool isNumeric = (static_cast<DCItem&>(*dci).getTransformedDataType() != DCI_DT_STRING);
   bool useAggregation = (maxDataPoints > 0) && isNumeric && !timeFrom.isNull() && !timeTo.isNull() &&
      (timeTo.asMilliseconds() > timeFrom.asMilliseconds());

   // Get historical data
   wchar_t condition[256] = L"";
   if ((g_dbSyntax == DB_SYNTAX_TSDB) && (g_flags & AF_SINGLE_TABLE_PERF_DATA))
   {
      if (!timeFrom.isNull())
         wcscpy(condition, L" AND idata_timestamp>=ms_to_timestamptz(?)");
      if (!timeTo.isNull())
         wcscat(condition, L" AND idata_timestamp<=ms_to_timestamptz(?)");
   }
   else
   {
      if (!timeFrom.isNull())
         wcscpy(condition, L" AND idata_timestamp>=?");
      if (!timeTo.isNull())
         wcscat(condition, L" AND idata_timestamp<=?");
   }

   json_t *output = nullptr;
   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();

   DB_STATEMENT hStmt;
   int64_t bucketSizeMs = 0;
   if (useAggregation)
   {
      bucketSizeMs = CalculateAggregationBucketSize(timeFrom.asMilliseconds(), timeTo.asMilliseconds(), static_cast<uint32_t>(maxDataPoints));
      hStmt = PrepareAggregatedDataSelect(hdb, *dci, bucketSizeMs, HDT_PROCESSED, condition);
   }
   else
   {
      hStmt = PrepareDataSelect(hdb, *dci, MAX_DCI_DATA_RECORDS, HDT_PROCESSED, condition);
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
         output = json_object();
         json_object_set_new(output, "objectId", json_integer(object->getId()));
         json_object_set_new(output, "objectName", json_string_t(object->getName()));
         json_object_set_new(output, "metricId", json_integer(dci->getId()));
         json_object_set_new(output, "metricName", json_string_t(dci->getName().cstr()));
         json_object_set_new(output, "metricDescription", json_string_t(dci->getDescription().cstr()));
         json_object_set_new(output, "timeFrom", timeFrom.asJson());
         json_object_set_new(output, "timeTo", timeTo.asJson());

         if (useAggregation)
         {
            json_object_set_new(output, "aggregated", json_true());
            json_object_set_new(output, "bucketSize", json_integer(bucketSizeMs));
            json_t *dataPoints = json_array();
            while(DBFetch(hResult))
            {
               json_t *dataPoint = json_object();
               json_object_set_new(dataPoint, "timestamp", DBGetFieldTimestamp(hResult, 0).asJson());
               json_object_set_new(dataPoint, "avg", json_real(DBGetFieldDouble(hResult, 1)));
               json_object_set_new(dataPoint, "min", json_real(DBGetFieldDouble(hResult, 2)));
               json_object_set_new(dataPoint, "max", json_real(DBGetFieldDouble(hResult, 3)));
               json_array_append_new(dataPoints, dataPoint);
            }
            json_object_set_new(output, "dataPoints", dataPoints);
         }
         else
         {
            json_t *dataPoints = json_array();
            wchar_t textBuffer[MAX_DCI_STRING_VALUE];
            while(DBFetch(hResult))
            {
               json_t *dataPoint = json_object();
               json_object_set_new(dataPoint, "timestamp", DBGetFieldTimestamp(hResult, 0).asJson());
               json_object_set_new(dataPoint, "value", json_string_t(DBGetField(hResult, 1, textBuffer, MAX_DCI_STRING_VALUE)));
               json_array_append_new(dataPoints, dataPoint);
            }
            json_object_set_new(output, "dataPoints", dataPoints);
         }
         DBFreeResult(hResult);
      }
      DBFreeStatement(hStmt);
   }
   DBConnectionPoolReleaseConnection(hdb);

   if (output == nullptr)
      return AIToolResult::error("Failed to retrieve historical data");

   return JsonToString(output);
}

/**
 * Create metric
 */
AIToolResult F_CreateMetric(json_t *arguments, uint32_t userId)
{
   String metricName(json_object_get_string_utf8(arguments, "metric", nullptr), "utf-8");
   if (metricName.isEmpty())
      return AIToolResult::error("Metric name must be provided");

   String metricDescription(json_object_get_string_utf8(arguments, "description", json_object_get_string_utf8(arguments, "metric", nullptr)), "utf-8");

   int origin = CodeFromText(String(json_object_get_string_utf8(arguments, "origin", "agent"), "utf-8"), g_dciOriginNames, -1);
   if (origin < 0)
      return AIToolResult::error("Invalid origin specified. Supported: agent, snmp, script, ssh, push, websvc, driver, mqtt, modbus, bacnet, internal, winperf, smclp, ethernetip, cloud, otlp, trafficobserver, netconf, computed");

   int dataType = CodeFromText(String(json_object_get_string_utf8(arguments, "dataType", "string"), "utf-8"), g_dciDataTypeNames, -1);
   if (dataType < 0)
      return AIToolResult::error("Invalid data type specified. Supported: int32, uint32, int64, uint64, counter32, counter64, float, string");

   // Parse new optional parameters
   json_t *pollingIntervalJson = json_object_get(arguments, "pollingInterval");
   json_t *retentionTimeJson = json_object_get(arguments, "retentionTime");

   BYTE pollingScheduleType = DC_POLLING_SCHEDULE_DEFAULT;
   TCHAR pollingInterval[64] = _T("");
   if (pollingIntervalJson != nullptr)
   {
      pollingScheduleType = DC_POLLING_SCHEDULE_CUSTOM;
      if (json_is_integer(pollingIntervalJson))
         _sntprintf(pollingInterval, 64, _T("%d"), static_cast<int>(json_integer_value(pollingIntervalJson)));
      else if (json_is_string(pollingIntervalJson))
      {
         String interval(json_string_value(pollingIntervalJson), "utf-8");
         _tcslcpy(pollingInterval, interval, 64);
      }
   }

   BYTE retentionType = DC_RETENTION_POLICY;
   TCHAR retentionTime[64] = _T("");
   if (retentionTimeJson != nullptr)
   {
      retentionType = DC_RETENTION_CUSTOM;
      if (json_is_integer(retentionTimeJson))
         _sntprintf(retentionTime, 64, _T("%d"), static_cast<int>(json_integer_value(retentionTimeJson)));
      else if (json_is_string(retentionTimeJson))
      {
         String retention(json_string_value(retentionTimeJson), "utf-8");
         _tcslcpy(retentionTime, retention, 64);
      }
   }

   uint32_t retentionPolicyId = DEFAULT_RETENTION_POLICY_ID;
   const char *retentionPolicy = json_object_get_string_utf8(arguments, "retentionPolicy", nullptr);
   if (retentionPolicy != nullptr)
   {
      if (retentionTimeJson != nullptr)
         return AIToolResult::error("Specify either retentionTime or retentionPolicy, not both");
      retentionPolicyId = FindRetentionPolicyByName(String(retentionPolicy, "utf-8"));
      if (retentionPolicyId == 0)
         return AIToolResult::error("Retention policy not found");
   }

   int deltaCalculation = CodeFromText(String(json_object_get_string_utf8(arguments, "deltaCalculation", "none"), "utf-8"), g_dciDeltaCalculationNames, -1);
   if (deltaCalculation < 0)
      return AIToolResult::error("Invalid delta calculation specified. Supported: none, simple, averagePerSecond, averagePerMinute");

   int sampleCount = json_object_get_int32(arguments, "sampleCount", 1);
   int multiplier = json_object_get_int32(arguments, "multiplier", 0);
   String unitName(json_object_get_string_utf8(arguments, "unitName", nullptr), "utf-8");
   String transformationScript = json_object_get_string(arguments, "transformationScript", L"");

   const char *statusStr = json_object_get_string_utf8(arguments, "status", "active");
   int status = ITEM_STATUS_ACTIVE;
   if (!stricmp(statusStr, "active"))
      status = ITEM_STATUS_ACTIVE;
   else if (!stricmp(statusStr, "disabled"))
      status = ITEM_STATUS_DISABLED;
   else
      return AIToolResult::error("Invalid status specified");

   uint32_t anomalyFlags = 0;
   if (!ParseAnomalyDetectionMode(json_object_get_string_utf8(arguments, "anomalyDetection", "none"), &anomalyFlags))
      return AIToolResult::error(s_invalidAnomalyDetectionMode);

   shared_ptr<NetObj> object = FindObjectByNameOrId(arguments, "object");
   if (object == nullptr)
      return AIToolResult::error("Object not found");
   if (!object->checkAccessRights(userId, OBJECT_ACCESS_READ))
      return AIToolResult::error("Access denied");

   if (!object->isDataCollectionTarget())
      return AIToolResult::error("Object is not a data collection target");

   if (!object->checkAccessRights(userId, OBJECT_ACCESS_MODIFY))
      return AIToolResult::error("Access denied");

   DCItem *dci = new DCItem(CreateUniqueId(IDG_ITEM), metricName, origin, dataType,
         pollingScheduleType, (pollingInterval[0] != 0) ? pollingInterval : nullptr,
         retentionType, (retentionTime[0] != 0) ? retentionTime : nullptr,
         static_pointer_cast<DataCollectionOwner>(object), metricDescription, nullptr, retentionPolicyId);

   // Set additional properties
   dci->setStatus(status, false);
   if (deltaCalculation != DCM_ORIGINAL_VALUE)
      dci->setDeltaCalculation(static_cast<BYTE>(deltaCalculation));
   if (sampleCount != 1)
      dci->setSampleCount(sampleCount);
   if (multiplier != 0)
      dci->setMultiplier(multiplier);
   if (!unitName.isEmpty())
      dci->setUnitName(unitName);
   if (!transformationScript.isEmpty())
      dci->setTransformationScript(transformationScript);
   if (anomalyFlags != 0)
      dci->setAnomalyDetectionFlags(anomalyFlags);
   if (!ApplyAnomalySettingsFromArguments(dci, arguments))
      { delete dci; return AIToolResult::error(s_invalidAnomalyDetectionSettings); }

   // Comments and tags
   const char *commentsStr = json_object_get_string_utf8(arguments, "comments", nullptr);
   if (commentsStr != nullptr)
      dci->setComments(String(commentsStr, "utf-8"));

   const char *userTagStr = json_object_get_string_utf8(arguments, "userTag", nullptr);
   if (userTagStr != nullptr)
      dci->setUserTag(String(userTagStr, "utf-8"));

   // Source node (proxy)
   const char *sourceNodeStr = json_object_get_string_utf8(arguments, "sourceNode", nullptr);
   if (sourceNodeStr != nullptr)
   {
      shared_ptr<NetObj> sourceNode = FindObjectByNameOrId(arguments, "sourceNode");
      if (sourceNode == nullptr)
         { delete dci; return AIToolResult::error("Source node not found"); }
      if (CheckSourceNodeAccess(sourceNode->getId(), userId) != RCC_SUCCESS)
         { delete dci; return AIToolResult::error("Source node not found or access denied"); }
      dci->setSourceNode(sourceNode->getId());
   }

   // SNMP settings
   int snmpPort = json_object_get_int32(arguments, "snmpPort", 0);
   if (snmpPort > 0)
      dci->setSnmpPort(static_cast<uint16_t>(snmpPort));

   // Boolean flags
   ApplyFlagFromArguments(dci, arguments, "showOnObjectTooltip", DCF_SHOW_ON_OBJECT_TOOLTIP);
   ApplyFlagFromArguments(dci, arguments, "showInObjectOverview", DCF_SHOW_IN_OBJECT_OVERVIEW);
   ApplyFlagFromArguments(dci, arguments, "calculateNodeStatus", DCF_CALCULATE_NODE_STATUS);
   ApplyFlagFromArguments(dci, arguments, "storeChangesOnly", DCF_STORE_CHANGES_ONLY);
   ApplyFlagFromArguments(dci, arguments, "hideOnLastValuesPage", DCF_HIDE_ON_LAST_VALUES_PAGE);

   if (dci->isAnomalyDetectionEnabled())
   {
      const char *error = CheckAnomalyDetectionStorage(dci->isDataStorageEnabled(), dci->isStoreChangesOnly());
      if (error != nullptr)
         { delete dci; return AIToolResult::error(error); }
   }

   if (!static_cast<DataCollectionOwner&>(*object).addDCObject(dci, false, true))
   {
      delete dci;
      return AIToolResult::error("Failed to create data collection item");
   }

   char buffer[32];
   return std::string("Metric created successfully with ID ") + IntegerToString(dci->getId(), buffer);
}

/**
 * Edit metric
 */
AIToolResult F_EditMetric(json_t *arguments, uint32_t userId)
{
   const char *metricNameOrId = json_object_get_string_utf8(arguments, "metric", nullptr);
   if ((metricNameOrId == nullptr) || (metricNameOrId[0] == 0))
      return AIToolResult::error("Metric name or ID must be provided");

   shared_ptr<NetObj> object = FindObjectByNameOrId(arguments, "object");
   if (object == nullptr)
      return AIToolResult::error("Object not found");
   if (!object->checkAccessRights(userId, OBJECT_ACCESS_READ))
      return AIToolResult::error("Access denied");

   if (!object->isDataCollectionTarget())
      return AIToolResult::error("Object is not a data collection target");

   if (!object->checkAccessRights(userId, OBJECT_ACCESS_MODIFY))
      return AIToolResult::error("Access denied");

   DataCollectionTarget *target = static_cast<DataCollectionTarget*>(object.get());
   shared_ptr<DCObject> dco = FindDCIByNameOrId(target, metricNameOrId, userId);
   if (dco == nullptr)
      return AIToolResult::error("Metric not found");

   if (dco->getType() != DCO_TYPE_ITEM)
      return AIToolResult::error("Object is not a data collection item");

   DCItem *dci = static_cast<DCItem*>(dco.get());

   // Request that enables anomaly detection, or turns on storing of changed values only for metric with anomaly
   // detection, is checked against resulting storage settings before anything is changed
   const char *anomalyStr = json_object_get_string_utf8(arguments, "anomalyDetection", nullptr);
   uint32_t anomalyFlags = 0;
   if ((anomalyStr != nullptr) && !ParseAnomalyDetectionMode(anomalyStr, &anomalyFlags))
      return AIToolResult::error(s_invalidAnomalyDetectionMode);
   const char *retentionPolicy = json_object_get_string_utf8(arguments, "retentionPolicy", nullptr);
   uint32_t retentionPolicyId = 0;
   if (retentionPolicy != nullptr)
   {
      if (json_object_get(arguments, "retentionTime") != nullptr)
         return AIToolResult::error("Specify either retentionTime or retentionPolicy, not both");
      retentionPolicyId = FindRetentionPolicyByName(String(retentionPolicy, "utf-8"));
      if (retentionPolicyId == 0)
         return AIToolResult::error("Retention policy not found");
   }

   json_t *storeChangesOnly = json_object_get(arguments, "storeChangesOnly");
   if ((anomalyFlags != 0) || ((anomalyStr == nullptr) && dci->isAnomalyDetectionEnabled() && json_is_true(storeChangesOnly)))
   {
      const char *error = CheckAnomalyDetectionStorage(
         dci->isDataStorageEnabled() || (json_object_get(arguments, "retentionTime") != nullptr) || (retentionPolicyId != 0),
         (storeChangesOnly != nullptr) ? json_is_true(storeChangesOnly) : dci->isStoreChangesOnly());
      if (error != nullptr)
         return AIToolResult::error(error);
   }

   // Apply updates for provided fields
   json_t *pollingIntervalJson = json_object_get(arguments, "pollingInterval");
   if (pollingIntervalJson != nullptr)
   {
      wchar_t interval[64];
      if (json_is_integer(pollingIntervalJson))
      {
         IntegerToString(static_cast<int32_t>(json_integer_value(pollingIntervalJson)), interval);
      }
      else if (json_is_string(pollingIntervalJson))
      {
         String s(json_string_value(pollingIntervalJson), "utf-8");
         wcslcpy(interval, s, 64);
      }
      else
      {
         return AIToolResult::error("Invalid polling interval value");
      }
      dci->setPollingIntervalType(DC_POLLING_SCHEDULE_CUSTOM);
      dci->setPollingInterval(interval);
   }

   json_t *retentionTimeJson = json_object_get(arguments, "retentionTime");
   if (retentionTimeJson != nullptr)
   {
      wchar_t retention[64];
      if (json_is_integer(retentionTimeJson))
      {
         IntegerToString(static_cast<int32_t>(json_integer_value(retentionTimeJson)), retention);
      }
      else if (json_is_string(retentionTimeJson))
      {
         String s(json_string_value(retentionTimeJson), "utf-8");
         wcslcpy(retention, s, 64);
      }
      else
      {
         return AIToolResult::error("Invalid retention time value");
      }
      dci->setRetentionType(DC_RETENTION_CUSTOM);
      dci->setRetention(retention);
   }

   if (retentionPolicyId != 0)
   {
      dci->setRetentionType(DC_RETENTION_POLICY);
      dci->setRetentionPolicyId(retentionPolicyId);
   }

   const char *statusStr = json_object_get_string_utf8(arguments, "status", nullptr);
   if (statusStr != nullptr)
   {
      int status;
      if (!stricmp(statusStr, "active"))
         status = ITEM_STATUS_ACTIVE;
      else if (!stricmp(statusStr, "disabled"))
         status = ITEM_STATUS_DISABLED;
      else
         return AIToolResult::error("Invalid status specified");
      dci->setStatus(status, true, true);
   }

   const char *unitNameStr = json_object_get_string_utf8(arguments, "unitName", nullptr);
   if (unitNameStr != nullptr)
      dci->setUnitName(SharedString(String(unitNameStr, "utf-8")));

   // Name (rename)
   const char *newName = json_object_get_string_utf8(arguments, "name", nullptr);
   if (newName != nullptr)
      dci->setName(String(newName, "utf-8"));

   // Description
   const char *descStr = json_object_get_string_utf8(arguments, "description", nullptr);
   if (descStr != nullptr)
      dci->setDescription(String(descStr, "utf-8"));

   // Origin (data source)
   const char *originStr = json_object_get_string_utf8(arguments, "origin", nullptr);
   if (originStr != nullptr)
   {
      int origin = CodeFromText(String(originStr, "utf-8"), g_dciOriginNames, -1);
      if (origin < 0)
         return AIToolResult::error("Invalid origin specified. Supported: agent, snmp, script, ssh, push, websvc, driver, mqtt, modbus, bacnet, internal, winperf, smclp, ethernetip, cloud, otlp, trafficobserver, netconf, computed");
      dci->setSource(static_cast<BYTE>(origin));
   }

   // Data type
   const char *dataTypeStr = json_object_get_string_utf8(arguments, "dataType", nullptr);
   if (dataTypeStr != nullptr)
   {
      int dataType = CodeFromText(String(dataTypeStr, "utf-8"), g_dciDataTypeNames, -1);
      if (dataType < 0)
         return AIToolResult::error("Invalid data type specified. Supported: int32, uint32, int64, uint64, counter32, counter64, float, string");
      dci->setDataType(static_cast<BYTE>(dataType));
   }

   // Delta calculation
   const char *deltaStr = json_object_get_string_utf8(arguments, "deltaCalculation", nullptr);
   if (deltaStr != nullptr)
   {
      int delta = CodeFromText(String(deltaStr, "utf-8"), g_dciDeltaCalculationNames, -1);
      if (delta < 0)
         return AIToolResult::error("Invalid delta calculation specified. Supported: none, simple, averagePerSecond, averagePerMinute");
      dci->setDeltaCalculation(static_cast<BYTE>(delta));
   }

   // Sample count
   json_t *sampleCountJson = json_object_get(arguments, "sampleCount");
   if (sampleCountJson != nullptr && json_is_integer(sampleCountJson))
      dci->setSampleCount(static_cast<int>(json_integer_value(sampleCountJson)));

   // Multiplier
   json_t *multiplierJson = json_object_get(arguments, "multiplier");
   if (multiplierJson != nullptr && json_is_integer(multiplierJson))
      dci->setMultiplier(static_cast<int>(json_integer_value(multiplierJson)));

   // Transformation script
   const char *scriptStr = json_object_get_string_utf8(arguments, "transformationScript", nullptr);
   if (scriptStr != nullptr)
      dci->setTransformationScript(String(scriptStr, "utf-8"));

   // Comments
   const char *commentsStr = json_object_get_string_utf8(arguments, "comments", nullptr);
   if (commentsStr != nullptr)
      dci->setComments(String(commentsStr, "utf-8"));

   // User tag
   const char *userTagStr = json_object_get_string_utf8(arguments, "userTag", nullptr);
   if (userTagStr != nullptr)
      dci->setUserTag(String(userTagStr, "utf-8"));

   // System tag
   const char *systemTagStr = json_object_get_string_utf8(arguments, "systemTag", nullptr);
   if (systemTagStr != nullptr)
      dci->setSystemTag(String(systemTagStr, "utf-8"));

   // Source node (proxy)
   const char *sourceNodeStr = json_object_get_string_utf8(arguments, "sourceNode", nullptr);
   if (sourceNodeStr != nullptr)
   {
      if (sourceNodeStr[0] == 0 || !stricmp(sourceNodeStr, "none"))
      {
         dci->setSourceNode(0);
      }
      else
      {
         shared_ptr<NetObj> sourceNode = FindObjectByNameOrId(arguments, "sourceNode");
         if (sourceNode == nullptr)
            return AIToolResult::error("Source node not found");
         if ((sourceNode->getId() != dci->getSourceNode()) && (CheckSourceNodeAccess(sourceNode->getId(), userId) != RCC_SUCCESS))
            return AIToolResult::error("Source node not found or access denied");
         dci->setSourceNode(sourceNode->getId());
      }
   }

   // SNMP port
   json_t *snmpPortJson = json_object_get(arguments, "snmpPort");
   if (snmpPortJson != nullptr)
      dci->setSnmpPort(static_cast<uint16_t>(json_integer_value(snmpPortJson)));

   // Anomaly detection (settings are validated first, so that invalid settings do not leave detection mode changed)
   if (!ApplyAnomalySettingsFromArguments(dci, arguments))
      return AIToolResult::error(s_invalidAnomalyDetectionSettings);
   if (anomalyStr != nullptr)
      dci->setAnomalyDetectionFlags(anomalyFlags);

   // Boolean flags
   ApplyFlagFromArguments(dci, arguments, "showOnObjectTooltip", DCF_SHOW_ON_OBJECT_TOOLTIP);
   ApplyFlagFromArguments(dci, arguments, "showInObjectOverview", DCF_SHOW_IN_OBJECT_OVERVIEW);
   ApplyFlagFromArguments(dci, arguments, "calculateNodeStatus", DCF_CALCULATE_NODE_STATUS);
   ApplyFlagFromArguments(dci, arguments, "storeChangesOnly", DCF_STORE_CHANGES_ONLY);
   ApplyFlagFromArguments(dci, arguments, "hideOnLastValuesPage", DCF_HIDE_ON_LAST_VALUES_PAGE);
   ApplyFlagFromArguments(dci, arguments, "aggregateOnCluster", DCF_AGGREGATE_ON_CLUSTER);

   dci->getOwner()->markAsModified(MODIFY_DATA_COLLECTION);

   char buffer[128];
   snprintf(buffer, 128, "Metric with ID %u updated successfully", dci->getId());
   return std::string(buffer);
}

/**
 * Delete metric
 */
AIToolResult F_DeleteMetric(json_t *arguments, uint32_t userId)
{
   const char *metricNameOrId = json_object_get_string_utf8(arguments, "metric", nullptr);
   if ((metricNameOrId == nullptr) || (metricNameOrId[0] == 0))
      return AIToolResult::error("Metric name or ID must be provided");

   shared_ptr<NetObj> object = FindObjectByNameOrId(arguments, "object");
   if (object == nullptr)
      return AIToolResult::error("Object not found");
   if (!object->checkAccessRights(userId, OBJECT_ACCESS_READ))
      return AIToolResult::error("Access denied");

   if (!object->isDataCollectionTarget())
      return AIToolResult::error("Object is not a data collection target");

   if (!object->checkAccessRights(userId, OBJECT_ACCESS_MODIFY))
      return AIToolResult::error("Access denied");

   DataCollectionTarget *target = static_cast<DataCollectionTarget*>(object.get());
   shared_ptr<DCObject> dco = FindDCIByNameOrId(target, metricNameOrId, userId);
   if (dco == nullptr)
      return AIToolResult::error("Metric not found");

   uint32_t dciId = dco->getId();
   uint32_t rcc = 0;
   if (!static_cast<DataCollectionOwner&>(*object).deleteDCObject(dciId, true, userId, &rcc, nullptr))
   {
      char buffer[256];
      snprintf(buffer, 256, "Failed to delete metric with ID %u (error code %u)", dciId, rcc);
      return AIToolResult::error(buffer);
   }

   char buffer[128];
   snprintf(buffer, 128, "Metric with ID %u deleted successfully", dciId);
   return std::string(buffer);
}

/**
 * Get thresholds for a metric
 */
AIToolResult F_GetThresholds(json_t *arguments, uint32_t userId)
{
   const char *metricNameOrId = json_object_get_string_utf8(arguments, "metric", nullptr);
   if ((metricNameOrId == nullptr) || (metricNameOrId[0] == 0))
      return AIToolResult::error("Metric name or ID must be provided");

   shared_ptr<NetObj> object = FindObjectByNameOrId(arguments, "object");
   if (object == nullptr)
      return AIToolResult::error("Object not found");
   if (!object->checkAccessRights(userId, OBJECT_ACCESS_READ | OBJECT_ACCESS_READ_DC_CONFIG))
      return AIToolResult::error("Access denied");

   if (!object->isDataCollectionTarget())
      return AIToolResult::error("Object is not a data collection target");

   DataCollectionTarget *target = static_cast<DataCollectionTarget*>(object.get());
   shared_ptr<DCObject> dco = FindDCIByNameOrId(target, metricNameOrId, userId);
   if (dco == nullptr)
      return AIToolResult::error("Metric not found");

   if (dco->getType() != DCO_TYPE_ITEM)
      return AIToolResult::error("Object is not a data collection item");

   DCItem *dci = static_cast<DCItem*>(dco.get());
   json_t *output = json_array();

   int count = dci->getThresholdCount();
   for (int i = 0; i < count; i++)
   {
      Threshold *t = dci->getThreshold(i);
      if (t != nullptr)
      {
         json_t *json = t->toJson();
         wchar_t name[256];
         EventNameFromCode(t->getEventCode(), name);
         json_object_set_new(json, "eventName", json_string_t(name));
         EventNameFromCode(t->getRearmEventCode(), name);
         json_object_set_new(json, "rearmEventName", json_string_t(name));
         json_array_append_new(output, json);
      }
   }

   return JsonToString(output);
}

/**
 * Get all thresholds configured across all data collection items and tables on a given object.
 * Returns one row per threshold with the activation/deactivation event names, so the assistant
 * can answer questions like "which events can be generated from thresholds on node X".
 */
AIToolResult F_GetObjectThresholds(json_t *arguments, uint32_t userId)
{
   shared_ptr<NetObj> object = FindObjectByNameOrId(arguments, "object");
   if (object == nullptr)
      return AIToolResult::error("Object not found");
   if (!object->checkAccessRights(userId, OBJECT_ACCESS_READ | OBJECT_ACCESS_READ_DC_CONFIG))
      return AIToolResult::error("Access denied");

   if (!object->isDataCollectionTarget())
      return AIToolResult::error("Object is not a data collection target");

   unique_ptr<SharedObjectArray<DCObject>> dcObjects = static_cast<DataCollectionTarget&>(*object).getAllDCObjects(userId);

   json_t *output = json_array();
   wchar_t eventName[MAX_EVENT_NAME];
   for(int i = 0; i < dcObjects->size(); i++)
   {
      DCObject *dco = dcObjects->get(i);
      if (dco->getType() == DCO_TYPE_ITEM)
      {
         DCItem *dci = static_cast<DCItem*>(dco);
         int count = dci->getThresholdCount();
         for(int j = 0; j < count; j++)
         {
            Threshold *t = dci->getThreshold(j);
            if (t == nullptr)
               continue;
            json_t *row = json_object();
            json_object_set_new(row, "dciId", json_integer(dci->getId()));
            json_object_set_new(row, "dciName", json_string_t(dci->getName().cstr()));
            json_object_set_new(row, "dciType", json_string("item"));
            json_object_set_new(row, "thresholdId", json_integer(t->getId()));
            json_object_set_new(row, "condition", json_string_t(t->getTextualDefinition().cstr()));
            if (t->isDisabled())
               json_object_set_new(row, "disabled", json_true());
            EventNameFromCode(t->getEventCode(), eventName);
            json_object_set_new(row, "activationEvent", json_string_t(eventName));
            EventNameFromCode(t->getRearmEventCode(), eventName);
            json_object_set_new(row, "deactivationEvent", json_string_t(eventName));
            json_array_append_new(output, row);
         }
      }
      else if (dco->getType() == DCO_TYPE_TABLE)
      {
         DCTable *dct = static_cast<DCTable*>(dco);
         int count = dct->getThresholdCount();
         for(int j = 0; j < count; j++)
         {
            DCTableThreshold *t = dct->getThreshold(j);
            if (t == nullptr)
               continue;
            json_t *row = json_object();
            json_object_set_new(row, "dciId", json_integer(dct->getId()));
            json_object_set_new(row, "dciName", json_string_t(dct->getName().cstr()));
            json_object_set_new(row, "dciType", json_string("table"));
            json_object_set_new(row, "thresholdId", json_integer(t->getId()));
            json_object_set_new(row, "condition", json_string_t(t->getConditionAsText().cstr()));
            EventNameFromCode(t->getActivationEvent(), eventName);
            json_object_set_new(row, "activationEvent", json_string_t(eventName));
            EventNameFromCode(t->getDeactivationEvent(), eventName);
            json_object_set_new(row, "deactivationEvent", json_string_t(eventName));
            json_array_append_new(output, row);
         }
      }
   }

   return JsonToString(output);
}

/**
 * Add threshold to a metric
 */
AIToolResult F_AddThreshold(json_t *arguments, uint32_t userId)
{
   const char *metricNameOrId = json_object_get_string_utf8(arguments, "metric", nullptr);
   if ((metricNameOrId == nullptr) || (metricNameOrId[0] == 0))
      return AIToolResult::error("Metric name or ID must be provided");

   const char *valueStr = json_object_get_string_utf8(arguments, "value", nullptr);
   if ((valueStr == nullptr) || (valueStr[0] == 0))
      return AIToolResult::error("Threshold value must be provided");

   shared_ptr<NetObj> object = FindObjectByNameOrId(arguments, "object");
   if (object == nullptr)
      return AIToolResult::error("Object not found");
   if (!object->checkAccessRights(userId, OBJECT_ACCESS_READ))
      return AIToolResult::error("Access denied");

   if (!object->isDataCollectionTarget())
      return AIToolResult::error("Object is not a data collection target");

   if (!object->checkAccessRights(userId, OBJECT_ACCESS_MODIFY))
      return AIToolResult::error("Access denied");

   DataCollectionTarget *target = static_cast<DataCollectionTarget*>(object.get());
   shared_ptr<DCObject> dco = FindDCIByNameOrId(target, metricNameOrId, userId);
   if (dco == nullptr)
      return AIToolResult::error("Metric not found");

   if (dco->getType() != DCO_TYPE_ITEM)
      return AIToolResult::error("Object is not a data collection item");

   DCItem *dci = static_cast<DCItem*>(dco.get());

   // Parse threshold parameters
   int function = CodeFromText(String(json_object_get_string_utf8(arguments, "function", "last"), "utf-8"), g_dciThresholdFunctionNames, -1);
   if (function < 0)
      return AIToolResult::error("Invalid threshold function specified. Supported: last, average, sum, meanDeviation, absoluteDeviation, diff, error, script, anomaly");

   int operation = CodeFromText(String(json_object_get_string_utf8(arguments, "operation", "greaterOrEqual"), "utf-8"), g_dciThresholdOperationNames, -1);
   if (operation < 0)
      return AIToolResult::error("Invalid threshold operation specified. Supported: less, lessOrEqual, equal, greaterOrEqual, greater, notEqual, like, notLike, iLike, iNotLike");

   int sampleCount = json_object_get_int32(arguments, "sampleCount", 1);
   int deactivationSampleCount = json_object_get_int32(arguments, "deactivationSampleCount", 1);
   int repeatInterval = json_object_get_int32(arguments, "repeatInterval", -1);
   bool regenerateOnValueChange = json_object_get_boolean(arguments, "regenerateOnValueChange", false);

   const char *activationEvent = json_object_get_string_utf8(arguments, "activationEvent", "SYS_THRESHOLD_REACHED");
   const char *deactivationEvent = json_object_get_string_utf8(arguments, "deactivationEvent", "SYS_THRESHOLD_REARMED");

   const char *script = json_object_get_string_utf8(arguments, "script", nullptr);

   // Create threshold using JSON constructor
   json_t *thresholdJson = json_object();
   json_object_set_new(thresholdJson, "function", json_integer(function));
   json_object_set_new(thresholdJson, "condition", json_integer(operation));
   json_object_set_new(thresholdJson, "value", json_string(valueStr));
   json_object_set_new(thresholdJson, "sampleCount", json_integer(sampleCount));
   json_object_set_new(thresholdJson, "deactivationSampleCount", json_integer(deactivationSampleCount));
   json_object_set_new(thresholdJson, "repeatInterval", json_integer(repeatInterval));
   json_object_set_new(thresholdJson, "regenerateOnValueChange", json_boolean(regenerateOnValueChange));
   if (script != nullptr)
      json_object_set_new(thresholdJson, "script", json_string(script));

   // Set events - the Threshold constructor will resolve names or numeric codes
   json_object_set_new(thresholdJson, "activationEvent", json_string(activationEvent));
   json_object_set_new(thresholdJson, "deactivationEvent", json_string(deactivationEvent));

   Threshold *threshold = new Threshold(thresholdJson, dci);
   json_decref(thresholdJson);

   dci->addThreshold(threshold);
   dci->updateCacheSize();

   dci->getOwner()->markAsModified(MODIFY_DATA_COLLECTION);

   char buffer[128];
   snprintf(buffer, 128, "Threshold with ID %u added to metric %u", threshold->getId(), dci->getId());
   return std::string(buffer);
}

/**
 * Edit an existing threshold on a metric. Only specified properties are changed; others
 * (including runtime state) are preserved.
 */
AIToolResult F_EditThreshold(json_t *arguments, uint32_t userId)
{
   const char *metricNameOrId = json_object_get_string_utf8(arguments, "metric", nullptr);
   if ((metricNameOrId == nullptr) || (metricNameOrId[0] == 0))
      return AIToolResult::error("Metric name or ID must be provided");

   uint32_t thresholdId = json_object_get_uint32(arguments, "thresholdId", 0);
   if (thresholdId == 0)
      return AIToolResult::error("Threshold ID must be provided");

   shared_ptr<NetObj> object = FindObjectByNameOrId(arguments, "object");
   if (object == nullptr)
      return AIToolResult::error("Object not found");
   if (!object->checkAccessRights(userId, OBJECT_ACCESS_READ))
      return AIToolResult::error("Access denied");

   if (!object->isDataCollectionTarget())
      return AIToolResult::error("Object is not a data collection target");

   if (!object->checkAccessRights(userId, OBJECT_ACCESS_MODIFY))
      return AIToolResult::error("Access denied");

   DataCollectionTarget *target = static_cast<DataCollectionTarget*>(object.get());
   shared_ptr<DCObject> dco = FindDCIByNameOrId(target, metricNameOrId, userId);
   if (dco == nullptr)
      return AIToolResult::error("Metric not found");

   if (dco->getType() != DCO_TYPE_ITEM)
      return AIToolResult::error("Object is not a data collection item");

   DCItem *dci = static_cast<DCItem*>(dco.get());
   Threshold *threshold = nullptr;
   int thresholdCount = dci->getThresholdCount();
   for(int i = 0; i < thresholdCount; i++)
   {
      Threshold *t = dci->getThreshold(i);
      if ((t != nullptr) && (t->getId() == thresholdId))
      {
         threshold = t;
         break;
      }
   }
   if (threshold == nullptr)
      return AIToolResult::error("Threshold not found");

   json_t *update = json_object();

   const char *function = json_object_get_string_utf8(arguments, "function", nullptr);
   if (function != nullptr)
   {
      int code = CodeFromText(String(function, "utf-8"), g_dciThresholdFunctionNames, -1);
      if (code < 0)
      {
         json_decref(update);
         return AIToolResult::error("Invalid threshold function specified. Supported: last, average, sum, meanDeviation, absoluteDeviation, diff, error, script, anomaly");
      }
      json_object_set_new(update, "function", json_integer(code));
   }

   const char *operation = json_object_get_string_utf8(arguments, "operation", nullptr);
   if (operation != nullptr)
   {
      int code = CodeFromText(String(operation, "utf-8"), g_dciThresholdOperationNames, -1);
      if (code < 0)
      {
         json_decref(update);
         return AIToolResult::error("Invalid threshold operation specified. Supported: less, lessOrEqual, equal, greaterOrEqual, greater, notEqual, like, notLike, iLike, iNotLike");
      }
      json_object_set_new(update, "condition", json_integer(code));
   }

   const char *valueStr = json_object_get_string_utf8(arguments, "value", nullptr);
   if (valueStr != nullptr)
      json_object_set_new(update, "value", json_string(valueStr));

   if (json_object_get(arguments, "sampleCount") != nullptr)
      json_object_set_new(update, "sampleCount", json_integer(json_object_get_int32(arguments, "sampleCount", threshold->getSampleCount())));

   if (json_object_get(arguments, "deactivationSampleCount") != nullptr)
      json_object_set_new(update, "deactivationSampleCount", json_integer(json_object_get_int32(arguments, "deactivationSampleCount", threshold->getDeactivationSampleCount())));

   if (json_object_get(arguments, "repeatInterval") != nullptr)
      json_object_set_new(update, "repeatInterval", json_integer(json_object_get_int32(arguments, "repeatInterval", threshold->getRepeatInterval())));

   if (json_object_get(arguments, "regenerateOnValueChange") != nullptr)
      json_object_set_new(update, "regenerateOnValueChange", json_boolean(json_object_get_boolean(arguments, "regenerateOnValueChange", threshold->isRegenerateOnValueChange())));

   if (json_object_get(arguments, "disabled") != nullptr)
      json_object_set_new(update, "disabled", json_boolean(json_object_get_boolean(arguments, "disabled", threshold->isDisabled())));

   const char *script = json_object_get_string_utf8(arguments, "script", nullptr);
   if (script != nullptr)
      json_object_set_new(update, "script", json_string(script));

   // Event names/codes are passed through to Threshold::updateFromJson, which resolves them (same as add-threshold)
   const char *activationEvent = json_object_get_string_utf8(arguments, "activationEvent", nullptr);
   if (activationEvent != nullptr)
      json_object_set_new(update, "activationEvent", json_string(activationEvent));

   const char *deactivationEvent = json_object_get_string_utf8(arguments, "deactivationEvent", nullptr);
   if (deactivationEvent != nullptr)
      json_object_set_new(update, "deactivationEvent", json_string(deactivationEvent));

   if (json_object_size(update) == 0)
   {
      json_decref(update);
      return AIToolResult::error("No threshold properties specified to change");
   }

   threshold->updateFromJson(update);
   threshold->setDataType(dci->getTransformedDataType());
   json_decref(update);

   dci->updateCacheSize();
   dci->getOwner()->markAsModified(MODIFY_DATA_COLLECTION);

   char buffer[128];
   snprintf(buffer, 128, "Threshold with ID %u on metric %u updated", thresholdId, dci->getId());
   return std::string(buffer);
}

/**
 * Delete threshold from a metric
 */
AIToolResult F_DeleteThreshold(json_t *arguments, uint32_t userId)
{
   const char *metricNameOrId = json_object_get_string_utf8(arguments, "metric", nullptr);
   if ((metricNameOrId == nullptr) || (metricNameOrId[0] == 0))
      return AIToolResult::error("Metric name or ID must be provided");

   uint32_t thresholdId = json_object_get_uint32(arguments, "thresholdId", 0);
   if (thresholdId == 0)
      return AIToolResult::error("Threshold ID must be provided");

   shared_ptr<NetObj> object = FindObjectByNameOrId(arguments, "object");
   if (object == nullptr)
      return AIToolResult::error("Object not found");
   if (!object->checkAccessRights(userId, OBJECT_ACCESS_READ))
      return AIToolResult::error("Access denied");

   if (!object->isDataCollectionTarget())
      return AIToolResult::error("Object is not a data collection target");

   if (!object->checkAccessRights(userId, OBJECT_ACCESS_MODIFY))
      return AIToolResult::error("Access denied");

   DataCollectionTarget *target = static_cast<DataCollectionTarget*>(object.get());
   shared_ptr<DCObject> dco = FindDCIByNameOrId(target, metricNameOrId, userId);
   if (dco == nullptr)
      return AIToolResult::error("Metric not found");

   if (dco->getType() != DCO_TYPE_ITEM)
      return AIToolResult::error("Object is not a data collection item");

   DCItem *dci = static_cast<DCItem*>(dco.get());
   if (!dci->deleteThresholdById(thresholdId))
      return AIToolResult::error("Threshold not found");

   dci->updateCacheSize();
   dci->getOwner()->markAsModified(MODIFY_DATA_COLLECTION);

   char buffer[128];
   snprintf(buffer, 128, "Threshold with ID %u deleted from metric %u", thresholdId, dci->getId());
   return std::string(buffer);
}

/**
 * Get DCI retention policies
 */
AIToolResult F_GetRetentionPolicies(json_t *arguments, uint32_t userId)
{
   return JsonToString(GetRetentionPoliciesAsJson());
}
