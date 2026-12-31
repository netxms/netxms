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
** File: dcitem.cpp
**
**/

#include "nxcore.h"
#include <nxcore_ha.h>
#include <netxms_mt.h>
#include <cmath>

/**
 * Resolve mapping table reference from imported JSON by GUID ("mappingTable"). Returns 0 and logs
 * a warning when the reference cannot be resolved. The numeric "mappingTableId" is intentionally not
 * used as a fallback - it is server-local and would risk linking a different table on the target server.
 */
static uint32_t ResolveImportedMappingTableId(json_t *json, ImportContext *context)
{
   json_t *guidField = json_object_get(json, "mappingTable");
   if (json_is_string(guidField))
   {
      const char *guidText = json_string_value(guidField);
      uuid guid = uuid::parseA(guidText);
      uint32_t id = guid.isNull() ? 0 : GetMappingTableId(guid);
      if (id == 0)
         context->log(NXLOG_WARNING, _T("ImportConfigFromJson()"),
            _T("Mapping table %hs referenced by data collection item \"%s\" not found - value mapping left unconfigured"),
            guidText, json_object_get_string(json, "description", _T("")).cstr());
      return id;
   }

   // Configuration exported by an older server references the mapping table only by numeric ID
   if (json_object_get_uint32(json, "mappingTableId", 0) != 0)
      context->log(NXLOG_WARNING, _T("ImportConfigFromJson()"),
         _T("Data collection item \"%s\" references a mapping table by numeric ID without GUID - value mapping left unconfigured"),
         json_object_get_string(json, "description", _T("")).cstr());
   return 0;
}

/**
 * Unit name from imported configuration; configuration exported by an older server uses "Uptime" for "TimeSpan"
 */
static const wchar_t *ImportedUnitName(const wchar_t *unitName)
{
   return ((unitName != nullptr) && !wcsicmp(unitName, L"Uptime")) ? L"TimeSpan" : unitName;
}

/**
 * Thread pool for threshold repeat events
 */
extern ThreadPool *g_thresholdRepeatPool;

/**
 * Context for threshold repeat callback
 */
struct ThresholdRepeatContext
{
   uint32_t targetId;
   uint32_t dciId;
   uint32_t thresholdId;
   uint64_t activationSequence;
};

/**
 * Delete threshold repeat context (used when scheduled repeat is discarded on shutdown)
 */
static void DeleteThresholdRepeatContext(ThresholdRepeatContext *ctx)
{
   delete ctx;
}

/**
 * Callback for processing threshold repeat events
 */
static void ProcessThresholdRepeatEvent(ThresholdRepeatContext *ctx)
{
   nxlog_debug_tag(DEBUG_TAG_DC_THRESHOLDS, 7, _T("Processing repeat for target=%u dci=%u threshold=%u seq=") UINT64_FMT,
      ctx->targetId, ctx->dciId, ctx->thresholdId, ctx->activationSequence);

   shared_ptr<NetObj> target = FindObjectById(ctx->targetId);
   if (target == nullptr || !target->isDataCollectionTarget())
   {
      nxlog_debug_tag(DEBUG_TAG_DC_THRESHOLDS, 7, _T("Target %u not found or not a data collection target"), ctx->targetId);
      delete ctx;
      return;
   }

   shared_ptr<DCObject> dco = static_cast<DataCollectionTarget&>(*target).getDCObjectById(ctx->dciId, 0, true);
   if (dco == nullptr || dco->getType() != DCO_TYPE_ITEM)
   {
      nxlog_debug_tag(DEBUG_TAG_DC_THRESHOLDS, 7, _T("DCI %u not found on target %u"), ctx->dciId, ctx->targetId);
      delete ctx;
      return;
   }

   uint32_t repeatInterval = static_cast<DCItem&>(*dco).postThresholdRepeatEvent(ctx->thresholdId, ctx->activationSequence);
   if (repeatInterval > 0)
   {
      nxlog_debug_tag(DEBUG_TAG_DC_THRESHOLDS, 6, _T("Posted repeat for target=%u dci=%u threshold=%u, next in %us"),
         ctx->targetId, ctx->dciId, ctx->thresholdId, repeatInterval);
      ThreadPoolScheduleRelative(g_thresholdRepeatPool, repeatInterval * 1000, ProcessThresholdRepeatEvent, ctx, DeleteThresholdRepeatContext);  // Reuse context
   }
   else
   {
      nxlog_debug_tag(DEBUG_TAG_DC_THRESHOLDS, 7, L"Not rescheduling repeat for target=%u dci=%u threshold=%u",
         ctx->targetId, ctx->dciId, ctx->thresholdId);
      delete ctx;
   }
}

/**
 * Schedule threshold repeat event
 */
static void ScheduleThresholdRepeatEvent(uint32_t targetId, uint32_t dciId, uint32_t thresholdId, uint64_t activationSequence, uint32_t delay)
{
   auto ctx = new ThresholdRepeatContext{targetId, dciId, thresholdId, activationSequence};

   nxlog_debug_tag(DEBUG_TAG_DC_THRESHOLDS, 6, _T("Scheduling repeat for target=%u dci=%u threshold=%u seq=") UINT64_FMT _T(" in %us"),
      targetId, dciId, thresholdId, activationSequence, delay);

   ThreadPoolScheduleRelative(g_thresholdRepeatPool, delay * 1000, ProcessThresholdRepeatEvent, ctx, DeleteThresholdRepeatContext);
}

/**
 * Callback for scheduling threshold repeat on startup
 */
static EnumerationCallbackResult ScheduleThresholdRepeatEvents(NetObj *object, void *data)
{
   if (!object->isDataCollectionTarget())
      return _CONTINUE;

   DataCollectionTarget *target = static_cast<DataCollectionTarget*>(object);
   unique_ptr<SharedObjectArray<DCObject>> dcObjects = target->getAllDCObjects();

   uint32_t scheduledCount = 0;
   for (int i = 0; i < dcObjects->size(); i++)
   {
      DCObject *dco = dcObjects->get(i);
      if (dco->getType() == DCO_TYPE_ITEM)
         scheduledCount += static_cast<DCItem*>(dco)->scheduleThresholdRepeatEvents();
   }

   if (scheduledCount > 0)
   {
      nxlog_debug_tag(DEBUG_TAG_DC_THRESHOLDS, 5, _T("Scheduled %u threshold repeat events for %s [%u]"),
         scheduledCount, object->getName(), object->getId());
   }
   return _CONTINUE;
}

/**
 * Schedule threshold repeat events for all active thresholds (called on server startup)
 */
void ScheduleThresholdRepeatEventsOnStartup()
{
   nxlog_debug_tag(DEBUG_TAG_DC_THRESHOLDS, 4, _T("Scanning for active thresholds with repeat interval"));
   g_idxObjectById.forEach(ScheduleThresholdRepeatEvents, nullptr);
   nxlog_debug_tag(DEBUG_TAG_DC_THRESHOLDS, 4, _T("Active threshold scan completed"));
}

/**
 * Create DCItem from another DCItem
 */
DCItem::DCItem(const DCItem *src, bool shadowCopy, bool copyThresholds) : DCObject(src, shadowCopy)
{
   m_dataType = src->m_dataType;
   m_transformedDataType = src->m_transformedDataType;
   m_deltaCalculation = src->m_deltaCalculation;
	m_sampleCount = src->m_sampleCount;
   m_cacheSize = shadowCopy ? src->m_cacheSize : 0;
   m_requiredCacheSize = shadowCopy ? src->m_requiredCacheSize : 0;
   if (m_cacheSize > 0)
   {
      m_ppValueCache = MemAllocArray<ItemValue*>(m_cacheSize);
      for(uint32_t i = 0; i < m_cacheSize; i++)
         m_ppValueCache[i] = new ItemValue(*src->m_ppValueCache[i]);
   }
   else
   {
      m_ppValueCache = nullptr;
   }
   m_prevValueTimeStamp = shadowCopy ? src->m_prevValueTimeStamp : Timestamp::fromMilliseconds(0);
   m_prevDeltaValue = shadowCopy ? src->m_prevDeltaValue : 0;
   m_cacheLoaded = shadowCopy ? src->m_cacheLoaded : false;
   m_anomalyDetected = shadowCopy ? src->m_anomalyDetected : false;
   m_anomalyTrainingRequestTime = 0;
   m_anomalyTrainingFailed = false;
   m_anomalyHistoryInsufficient = false;
   m_anomalyTuningPending = false;
   m_anomalyStateModified = false;
   m_anomalySettings = src->m_anomalySettings;
   m_anomalyTuning = nullptr;  // Not used by shadow copies (value recalculation); json_t must not be shared between threads
   if (shadowCopy)
   {
      m_anomalyModel = src->m_anomalyModel;
      m_anomalyProfileTimestamp = src->m_anomalyProfileTimestamp;
      m_anomalyBaselineStart = src->m_anomalyBaselineStart;
      m_anomalyState = src->m_anomalyState;
      m_anomalyScore = src->m_anomalyScore;
      m_anomalyScoreTimestamp = src->m_anomalyScoreTimestamp;
   }
   else
   {
      m_anomalyProfileTimestamp = 0;
      m_anomalyBaselineStart = 0;
      clearAnomalyScore();
   }
   updateAnomalyEffectiveSettings();
   m_aiHint = src->m_aiHint;
	m_multiplier = src->m_multiplier;
	m_unitName = src->m_unitName;
	m_mappingTableId = src->m_mappingTableId;
	m_snmpRawValueType = src->m_snmpRawValueType;
   wcscpy(m_predictionEngine, src->m_predictionEngine);
   m_allThresholdsRearmEvent = src->m_allThresholdsRearmEvent;
   m_sampleSaveInterval = src->m_sampleSaveInterval;
   m_sampleSaveCounter = shadowCopy ? src->m_sampleSaveCounter : 0;
   m_aggregationDisabled = src->m_aggregationDisabled;
   m_hourlyRetention = src->m_hourlyRetention;
   m_dailyRetention = src->m_dailyRetention;
   m_aggregationWatermark = shadowCopy ? src->m_aggregationWatermark : 0;

   // Copy thresholds
	if (copyThresholds && (src->getThresholdCount() > 0))
	{
		m_thresholds = new ObjectArray<Threshold>(src->m_thresholds->size(), 8, Ownership::True);
		for(int i = 0; i < src->m_thresholds->size(); i++)
		{
			Threshold *t = new Threshold(*src->m_thresholds->get(i), shadowCopy);
			m_thresholds->add(t);
		}
	}
	else
	{
		m_thresholds = nullptr;
	}
}

/**
 * Constructor for creating DCItem from database
 * Assumes that fields in SELECT query are in following order:
 *    item_id,name,source,datatype,polling_interval,retention_time,status,
 *    delta_calculation,transformation,template_id,description,instance,
 *    template_item_id,flags,resource_id,proxy_node,multiplier,
 *    units_name,perftab_settings,system_tag,snmp_port,snmp_raw_value_type,
 *    instd_method,instd_data,instd_filter,samples,sample_save_interval,comments,guid,npe_name,
 *    instance_retention_time,grace_period_start,related_object,polling_schedule_type,
 *    retention_type,polling_interval_src,retention_time_src,snmp_version,state_flags,
 *    all_rearmed_event,transformed_datatype,user_tag,thresholds_disable_end_time,snmp_context,
 *    anomaly_profile,anomaly_profile_timestamp,ai_hint,
 *    aggregation_disabled,hourly_retention,daily_retention,aggregation_watermark,
 *    mapping_table_id,snmp_agent_name,anomaly_settings,anomaly_baseline_start,retention_policy_id
 */
DCItem::DCItem(DB_HANDLE hdb, DB_STATEMENT *preparedStatements, DB_RESULT hResult, int row, const shared_ptr<DataCollectionOwner>& owner, bool useStartupDelay) : DCObject(owner)
{
   m_id = DBGetFieldUInt32(hResult, row, 0);
   m_name = DBGetFieldAsSharedString(hResult, row, 1);
   m_source = (BYTE)DBGetFieldLong(hResult, row, 2);
   m_dataType = (BYTE)DBGetFieldLong(hResult, row, 3);
   m_pollingInterval = DBGetFieldInt32(hResult, row, 4);
   m_retentionTime = DBGetFieldInt32(hResult, row, 5);
   m_status = (BYTE)DBGetFieldLong(hResult, row, 6);
   m_deltaCalculation = (BYTE)DBGetFieldLong(hResult, row, 7);
   setTransformationScriptInternal(DBGetFieldAsString(hResult, row, 8));
   m_templateId = DBGetFieldULong(hResult, row, 9);
   m_description = DBGetFieldAsSharedString(hResult, row, 10);
   m_instanceName = DBGetFieldAsSharedString(hResult, row, 11);
   m_templateItemId = DBGetFieldUInt32(hResult, row, 12);
   m_thresholds = nullptr;
   m_cacheSize = 0;
   m_requiredCacheSize = 0;
   m_ppValueCache = nullptr;
   m_prevValueTimeStamp = Timestamp::fromMilliseconds(0);
   m_prevDeltaValue = 0;
   m_cacheLoaded = false;
   m_anomalyDetected = false;
   m_anomalyTrainingRequestTime = 0;
   m_anomalyTrainingFailed = false;
   m_anomalyHistoryInsufficient = false;
   m_anomalyTuningPending = false;
   m_anomalyStateModified = false;
   m_flags = DBGetFieldUInt32(hResult, row, 13);
	m_resourceId = DBGetFieldUInt32(hResult, row, 14);
	m_sourceNode = DBGetFieldUInt32(hResult, row, 15);
	m_multiplier = DBGetFieldInt32(hResult, row, 16);
	m_unitName = DBGetFieldAsSharedString(hResult, row, 17);
	m_perfTabSettings = DBGetFieldAsSharedString(hResult, row, 18);
	m_systemTag = DBGetFieldAsSharedString(hResult, row, 19);
	m_snmpPort = DBGetFieldUInt16(hResult, row, 20);
	m_snmpRawValueType = DBGetFieldUInt16(hResult, row, 21);
	m_instanceDiscoveryMethod = DBGetFieldUInt16(hResult, row, 22);
	m_instanceDiscoveryData = DBGetFieldAsSharedString(hResult, row, 23);
	setInstanceFilter(DBGetFieldAsString(hResult, row, 24));
	m_sampleCount = DBGetFieldLong(hResult, row, 25);
   m_sampleSaveInterval = DBGetFieldInt32(hResult, row, 26);
   m_sampleSaveCounter = 0;
   m_comments = DBGetFieldAsSharedString(hResult, row, 27);
   m_guid = DBGetFieldGUID(hResult, row, 28);
   DBGetField(hResult, row, 29, m_predictionEngine, MAX_NPE_NAME_LEN);
   m_instanceRetentionTime = DBGetFieldInt32(hResult, row, 30);
   m_instanceGracePeriodStart = DBGetFieldLong(hResult, row, 31);
   m_relatedObject = DBGetFieldUInt32(hResult, row, 32);
   m_pollingScheduleType = static_cast<BYTE>(DBGetFieldULong(hResult, row, 33));
   m_retentionType = static_cast<BYTE>(DBGetFieldULong(hResult, row, 34));
   m_pollingIntervalSrc = (m_pollingScheduleType == DC_POLLING_SCHEDULE_CUSTOM) ? DBGetFieldAsString(hResult, row, 35) : nullptr;
   m_retentionTimeSrc = (m_retentionType == DC_RETENTION_CUSTOM) ? DBGetFieldAsString(hResult, row, 36) : nullptr;
   m_snmpVersion = static_cast<SNMP_Version>(DBGetFieldInt32(hResult, row, 37));
   m_stateFlags = DBGetFieldUInt32(hResult, row, 38);
   m_allThresholdsRearmEvent = DBGetFieldUInt32(hResult, row, 39);
   m_transformedDataType = (BYTE)DBGetFieldLong(hResult, row, 40);
   m_userTag = DBGetFieldAsSharedString(hResult, row, 41);
   m_thresholdDisableEndTime = DBGetFieldTime(hResult, row, 42);
   m_snmpContext = DBGetFieldAsSharedString(hResult, row, 43);
   m_aiHint = DBGetFieldAsSharedString(hResult, row, 46);
   m_aggregationDisabled = (DBGetFieldLong(hResult, row, 47) != 0);
   m_hourlyRetention = DBGetFieldInt32(hResult, row, 48);
   m_dailyRetention = DBGetFieldInt32(hResult, row, 49);
   m_aggregationWatermark = DBGetFieldInt64(hResult, row, 50);
   m_mappingTableId = DBGetFieldUInt32(hResult, row, 51);
   m_snmpAgentName = DBGetFieldAsSharedString(hResult, row, 52);

   json_t *anomalySettings = DBGetFieldJson(hResult, row, 53);
   m_anomalySettings = AnomalySettings(anomalySettings);
   json_decref(anomalySettings);
   m_anomalyBaselineStart = static_cast<time_t>(DBGetFieldInt64(hResult, row, 54));
   m_retentionPolicyId = DBGetFieldUInt32(hResult, row, 55);
   m_anomalyTuning = nullptr;
   clearAnomalyScore();
   json_t *anomalyProfile = DBGetFieldJson(hResult, row, 44);
   setAnomalyProfileFromJson(anomalyProfile, static_cast<time_t>(DBGetFieldInt64(hResult, row, 45)));
   json_decref(anomalyProfile);

   int effectivePollingInterval = getEffectivePollingInterval();
   m_startTime = (useStartupDelay && (effectivePollingInterval >= 10)) ? time(nullptr) + rand() % (effectivePollingInterval / 2) : 0;

   // Load last raw value from database
   DB_STATEMENT hStmt = PrepareObjectLoadStatement(hdb, preparedStatements, LSI_DCI_RAW_VALUE,
         L"SELECT raw_value,last_poll_time,anomaly_detected,anomaly_state FROM raw_dci_values WHERE item_id=?");
   if (hStmt != nullptr)
   {
      DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, m_id);
      DB_RESULT hTempResult = DBSelectPrepared(hStmt);
      if (hTempResult != nullptr)
      {
         if (DBGetNumRows(hTempResult) > 0)
         {
            wchar_t buffer[MAX_DB_STRING];
            m_prevRawValue = DBGetField(hTempResult, 0, 0, buffer, MAX_DB_STRING);
            m_prevValueTimeStamp = DBGetFieldTimestamp(hTempResult, 0, 1);
            m_anomalyDetected = (DBGetFieldInt32(hTempResult, 0, 2) != 0);
            json_t *anomalyState = DBGetFieldJson(hTempResult, 0, 3);
            m_anomalyState.loadFromJson(anomalyState);
            json_decref(anomalyState);
            m_lastPollTime = m_lastValueTimestamp = m_prevValueTimeStamp;
         }
         DBFreeResult(hTempResult);
      }
   }

   loadAccessList(hdb, preparedStatements);
	loadCustomSchedules(hdb, preparedStatements);

	updateTimeIntervalsInternal();
}

/**
 * Constructor for creating new DCItem from scratch
 */
DCItem::DCItem(uint32_t id, const TCHAR *name, int source, int dataType, BYTE scheduleType,
      const TCHAR *pollingInterval, BYTE retentionType, const TCHAR *retentionTime,
      const shared_ptr<DataCollectionOwner>& owner, const TCHAR *description, const TCHAR *systemTag, uint32_t retentionPolicyId)
	: DCObject(id, name, source, scheduleType, pollingInterval, retentionType, retentionTime, owner,
	      description, systemTag, retentionPolicyId)
{
   m_dataType = dataType;
   m_transformedDataType = DCI_DT_NULL;
   m_deltaCalculation = DCM_ORIGINAL_VALUE;
	m_sampleCount = 0;
   m_thresholds = nullptr;
   m_cacheSize = 0;
   m_requiredCacheSize = 0;
   m_ppValueCache = nullptr;
   m_prevValueTimeStamp = Timestamp::fromMilliseconds(0);
   m_prevDeltaValue = 0;
   m_cacheLoaded = false;
   m_anomalyDetected = false;
   m_anomalyTrainingRequestTime = 0;
   m_anomalyTrainingFailed = false;
   m_anomalyHistoryInsufficient = false;
   m_anomalyTuningPending = false;
   m_anomalyStateModified = false;
   m_anomalyTuning = nullptr;
   m_anomalyProfileTimestamp = 0;
   m_anomalyBaselineStart = 0;
   clearAnomalyScore();
	m_multiplier = 0;
	m_mappingTableId = 0;
	m_snmpRawValueType = SNMP_RAWTYPE_NONE;
	m_predictionEngine[0] = 0;
	m_allThresholdsRearmEvent = 0;
	m_sampleSaveInterval = 1;
	m_sampleSaveCounter = 0;
	m_aggregationDisabled = false;
	m_hourlyRetention = 0;
	m_dailyRetention = 0;
	m_aggregationWatermark = 0;

   updateAnomalyEffectiveSettings();
   updateCacheSizeInternal(false);
}

/**
 * Create DCItem from import file
 */
DCItem::DCItem(ConfigEntry *config, const shared_ptr<DataCollectionOwner>& owner, bool nxslV5, ImportContext *context) : DCObject(config, owner, nxslV5, context), m_unitName(ImportedUnitName(config->getSubEntryValue(_T("unitName"))))
{
   m_dataType = (BYTE)config->getSubEntryValueAsInt(_T("dataType"));
   m_transformedDataType = (BYTE)config->getSubEntryValueAsInt(_T("transformedDataType"), 0, DCI_DT_NULL);
   m_deltaCalculation = (BYTE)config->getSubEntryValueAsInt(_T("delta"));
   m_sampleCount = (BYTE)config->getSubEntryValueAsInt(_T("samples"));
   m_cacheSize = 0;
   m_requiredCacheSize = 0;
   m_ppValueCache = nullptr;
   m_prevValueTimeStamp = Timestamp::fromMilliseconds(0);
   m_prevDeltaValue = 0;
   m_cacheLoaded = false;
   m_anomalyDetected = false;
   m_anomalyTrainingRequestTime = 0;
   m_anomalyTrainingFailed = false;
   m_anomalyHistoryInsufficient = false;
   m_anomalyTuningPending = false;
   m_anomalyStateModified = false;
   m_anomalyTuning = nullptr;
   m_anomalyProfileTimestamp = 0;
   m_anomalyBaselineStart = 0;
   clearAnomalyScore();
	m_multiplier = config->getSubEntryValueAsInt(_T("multiplier"));
	m_mappingTableId = config->getSubEntryValueAsUInt(_T("mappingTableId"));
	m_snmpRawValueType = static_cast<uint16_t>(config->getSubEntryValueAsInt(_T("snmpRawValueType")));
   m_allThresholdsRearmEvent = config->getSubEntryValueAsUInt(_T("allThresholdsRearmEvent"));
   m_sampleSaveInterval = config->getSubEntryValueAsInt(_T("sampleSaveInterval"), 0, 1);
   m_sampleSaveCounter = 0;
   m_aggregationDisabled = config->getSubEntryValueAsBoolean(_T("aggregationDisabled"), 0, false);
   m_hourlyRetention = config->getSubEntryValueAsInt(_T("hourlyRetention"));
   m_dailyRetention = config->getSubEntryValueAsInt(_T("dailyRetention"));
   m_aggregationWatermark = 0;
   _tcslcpy(m_predictionEngine, config->getSubEntryValue(_T("predictionEngine"), 0, _T("")), MAX_NPE_NAME_LEN);

   // for compatibility with old format
	if (config->getSubEntryValueAsInt(_T("allThresholds")))
		m_flags |= DCF_ALL_THRESHOLDS;
	if (config->getSubEntryValueAsInt(_T("rawValueInOctetString")))
		m_flags |= DCF_RAW_VALUE_OCTET_STRING;

   // In oldest format same bits were used for schedule and retention type
   if (config->findEntry(L"retentionType") != nullptr)
      normalizeAnomalyDetectionFlags();
   updateAnomalyEffectiveSettings();

	ConfigEntry *thresholdsRoot = config->findEntry(_T("thresholds"));
	if (thresholdsRoot != nullptr)
	{
      unique_ptr<ObjectArray<ConfigEntry>> thresholds = thresholdsRoot->getSubEntries(_T("threshold#*"));
      m_thresholds = new ObjectArray<Threshold>(thresholds->size(), 8, Ownership::True);
      for(int i = 0; i < thresholds->size(); i++)
		{
			m_thresholds->add(new Threshold(thresholds->get(i), this, nxslV5));
      }
   }
   else
	{
		m_thresholds = nullptr;
	}

	updateCacheSizeInternal(false);
}

/**
 * Create DCItem from imported JSON configuration
 */
DCItem::DCItem(json_t *json, const shared_ptr<DataCollectionOwner>& owner, ImportContext *context) : DCObject(json, owner, context)
{
   m_dataType = static_cast<BYTE>(json_object_get_int32(json, "dataType"));
   m_transformedDataType = static_cast<BYTE>(json_object_get_int32(json, "transformedDataType", DCI_DT_NULL));
   m_deltaCalculation = static_cast<BYTE>(json_object_get_int32(json, "delta"));
   m_sampleCount = static_cast<BYTE>(json_object_get_int32(json, "samples"));
   m_cacheSize = 0;
   m_requiredCacheSize = 0;
   m_ppValueCache = nullptr;
   m_prevValueTimeStamp = Timestamp::fromMilliseconds(0);
   m_prevDeltaValue = 0;
   m_cacheLoaded = false;
   m_anomalyDetected = false;
   m_anomalyTrainingRequestTime = 0;
   m_anomalyTrainingFailed = false;
   m_anomalyHistoryInsufficient = false;
   m_anomalyTuningPending = false;
   m_anomalyStateModified = false;
   m_anomalyTuning = nullptr;
   m_anomalyProfileTimestamp = 0;
   m_anomalyBaselineStart = 0;
   clearAnomalyScore();
   m_multiplier = json_object_get_int32(json, "multiplier");
   m_mappingTableId = ResolveImportedMappingTableId(json, context);
   m_snmpRawValueType = static_cast<uint16_t>(json_object_get_int32(json, "snmpRawValueType"));
   m_allThresholdsRearmEvent = json_object_get_int32(json, "allThresholdsRearmEvent");
   m_sampleSaveInterval = json_object_get_int32(json, "sampleSaveInterval", 1);
   m_sampleSaveCounter = 0;
   m_aggregationDisabled = json_object_get_boolean(json, "aggregationDisabled", false);
   m_hourlyRetention = json_object_get_int32(json, "hourlyRetention");
   m_dailyRetention = json_object_get_int32(json, "dailyRetention");
   m_aggregationWatermark = 0;

   String predictionEngine = json_object_get_string(json, "predictionEngine", _T(""));
   _tcslcpy(m_predictionEngine, predictionEngine, MAX_NPE_NAME_LEN);

   m_unitName = ImportedUnitName(json_object_get_string(json, "unitName", _T("")));

   m_anomalySettings = AnomalySettings(json_object_get(json, "anomalySettings"));
   normalizeAnomalyDetectionFlags();
   updateAnomalyEffectiveSettings();

   json_t *thresholdsArray = json_object_get(json, "thresholds");
   if (json_is_array(thresholdsArray))
   {
      size_t count = json_array_size(thresholdsArray);
      m_thresholds = new ObjectArray<Threshold>(count, 8, Ownership::True);
      size_t index;
      json_t *thresholdJson;
      json_array_foreach(thresholdsArray, index, thresholdJson)
      {
         if (json_is_object(thresholdJson))
         {
            m_thresholds->add(new Threshold(thresholdJson, this));
         }
      }
   }
   else
   {
      m_thresholds = nullptr;
   }

   updateCacheSizeInternal(false);
}

/**
 * Destructor
 */
DCItem::~DCItem()
{
	delete m_thresholds;
   clearCache();
   json_decref(m_anomalyTuning);
}

/**
 * Delete all thresholds
 */
void DCItem::deleteAllThresholds()
{
	lock();
   delete_and_null(m_thresholds);
	unlock();
}

/**
 * Delete threshold by ID
 */
bool DCItem::deleteThresholdById(uint32_t thresholdId)
{
   bool success = false;
   lock();
   if (m_thresholds != nullptr)
   {
      for(int i = 0; i < m_thresholds->size(); i++)
      {
         if (m_thresholds->get(i)->getId() == thresholdId)
         {
            m_thresholds->remove(i);
            success = true;
            break;
         }
      }
   }
   unlock();
   return success;
}

/**
 * Clear data cache
 */
void DCItem::clearCache()
{
   for(uint32_t i = 0; i < m_cacheSize; i++)
      delete m_ppValueCache[i];
   MemFree(m_ppValueCache);
   m_ppValueCache = nullptr;
   m_cacheSize = 0;
}

/**
 * Load data collection items thresholds from database
 */
bool DCItem::loadThresholdsFromDB(DB_HANDLE hdb, DB_STATEMENT *preparedStatements)
{
   bool result = false;

	DB_STATEMENT hStmt = PrepareObjectLoadStatement(hdb, preparedStatements, LSI_DCI_THRESHOLDS,
	           _T("SELECT threshold_id,fire_value,rearm_value,check_function,")
              _T("check_operation,sample_count,script,event_code,current_state,")
              _T("rearm_event_code,repeat_interval,current_severity,")
				  _T("last_event_timestamp,state_before_maint,")
				  _T("last_checked_value,last_event_message,is_disabled,")
				  _T("deactivation_sample_count,regenerate_on_value_change FROM thresholds WHERE item_id=? ")
              _T("ORDER BY sequence_number"));
	if (hStmt != nullptr)
	{
		DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, m_id);
		DB_RESULT hResult = DBSelectPrepared(hStmt);
		if (hResult != nullptr)
		{
			int count = DBGetNumRows(hResult);
			if (count > 0)
			{
				m_thresholds = new ObjectArray<Threshold>(count, 8, Ownership::True);
				for(int i = 0; i < count; i++)
					m_thresholds->add(new Threshold(hResult, i, this));
			}
			DBFreeResult(hResult);
			result = true;
		}
	}
   return result;
}

/**
 * Save to database
 */
bool DCItem::saveToDatabase(DB_HANDLE hdb)
{
   static const WCHAR *columns[] = {
      L"node_id", L"template_id", L"name", L"source", L"datatype", L"polling_interval", L"retention_time",
      L"status", L"delta_calculation", L"transformation", L"description", L"instance", L"template_item_id",
      L"flags", L"resource_id", L"proxy_node", L"multiplier", L"units_name",
      L"perftab_settings", L"system_tag", L"snmp_port", L"snmp_raw_value_type", L"instd_method", L"instd_data",
      L"instd_filter", L"samples", L"sample_save_interval", L"comments", L"guid", L"npe_name", L"instance_retention_time",
      L"grace_period_start", L"related_object", L"polling_interval_src", L"retention_time_src",
      L"polling_schedule_type", L"retention_type", L"snmp_version", L"state_flags", L"all_rearmed_event",
      L"transformed_datatype", L"user_tag", L"thresholds_disable_end_time", L"snmp_context",
      L"anomaly_settings", L"anomaly_baseline_start", L"anomaly_profile", L"anomaly_profile_timestamp", L"ai_hint",
      L"aggregation_disabled", L"hourly_retention", L"daily_retention", L"aggregation_watermark",
      L"mapping_table_id", L"snmp_agent_name", L"retention_policy_id", nullptr
   };

	DB_STATEMENT hStmt = DBPrepareMerge(hdb, L"items", L"item_id", m_id, columns);
	if (hStmt == nullptr)
		return false;

   lock();

	DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, m_ownerId);
	DBBind(hStmt, 2, DB_SQLTYPE_INTEGER, m_templateId);
	DBBind(hStmt, 3, DB_SQLTYPE_VARCHAR, m_name, DB_BIND_STATIC, MAX_ITEM_NAME - 1);
	DBBind(hStmt, 4, DB_SQLTYPE_INTEGER, static_cast<int32_t>(m_source));
	DBBind(hStmt, 5, DB_SQLTYPE_INTEGER, static_cast<int32_t>(m_dataType));
	DBBind(hStmt, 6, DB_SQLTYPE_INTEGER, m_pollingInterval);
	DBBind(hStmt, 7, DB_SQLTYPE_INTEGER, m_retentionTime);
	DBBind(hStmt, 8, DB_SQLTYPE_INTEGER, static_cast<int32_t>(m_status));
	DBBind(hStmt, 9, DB_SQLTYPE_INTEGER, static_cast<int32_t>(m_deltaCalculation));
	DBBind(hStmt, 10, DB_SQLTYPE_TEXT, m_transformationScriptSource, DB_BIND_STATIC);
	DBBind(hStmt, 11, DB_SQLTYPE_VARCHAR, m_description, DB_BIND_STATIC, MAX_DB_STRING - 1);
	DBBind(hStmt, 12, DB_SQLTYPE_VARCHAR, m_instanceName, DB_BIND_STATIC, MAX_INSTANCE_LEN - 1);
	DBBind(hStmt, 13, DB_SQLTYPE_INTEGER, m_templateItemId);
	DBBind(hStmt, 14, DB_SQLTYPE_INTEGER, m_flags);
	DBBind(hStmt, 15, DB_SQLTYPE_INTEGER, m_resourceId);
	DBBind(hStmt, 16, DB_SQLTYPE_INTEGER, m_sourceNode);
	DBBind(hStmt, 17, DB_SQLTYPE_INTEGER, static_cast<int32_t>(m_multiplier));
	DBBind(hStmt, 18, DB_SQLTYPE_VARCHAR, m_unitName, DB_BIND_STATIC);
	DBBind(hStmt, 19, DB_SQLTYPE_TEXT, m_perfTabSettings, DB_BIND_STATIC);
	DBBind(hStmt, 20, DB_SQLTYPE_VARCHAR, m_systemTag, DB_BIND_STATIC, MAX_DCI_TAG_LENGTH - 1);
	DBBind(hStmt, 21, DB_SQLTYPE_INTEGER, (INT32)m_snmpPort);
	DBBind(hStmt, 22, DB_SQLTYPE_INTEGER, (INT32)m_snmpRawValueType);
	DBBind(hStmt, 23, DB_SQLTYPE_INTEGER, (INT32)m_instanceDiscoveryMethod);
	DBBind(hStmt, 24, DB_SQLTYPE_VARCHAR, m_instanceDiscoveryData, DB_BIND_STATIC, MAX_INSTANCE_LEN - 1);
	DBBind(hStmt, 25, DB_SQLTYPE_TEXT, m_instanceFilterSource, DB_BIND_STATIC);
	DBBind(hStmt, 26, DB_SQLTYPE_INTEGER, (INT32)m_sampleCount);
   DBBind(hStmt, 27, DB_SQLTYPE_INTEGER, m_sampleSaveInterval);
   DBBind(hStmt, 28, DB_SQLTYPE_TEXT, m_comments, DB_BIND_STATIC);
   DBBind(hStmt, 29, DB_SQLTYPE_VARCHAR, m_guid);
   DBBind(hStmt, 30, DB_SQLTYPE_VARCHAR, m_predictionEngine, DB_BIND_STATIC);
   DBBind(hStmt, 31, DB_SQLTYPE_INTEGER, m_instanceRetentionTime);
   DBBind(hStmt, 32, DB_SQLTYPE_INTEGER, static_cast<int32_t>(m_instanceGracePeriodStart));
   DBBind(hStmt, 33, DB_SQLTYPE_INTEGER, m_relatedObject);
   DBBind(hStmt, 34, DB_SQLTYPE_VARCHAR, m_pollingIntervalSrc, DB_BIND_STATIC, MAX_DB_STRING - 1);
   DBBind(hStmt, 35, DB_SQLTYPE_VARCHAR, m_retentionTimeSrc, DB_BIND_STATIC, MAX_DB_STRING - 1);
   TCHAR pt[2], rt[2];
   pt[0] = m_pollingScheduleType + '0';
   pt[1] = 0;
   rt[0] = m_retentionType + '0';
   rt[1] = 0;
   DBBind(hStmt, 36, DB_SQLTYPE_VARCHAR, pt, DB_BIND_STATIC);
   DBBind(hStmt, 37, DB_SQLTYPE_VARCHAR, rt, DB_BIND_STATIC);
   DBBind(hStmt, 38, DB_SQLTYPE_INTEGER, m_snmpVersion);
   DBBind(hStmt, 39, DB_SQLTYPE_INTEGER, m_stateFlags);
   DBBind(hStmt, 40, DB_SQLTYPE_INTEGER, m_allThresholdsRearmEvent);
   DBBind(hStmt, 41, DB_SQLTYPE_INTEGER, static_cast<int32_t>(m_transformedDataType));
   DBBind(hStmt, 42, DB_SQLTYPE_VARCHAR, m_userTag, DB_BIND_STATIC, MAX_DCI_TAG_LENGTH - 1);
   DBBind(hStmt, 43, DB_SQLTYPE_INTEGER, static_cast<uint32_t>(m_thresholdDisableEndTime));
   DBBind(hStmt, 44, DB_SQLTYPE_VARCHAR, m_snmpContext, DB_BIND_STATIC);
   DBBind(hStmt, 45, DB_SQLTYPE_TEXT, m_anomalySettings.isDefault() ? nullptr : m_anomalySettings.toJson(), DB_BIND_DYNAMIC);
   DBBind(hStmt, 46, DB_SQLTYPE_BIGINT, static_cast<int64_t>(m_anomalyBaselineStart));
   DBBind(hStmt, 47, DB_SQLTYPE_TEXT, createAnomalyProfileDocument(), DB_BIND_DYNAMIC);
   DBBind(hStmt, 48, DB_SQLTYPE_BIGINT, static_cast<int64_t>(m_anomalyProfileTimestamp));
   DBBind(hStmt, 49, DB_SQLTYPE_VARCHAR, m_aiHint, DB_BIND_STATIC, 2000);
   TCHAR am[2];
   am[0] = m_aggregationDisabled ? '1' : '0';
   am[1] = 0;
   DBBind(hStmt, 50, DB_SQLTYPE_VARCHAR, am, DB_BIND_STATIC);
   DBBind(hStmt, 51, DB_SQLTYPE_INTEGER, m_hourlyRetention);
   DBBind(hStmt, 52, DB_SQLTYPE_INTEGER, m_dailyRetention);
   DBBind(hStmt, 53, DB_SQLTYPE_BIGINT, m_aggregationWatermark);
   DBBind(hStmt, 54, DB_SQLTYPE_INTEGER, m_mappingTableId);
   DBBind(hStmt, 55, DB_SQLTYPE_VARCHAR, m_snmpAgentName, DB_BIND_STATIC, MAX_OBJECT_NAME - 1);
   DBBind(hStmt, 56, DB_SQLTYPE_INTEGER, m_retentionPolicyId);
   DBBind(hStmt, 57, DB_SQLTYPE_INTEGER, m_id);

   bool success = DBExecute(hStmt);
	DBFreeStatement(hStmt);

   // Delete non-existing thresholds
   if (getThresholdCount() > 0)
   {
      // Save thresholds
      if (success && (m_thresholds != nullptr))
      {
         for(int i = 0; (i < m_thresholds->size()) && success; i++)
            success = m_thresholds->get(i)->saveToDB(hdb, i);
      }

      if (success)
      {
         StringBuffer query(L"DELETE FROM thresholds WHERE item_id=");
         query.append(m_id);
         query.append(_T(" AND threshold_id NOT IN ("));
         for(int i = 0; i < getThresholdCount(); i++)
         {
            query.append(m_thresholds->get(i)->getId());
            query.append(_T(','));
         }
         query.shrink();
         query.append(_T(')'));
         success = DBQuery(hdb, query);
      }
   }
   else if (success)
   {
      success = ExecuteQueryOnObject(hdb, m_id, L"DELETE FROM thresholds WHERE item_id=?");
   }

   // Create record in raw_dci_values if needed
   if (success && !IsDatabaseRecordExist(hdb, L"raw_dci_values", L"item_id", m_id))
   {
      hStmt = DBPrepare(hdb, L"INSERT INTO raw_dci_values (item_id,raw_value,last_poll_time,cache_timestamp,anomaly_detected) VALUES (?,?,?,?,?)");
      if (hStmt != nullptr)
      {
         DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, m_id);
         DBBind(hStmt, 2, DB_SQLTYPE_VARCHAR, m_prevRawValue.getString(), DB_BIND_STATIC, 255);
         DBBind(hStmt, 3, DB_SQLTYPE_BIGINT, m_prevValueTimeStamp);
         DBBind(hStmt, 4, DB_SQLTYPE_BIGINT, (m_cacheLoaded  && (m_cacheSize > 0)) ? m_ppValueCache[m_cacheSize - 1]->getTimeStamp() : Timestamp::fromMilliseconds(0));
         DBBind(hStmt, 5, DB_SQLTYPE_VARCHAR, m_anomalyDetected ? L"1" : L"0", DB_BIND_STATIC);
         success = DBExecute(hStmt);
         DBFreeStatement(hStmt);
      }
      else
      {
         success = false;
      }
   }

   unlock();
	return success ? DCObject::saveToDatabase(hdb) : false;
}

/**
 * Check if this DCI is eligible for data aggregation (any tier).
 * Does NOT consult the global DataCollection.Aggregation.Enabled switch -
 * callers are expected to evaluate that separately.
 *
 * Eligibility criteria (per issue #419 design):
 *   - Per-DCI aggregation opt-out is not set
 *   - Numeric data type (min/max/avg are undefined for strings/null)
 *   - Effective collection interval not coarser than bucket/2 of the daily tier
 *     (>12h interval means raw is already at daily granularity or coarser)
 */
bool DCItem::isAggregationEligible() const
{
   if (m_aggregationDisabled)
      return false;

   int dataType = getTransformedDataType();
   switch(dataType)
   {
      case DCI_DT_INT:
      case DCI_DT_UINT:
      case DCI_DT_INT64:
      case DCI_DT_UINT64:
      case DCI_DT_FLOAT:
      case DCI_DT_COUNTER32:
      case DCI_DT_COUNTER64:
         break;
      default:
         return false;
   }

   // Daily tier requires collection interval <= 12 hours (43200 s) for non-degenerate aggregates
   return getEffectivePollingInterval() <= 43200;
}

/**
 * Stricter variant of isAggregationEligible() for the hourly tier: requires the polling
 * interval to be no coarser than half the hourly bucket (1800 s) so each bucket can
 * carry >=2 samples. Without this, hourly aggregates degenerate to a single sample per
 * bucket (min=max=avg) and the chart viewer should fall back to a coarser tier or raw.
 */
bool DCItem::isHourlyAggregationEligible() const
{
   return isAggregationEligible() && (getEffectivePollingInterval() <= 1800);
}

/**
 * Is aggregation actively producing rows for this DCI right now?
 *
 * Combines eligibility (numeric, not too coarse, not opted out) with the global
 * master switch. Callers should read the master switch once and pass it in to avoid
 * repeated config lookups inside hot loops.
 */
bool DCItem::isAggregationActive(bool globalEnabled) const
{
   return globalEnabled && isAggregationEligible();
}

/**
 * Hot-path late-data handler: if a raw sample arrives with a timestamp older than the
 * current watermark, push the watermark back to that timestamp so the next rollup pass
 * re-aggregates any affected buckets.
 *
 * Must be called with the DCItem mutex held (same lock as processNewValue). The SQL
 * UPDATE is queued via QueueSQLRequest, not executed synchronously.
 *
 * Design rationale: agents send cached data in chronological order on reconnect, so the
 * first post-reconnect sample triggers one UPDATE; subsequent samples see the already
 * pushed-back watermark and do nothing.
 */
void DCItem::pushBackAggregationWatermark(int64_t timestampMs)
{
   if (timestampMs <= 0)
      return;
   if (m_aggregationWatermark > 0 && timestampMs >= m_aggregationWatermark)
      return;
   if (m_aggregationWatermark == 0)
      return;   // 0 means "no backlog" / first rollup will pick up everything newer than now-closeWindow

   m_aggregationWatermark = timestampMs;

   wchar_t query[256];
   nx_swprintf(query, 256,
      L"UPDATE items SET aggregation_watermark=" INT64_FMT
      L" WHERE item_id=%u AND (aggregation_watermark IS NULL OR aggregation_watermark>" INT64_FMT L")",
      timestampMs, m_id, timestampMs);
   QueueSQLRequest(query);
}

/**
 * Rollup-side watermark advance with in-memory compare-and-swap. Advances m_aggregationWatermark
 * to newWatermark only if it still equals expectedStart (i.e., no hot-path push-back happened
 * during the rollup pass). On CAS failure, writes the current in-memory value to *currentOut.
 *
 * Returns true on successful advance.
 */
bool DCItem::tryAdvanceAggregationWatermark(int64_t expectedStart, int64_t newWatermark, int64_t *currentOut)
{
   lock();
   if (m_aggregationWatermark != expectedStart)
   {
      if (currentOut != nullptr)
         *currentOut = m_aggregationWatermark;
      unlock();
      return false;
   }
   m_aggregationWatermark = newWatermark;
   unlock();
   return true;
}

/**
 * Set the in-memory aggregation watermark to timestampMs unless the watermark already
 * represents an equal or older bucket. Used by the one-shot non-TSDB backfill: unlike
 * pushBackAggregationWatermark, this also acts when the current value is 0/NULL
 * (the "fresh DCI" state), which is precisely the case the backfill targets. Caller
 * is responsible for the corresponding UPDATE on items.aggregation_watermark.
 *
 * Returns true if the watermark was updated.
 */
bool DCItem::setInitialAggregationWatermark(int64_t timestampMs)
{
   if (timestampMs <= 0)
      return false;
   lock();
   if ((m_aggregationWatermark > 0) && (m_aggregationWatermark <= timestampMs))
   {
      unlock();
      return false;
   }
   m_aggregationWatermark = timestampMs;
   unlock();
   return true;
}

/**
 * Check last value for threshold violations. Original DCI is a pointer to source DCI
 * if threshold check is performed on shadow copy or nullptr otherwise.
 */
void DCItem::checkThresholds(ItemValue &value, const shared_ptr<DCObject>& originalDci)
{
	if (m_thresholds == nullptr)
		return;

	auto owner = m_owner.lock();

   bool hasActiveThresholds = false;
	bool thresholdDeactivated = false;
	bool resendActivationEvent = false;
   for(int i = 0; i < m_thresholds->size(); i++)
   {
		Threshold *t = m_thresholds->get(i);
		uint32_t thresholdId = t->getId();
      ItemValue checkValue, thresholdValue;
      ThresholdCheckResult result = t->check(value, m_ppValueCache, checkValue, thresholdValue, owner, this);
      t->setLastCheckedValue(checkValue);
      switch(result)
      {
         case ThresholdCheckResult::VALUE_CHANGED:
         case ThresholdCheckResult::ACTIVATED:
            {
               shared_ptr<DCObject> sharedThis((originalDci != nullptr) ? originalDci : shared_from_this());
               EventBuilder builder(t->getEventCode(), m_ownerId);
               builder
                  .dci(m_id)
                  .param(_T("dciName"), m_name)
                  .param(_T("dciDescription"), m_description)
                  .param(_T("thresholdValue"), thresholdValue.getString())
                  .param(_T("currentValue"), checkValue.getString())
                  .param(_T("dciId"), m_id, EventBuilder::OBJECT_ID_FORMAT)
                  .param(_T("instance"), m_instanceName)
                  .param(_T("isRepeatedEvent"), _T("0"))
                  .param(_T("dciValue"), value.getString())
                  .param(_T("operation"), t->getOperation())
                  .param(_T("function"), t->getFunction())
                  .param(_T("pollCount"), t->getSampleCount())
                  .param(_T("thresholdDefinition"), t->getTextualDefinition())
                  .param(_T("instanceValue"), m_instanceDiscoveryData)
                  .param(_T("instanceName"), m_instanceName)
                  .param(_T("thresholdId"), thresholdId);
               addAnomalyEventParameters(&builder, *t);
               builder.post([sharedThis, thresholdId] (Event *e) { static_cast<DCItem&>(*sharedThis).markLastThresholdEvent(thresholdId, e->getSeverity(), e->getMessage()); });

               // Schedule repeat event if interval is configured
               uint32_t repeatInterval = (t->getRepeatInterval() == -1) ? g_thresholdRepeatInterval : static_cast<uint32_t>(t->getRepeatInterval());
               if (repeatInterval > 0)
               {
                  t->incrementActivationSequence();
                  ScheduleThresholdRepeatEvent(m_ownerId, m_id, thresholdId, t->getActivationSequence(), repeatInterval);
               }
            }
            if (!(m_flags & DCF_ALL_THRESHOLDS))
               i = m_thresholds->size();  // Stop processing
            NotifyClientsOnThresholdChange(m_ownerId, m_id, thresholdId, nullptr, result);
            hasActiveThresholds = true;
            break;
         case ThresholdCheckResult::DEACTIVATED:
            {
               shared_ptr<DCObject> sharedThis((originalDci != nullptr) ? originalDci : shared_from_this());
               EventBuilder(t->getRearmEventCode(), m_ownerId)
                  .dci(m_id)
                  .param(_T("dciName"), m_name)
                  .param(_T("dciDescription"), m_description)
                  .param(_T("dciId"), m_id, EventBuilder::OBJECT_ID_FORMAT)
                  .param(_T("instance"), m_instanceName)
                  .param(_T("thresholdValue"), thresholdValue.getString())
                  .param(_T("currentValue"), checkValue.getString())
                  .param(_T("dciValue"), value.getString())
                  .param(_T("operation"), t->getOperation())
                  .param(_T("function"), t->getFunction())
                  .param(_T("pollCount"), t->getSampleCount())
                  .param(_T("thresholdDefinition"), t->getTextualDefinition())
                  .param(_T("instanceValue"), m_instanceDiscoveryData)
                  .param(_T("instanceName"), m_instanceName)
                  .param(_T("thresholdId"), thresholdId)
                  .post([sharedThis, thresholdId] (Event *e) { static_cast<DCItem&>(*sharedThis).markLastThresholdEvent(thresholdId, SEVERITY_NORMAL, nullptr); });
            }
            if (!(m_flags & DCF_ALL_THRESHOLDS))
            {
               // this flag used to re-send activation event for next active threshold
               resendActivationEvent = true;
            }
            NotifyClientsOnThresholdChange(m_ownerId, m_id, thresholdId, nullptr, result);
            thresholdDeactivated = true;
            break;
         case ThresholdCheckResult::ALREADY_ACTIVE:
            // Handle resendActivationEvent (DCF_ALL_THRESHOLDS mode - re-send event when another threshold deactivates)
            if (resendActivationEvent)
            {
               shared_ptr<DCObject> sharedThis((originalDci != nullptr) ? originalDci : shared_from_this());
               EventBuilder builder(t->getEventCode(), m_ownerId);
               builder
                  .dci(m_id)
                  .param(_T("dciName"), m_name)
                  .param(_T("dciDescription"), m_description)
                  .param(_T("thresholdValue"), thresholdValue.getString())
                  .param(_T("currentValue"), checkValue.getString())
                  .param(_T("dciId"), m_id, EventBuilder::OBJECT_ID_FORMAT)
                  .param(_T("instance"), m_instanceName)
                  .param(_T("isRepeatedEvent"), _T("1"))
                  .param(_T("dciValue"), value.getString())
                  .param(_T("operation"), t->getOperation())
                  .param(_T("function"), t->getFunction())
                  .param(_T("pollCount"), t->getSampleCount())
                  .param(_T("thresholdDefinition"), t->getTextualDefinition())
                  .param(_T("instanceValue"), m_instanceDiscoveryData)
                  .param(_T("instanceName"), m_instanceName)
                  .param(_T("thresholdId"), thresholdId);
               addAnomalyEventParameters(&builder, *t);
               builder.post([sharedThis, thresholdId] (Event *e) { static_cast<DCItem&>(*sharedThis).markLastThresholdEvent(thresholdId, e->getSeverity(), e->getMessage()); });
            }
            // Note: Repeat events are now handled by dedicated timer, not tied to polling
            if (!(m_flags & DCF_ALL_THRESHOLDS))
            {
               i = m_thresholds->size();  // Threshold condition still true, stop processing
            }
            resendActivationEvent = false;
            hasActiveThresholds = true;
            break;
         default:
            break;
      }
   }

   if (thresholdDeactivated && !hasActiveThresholds && (m_allThresholdsRearmEvent != 0))
   {
      EventBuilder(m_allThresholdsRearmEvent, m_ownerId)
         .dci(m_id)
         .param(_T("dciName"), m_name)
         .param(_T("dciDescription"), m_description)
         .param(_T("dciId"), m_id, EventBuilder::OBJECT_ID_FORMAT)
         .param(_T("instance"), m_instanceName)
         .param(_T("dciValue"), value.getString())
         .param(_T("instanceValue"), m_instanceDiscoveryData)
         .param(_T("instanceName"), m_instanceName)
         .post();
   }
}

/**
 * Create NXCP message with item data
 */
void DCItem::createMessage(NXCPMessage *pMsg)
{
	DCObject::createMessage(pMsg);

   lock();
   pMsg->setField(VID_DCI_DATA_TYPE, static_cast<uint16_t>(m_dataType));
   pMsg->setField(VID_TRANSFORMED_DATA_TYPE, static_cast<uint16_t>(m_transformedDataType));
   pMsg->setField(VID_DCI_DELTA_CALCULATION, static_cast<uint16_t>(m_deltaCalculation));
   pMsg->setField(VID_SAMPLE_COUNT, static_cast<uint16_t>(m_sampleCount));
   pMsg->setField(VID_SAMPLE_SAVE_INTERVAL, m_sampleSaveInterval);
	pMsg->setField(VID_MULTIPLIER, static_cast<uint32_t>(m_multiplier));
	pMsg->setField(VID_SNMP_RAW_VALUE_TYPE, m_snmpRawValueType);
   pMsg->setField(VID_UNITS_NAME, m_unitName);
   pMsg->setField(VID_MAPPING_TABLE_ID, m_mappingTableId);
   pMsg->setField(VID_DEACTIVATION_EVENT, m_allThresholdsRearmEvent);
   pMsg->setField(VID_AI_HINT, m_aiHint);
   json_t *anomalySettings = m_anomalySettings.toJson();
   char *anomalySettingsText = json_dumps(anomalySettings, JSON_COMPACT);
   pMsg->setFieldFromUtf8String(VID_ANOMALY_SETTINGS, anomalySettingsText);
   MemFree(anomalySettingsText);
   json_decref(anomalySettings);
   pMsg->setField(VID_DCI_AGGREGATION_DISABLED, m_aggregationDisabled);
   pMsg->setField(VID_DCI_HOURLY_RETENTION, m_hourlyRetention);
   pMsg->setField(VID_DCI_DAILY_RETENTION, m_dailyRetention);
	if (m_thresholds != nullptr)
	{
		pMsg->setField(VID_NUM_THRESHOLDS, static_cast<uint32_t>(m_thresholds->size()));
		uint32_t fieldId = VID_DCI_THRESHOLD_BASE;
		for(int i = 0; i < m_thresholds->size(); i++, fieldId += 20)
			m_thresholds->get(i)->fillMessage(pMsg, fieldId);
	}
	else
	{
		pMsg->setField(VID_NUM_THRESHOLDS, static_cast<uint32_t>(0));
	}
   unlock();
}

/**
 * Clear interface utilization if this DCI is an interface traffic indicator
 */
void DCItem::clearInterfaceUtilization()
{
   if ((m_relatedObject != 0) && !m_systemTag.isEmpty())
   {
      String tag(m_systemTag.str());
      if (tag.startsWith(L"iface.inbound.") || tag.startsWith(L"iface.outbound."))
      {
         shared_ptr<Interface> iface = static_pointer_cast<Interface>(FindObjectById(m_relatedObject, OBJECT_INTERFACE));
         if (iface != nullptr)
         {
            if (tag.startsWith(L"iface.inbound."))
               iface->setInboundUtilization(-1);
            else
               iface->setOutboundUtilization(-1);
         }
      }
   }
}

/**
 * Clear related object data (called on status change to NOT_SUPPORTED or DISABLED)
 */
void DCItem::clearRelatedObjectData()
{
   clearInterfaceUtilization();
}

/**
 * Delete item and collected data from database
 */
void DCItem::deleteFromDatabase()
{
   clearInterfaceUtilization();
	DCObject::deleteFromDatabase();

   TCHAR query[256];
   _sntprintf(query, sizeof(query) / sizeof(TCHAR), _T("DELETE FROM items WHERE item_id=%u"), m_id);
   QueueSQLRequest(query);
   _sntprintf(query, sizeof(query) / sizeof(TCHAR), _T("DELETE FROM thresholds WHERE item_id=%u"), m_id);
   QueueSQLRequest(query);
   QueueRawDciDataDelete(m_id);
   nx_swprintf(query, 256, L"DELETE FROM dci_sample_attributes WHERE item_id=%u", m_id);
   QueueSQLRequest(query);

   auto owner = m_owner.lock();
   if ((owner != nullptr) && owner->isDataCollectionTarget() && (g_dbSyntax != DB_SYNTAX_TSDB))
      static_cast<DataCollectionTarget*>(owner.get())->scheduleItemDataCleanup(m_id);
}

/**
 * Update item from NXCP message. Returns false, without changing anything, if message contains invalid anomaly detection settings.
 */
bool DCItem::updateFromMessage(const NXCPMessage& msg, uint32_t *numMaps, uint32_t **mapIndex, uint32_t **mapId)
{
   json_t *anomalySettings = nullptr;
   if (msg.isFieldExist(VID_ANOMALY_SETTINGS))
   {
      char *anomalySettingsText = msg.getFieldAsUtf8String(VID_ANOMALY_SETTINGS);
      anomalySettings = json_loads(anomalySettingsText, 0, nullptr);
      MemFree(anomalySettingsText);
      if (!AnomalySettings::validate(anomalySettings))
      {
         json_decref(anomalySettings);
         return false;
      }
   }

	DCObject::updateFromMessage(msg);

   lock();

   m_dataType = (BYTE)msg.getFieldAsUInt16(VID_DCI_DATA_TYPE);
   m_transformedDataType = (BYTE)msg.getFieldAsUInt16(VID_TRANSFORMED_DATA_TYPE);
   m_deltaCalculation = (BYTE)msg.getFieldAsUInt16(VID_DCI_DELTA_CALCULATION);
	m_sampleCount = msg.getFieldAsInt16(VID_SAMPLE_COUNT);
	m_sampleSaveInterval = msg.getFieldAsInt32(VID_SAMPLE_SAVE_INTERVAL);
	m_multiplier = msg.getFieldAsInt32(VID_MULTIPLIER);
	m_unitName = msg.getFieldAsSharedString(VID_UNITS_NAME);
	m_mappingTableId = msg.getFieldAsUInt32(VID_MAPPING_TABLE_ID);
	m_snmpRawValueType = msg.getFieldAsUInt16(VID_SNMP_RAW_VALUE_TYPE);
	m_allThresholdsRearmEvent = msg.getFieldAsUInt32(VID_DEACTIVATION_EVENT);
	m_aiHint = msg.getFieldAsSharedString(VID_AI_HINT);
	if (msg.isFieldExist(VID_DCI_AGGREGATION_DISABLED))
	   m_aggregationDisabled = msg.getFieldAsBoolean(VID_DCI_AGGREGATION_DISABLED);
	if (msg.isFieldExist(VID_DCI_HOURLY_RETENTION))
	   m_hourlyRetention = msg.getFieldAsInt32(VID_DCI_HOURLY_RETENTION);
	if (msg.isFieldExist(VID_DCI_DAILY_RETENTION))
	   m_dailyRetention = msg.getFieldAsInt32(VID_DCI_DAILY_RETENTION);
   if (anomalySettings != nullptr)
   {
      m_anomalySettings = AnomalySettings(anomalySettings);
      json_decref(anomalySettings);
   }
   onAnomalyConfigurationChange();

   // Update thresholds
   uint32_t numThresholds = msg.getFieldAsUInt32(VID_NUM_THRESHOLDS);
   Buffer<uint32_t> newThresholdIds(numThresholds);
   *mapIndex = MemAllocArray<uint32_t>(numThresholds);
   *mapId = MemAllocArray<uint32_t>(numThresholds);
   *numMaps = 0;

   // Read all new threshold ids from message
   for(uint32_t i = 0, fieldId = VID_DCI_THRESHOLD_BASE; i < numThresholds; i++, fieldId += 20)
   {
      newThresholdIds[i] = msg.getFieldAsUInt32(fieldId);
   }

   // Check if some thresholds was deleted, and reposition others if needed
   Buffer<Threshold*> newThresholdObjects(numThresholds);
   for(int i = 0; i < getThresholdCount(); i++)
   {
      uint32_t j;
      for(j = 0; j < numThresholds; j++)
         if (m_thresholds->get(i)->getId() == newThresholdIds[j])
            break;
      if (j == numThresholds)
      {
         // No threshold with that id in new list, delete it
			m_thresholds->remove(i);
         i--;
      }
      else
      {
         // Move existing thresholds to appropriate positions in new list
         newThresholdObjects[j] = m_thresholds->get(i);
      }
   }

   // Add or update thresholds
   for(uint32_t i = 0, dwId = VID_DCI_THRESHOLD_BASE; i < numThresholds; i++, dwId += 20)
   {
      if (newThresholdIds[i] == 0)    // New threshold?
      {
         newThresholdObjects[i] = new Threshold(this);
         newThresholdObjects[i]->createId();

         // Add index -> id mapping
         (*mapIndex)[*numMaps] = i;
         (*mapId)[*numMaps] = newThresholdObjects[i]->getId();
         (*numMaps)++;
      }
      if (newThresholdObjects[i] != nullptr)
         newThresholdObjects[i]->updateFromMessage(msg, dwId);
   }

	if (numThresholds > 0)
	{
		if (m_thresholds != nullptr)
		{
			m_thresholds->setOwner(Ownership::False);
			m_thresholds->clear();
			m_thresholds->setOwner(Ownership::True);
		}
		else
		{
			m_thresholds = new ObjectArray<Threshold>((int)numThresholds, 8, Ownership::True);
		}
		for(uint32_t i = 0; i < numThresholds; i++)
      {
         if (newThresholdObjects[i] != nullptr)
			   m_thresholds->add(newThresholdObjects[i]);
      }
	}
	else
	{
		delete_and_null(m_thresholds);
	}

	// Update data type in thresholds
   for(int i = 0; i < getThresholdCount(); i++)
      m_thresholds->get(i)->setDataType(getTransformedDataType());

   updateCacheSizeInternal(true);
   unlock();
   return true;
}

/**
 * Process new value with sample attributes. This is the only way to write sample attributes, and it is
 * accepted only for DCIs with origin "computed". Past data points are always allowed. Sample with
 * quality MISSING has no value: only attributes are written, so it is a gap for consumers
 * that are not aware of sample attributes. Sample replaces stored sample with same timestamp, and it is
 * already in the database when this method returns (it is not passed through writer queue).
 *
 * @return true if sample was accepted, false if it was rejected or cannot be written to the database
 */
bool DCItem::processNewValue(Timestamp timestamp, double value, const SampleAttributes& attributes)
{
   if (m_source != DS_COMPUTED)
      return false;

   if (attributes.bounded && (attributes.quality != SampleQuality::MISSING) && (!std::isfinite(attributes.lower) || !std::isfinite(attributes.upper)))
      return false;

   if (!std::isfinite(attributes.completeness))
      return false;

   if (attributes.quality == SampleQuality::MISSING)
   {
      lock();
      bool store = (m_retentionType != DC_RETENTION_NONE);
      unlock();
      if (!store)
         return true;
      if (!ReplaceSampleAttributes(timestamp, m_ownerId, m_id, getStorageClass(), attributes))
         return false;
      lock();
      removeCachedValue(timestamp);
      unlock();
      return true;
   }

   if (!std::isfinite(value))
      return false;

   wchar_t buffer[64];
   nx_swprintf(buffer, 64, L"%.15g", value);

   bool updateStatus;
   DataCollectionError error = processNewValue(timestamp, buffer, &updateStatus, true, &attributes);
   if (error != DCE_SUCCESS)
   {
      processNewError(error, Timestamp::now());
      return false;
   }

   if (updateStatus)
   {
      auto owner = m_owner.lock();
      if (owner != nullptr)
         owner->calculateCompoundStatus(false);
   }
   return true;
}

/**
 * Process new collected value. Any returned value other than DCE_SUCCESS or DCE_IGNORE will be converted
 * into data collection error with that error as a reason code.
 * If allowPastDataPoints is false, data points with timestamp older than last stored one
 * will be skipped and DCE_IGNORE returned. Sample attributes (can be nullptr) are written only if value itself
 * is written into database; sample with attributes replaces stored sample with same timestamp
 * and is written on calling thread. If that write fails, the sample is not accepted: value cache and last value
 * are not updated, and the value is not checked against thresholds.
 *
 * @return DCE_SUCCESS on success, DCE_IGNORE if value was skipped, or reason code on failure
 */
DataCollectionError DCItem::processNewValue(Timestamp timestamp, const wchar_t *originalValue, bool *updateStatus, bool allowPastDataPoints, const SampleAttributes *attributes)
{
   ItemValue rawValue, *pValue;

   *updateStatus = false;

   lock();

   auto owner = m_owner.lock();

   // Normally m_owner shouldn't be NULL for polled items, but who knows...
   if (owner == nullptr)
   {
      unlock();
      return DCE_COLLECTION_ERROR;
   }

   if (!allowPastDataPoints && (timestamp < m_lastValueTimestamp))
   {
      // Old value, ignore
      unlock();
      return DCE_IGNORE;
   }

   // Create new ItemValue object and transform it as needed
   pValue = new ItemValue(originalValue, timestamp, false);
   Timestamp prevValueTimestamp = m_prevValueTimeStamp;   // Start of interval covered by this value (null on first poll)
   if (m_prevValueTimeStamp.isNull())
      m_prevRawValue = *pValue;  // Delta should be zero for first poll
   rawValue = *pValue;

   // Cluster can have only aggregated data, and transformation
   // should not be used on aggregation
   if ((owner->getObjectClass() != OBJECT_CLUSTER) || (m_flags & DCF_TRANSFORM_AGGREGATED))
   {
      DataCollectionError error = transform(*pValue, (timestamp > m_prevValueTimeStamp) ? (timestamp - m_prevValueTimeStamp) : 0);
      if (error != DCE_SUCCESS)
      {
         unlock();
         delete pValue;
         return error;
      }
   }

   // Check if this is the N-th sample that should be saved
   bool shouldSave = true;
   if (m_sampleSaveInterval > 1)
   {
      m_sampleSaveCounter++;
      if (m_sampleSaveCounter < m_sampleSaveInterval)
         shouldSave = false;
      else
         m_sampleSaveCounter = 0;
   }

   // Then check if user wants to collect all values or only changed values
   if (shouldSave && isStoreChangesOnly())
      shouldSave = m_cacheLoaded && (m_cacheSize > 0) && (wcscmp(pValue->getString(), m_ppValueCache[0]->getString()) != 0);

   bool storedInDb = false;
   if (shouldSave && (attributes != nullptr) && (m_retentionType != DC_RETENTION_NONE))
   {
      // Sample with attributes replaces stored sample with same timestamp. It is written with this DCI
      // unlocked and without writer queue, so that repeated writes for same timestamp cannot be reordered.
      // It is written before any change to the state of this DCI, so that failed write leaves no trace of the sample.
      DCObjectStorageClass storageClass = getStorageClass();
      unlock();
      if (!ReplaceIDataRecord(timestamp, owner->getId(), m_id, originalValue, pValue->getString(), storageClass, attributes))
      {
         nxlog_debug_tag(DEBUG_TAG_DC_COLLECTOR, 4, L"DCItem::processNewValue(%s [%u]): cannot write sample with timestamp " INT64_FMT L" to database",
            m_name.cstr(), m_id, timestamp.asMilliseconds());
         delete pValue;
         return DCE_COLLECTION_ERROR;
      }
      lock();
      storedInDb = true;
   }

   m_errorCount = 0;
   m_lastCollectionError = DCE_SUCCESS;

   if (isStatusDCO() && (timestamp > m_prevValueTimeStamp) && ((m_cacheSize == 0) || !m_cacheLoaded || (pValue->getUInt32() != m_ppValueCache[0]->getUInt32())))
   {
      *updateStatus = true;
   }

   if (timestamp > m_prevValueTimeStamp)
   {
      checkForAnomaly(timestamp, *pValue);

      m_prevRawValue = rawValue;
      m_prevValueTimeStamp = timestamp;

      // Save raw value into database
      QueueRawDciDataUpdate(timestamp, m_id, originalValue, pValue->getString(),
         (m_cacheLoaded && (m_cacheSize > 0)) ? m_ppValueCache[m_cacheSize - 1]->getTimeStamp() : Timestamp::fromMilliseconds(0), m_anomalyDetected);
   }

   if (shouldSave)
   {
      // Save transformed value to database (sample with attributes is already there)
      if (m_retentionType != DC_RETENTION_NONE)
      {
         if (attributes == nullptr)
         {
            QueueIDataInsert(timestamp, owner->getId(), m_id, originalValue, pValue->getString(), getStorageClass());
            storedInDb = true;
         }

         // If aggregation is active and this sample pre-dates our rollup watermark,
         // push the watermark back so the next rollup pass re-aggregates the affected bucket.
         if ((g_dbSyntax != DB_SYNTAX_TSDB) && !(g_flags & AF_SINGLE_TABLE_PERF_DATA) &&
             isAggregationActive(ConfigReadBoolean(L"DataCollection.Aggregation.Enabled", false)))
            pushBackAggregationWatermark(timestamp.asMilliseconds());
      }

      if (g_flags & AF_PERFDATA_STORAGE_DRIVER_LOADED)
      {
         // Operate on copy with this DCI unlocked to prevent deadlock if fan-out driver access owning object
         DCItem copy(this, false, false);
         unlock();
         PerfDataStorageRequest(&copy, timestamp, prevValueTimestamp, pValue->getString());
         lock();
      }
   }

   // Feed the value to the standby cluster node (raw value keeps delta-calculation
   // state fresh across failover; stored values pre-warm the standby's value cache).
   // No-op outside cluster mode or when the feed is disabled or the peer is down.
   HAChannelFeedDataValue(owner->getId(), m_id, timestamp, originalValue, pValue->getString(), storedInDb, m_anomalyDetected);

   // Check thresholds
   Timestamp now = Timestamp::now();
   if (m_cacheLoaded && (timestamp >= m_prevValueTimeStamp) &&
       ((m_thresholdDisableEndTime == 0) || (m_thresholdDisableEndTime > 0 && m_thresholdDisableEndTime < timestamp.asTime())) &&
       ((g_offlineDataRelevanceTime <= 0) || (timestamp > (now - g_offlineDataRelevanceTime))))
   {
      if (hasScriptThresholds())
      {
         // Run threshold check with DCI unlocked if there are script thresholds
         // to avoid possible server deadlock if script causes agent reconnect
         // Shadow copy has to be shared one because threshold check may require
         // shared pointer to DCI for additional background processing
         shared_ptr<DCItem> shadowCopy = make_shared<DCItem>(this, true);
         unlock();
         shadowCopy->checkThresholds(*pValue, shared_from_this());
         lock();

         // Reconcile threshold updates
         for(int i = 0; i < shadowCopy->m_thresholds->size(); i++)
         {
            Threshold *src = shadowCopy->m_thresholds->get(i);
            Threshold *dst = getThresholdById(src->getId());
            if (dst != nullptr)
            {
               dst->reconcile(*src);
            }
         }
      }
      else
      {
         checkThresholds(*pValue, nullptr);
      }

      if ((m_thresholdDisableEndTime > 0) && (m_thresholdDisableEndTime < now.asTime()))
      {
         // Thresholds were disabled, reset disable end time
         m_thresholdDisableEndTime = 0;
         getOwner()->markAsModified(MODIFY_DATA_COLLECTION);
      }
   }

   // If DCI is related to interface and marked as inbound or outbound traffic indicator, update interface utilization
   if ((m_relatedObject != 0) && !m_systemTag.isEmpty() && (m_systemTag.str().startsWith(L"iface.inbound.") || m_systemTag.str().startsWith(L"iface.outbound.")))
   {
      int64_t value = pValue->getInt64();
      if (value >= 0)
      {
         shared_ptr<Interface> iface = static_pointer_cast<Interface>(FindObjectById(m_relatedObject, OBJECT_INTERFACE));
         if ((iface != nullptr) && (iface->getSpeed() > 0))
         {
            String tag(m_systemTag.str());
            ThreadPoolExecute(g_mainThreadPool,
               [iface, value, tag] () -> void
               {
                  int32_t u;
                  if (tag.endsWith(L".util"))
                  {
                     u = static_cast<int32_t>(value) * 10;
                  }
                  else
                  {
                     uint64_t speed = iface->getSpeed();
                     if (speed > 0)
                     {
                        u = static_cast<int32_t>((tag.endsWith(L".bytes") ? value * 8 : value) * 1000 / iface->getSpeed());
                     }
                     else
                     {
                        u = 0;
                     }
                  }
                  if (u > 1000)
                     u = 1000;
                  if (tag.startsWith(L"iface.inbound."))
                     iface->setInboundUtilization(u);
                  else
                     iface->setOutboundUtilization(u);
               });
         }
      }
   }

   // Update cache
   uint32_t replacedIndex = m_cacheSize;
   if (attributes != nullptr)
   {
      // Sample with attributes replaces sample with same timestamp
      for(uint32_t i = 0; i < m_cacheSize; i++)
      {
         if (m_ppValueCache[i]->getTimeStamp() == timestamp)
         {
            replacedIndex = i;
            break;
         }
      }
   }
   if (replacedIndex < m_cacheSize)
   {
      delete m_ppValueCache[replacedIndex];
      m_ppValueCache[replacedIndex] = pValue;
   }
   else if ((m_cacheSize > 0) && (timestamp >= m_prevValueTimeStamp))
   {
      delete m_ppValueCache[m_cacheSize - 1];
      memmove(&m_ppValueCache[1], m_ppValueCache, sizeof(ItemValue *) * (m_cacheSize - 1));
      m_ppValueCache[0] = pValue;
      m_lastValueTimestamp = timestamp;
   }
   else if (!m_cacheLoaded && (m_requiredCacheSize == 1))
   {
      // If required cache size is 1 and we got value before cache loader
      // loads DCI cache then update it directly
      for(uint32_t i = 0; i < m_cacheSize; i++)
         delete m_ppValueCache[i];

      if (m_cacheSize != m_requiredCacheSize)
      {
         m_ppValueCache = MemReallocArray(m_ppValueCache, m_requiredCacheSize);
         m_cacheSize = m_requiredCacheSize;
      }

      m_ppValueCache[0] = pValue;
      m_cacheLoaded = true;
      m_lastValueTimestamp = timestamp;
   }
   else
   {
      delete pValue;
   }

   unlock();

   return DCE_SUCCESS;
}

/**
 * Apply a value collected by the active cluster node to this standby node's
 * in-memory state (HA data collection feed). Mirrors the memory effects of
 * processNewValue without transformation, threshold processing or storage -
 * the value already went through all of that on the active node. The raw
 * value keeps delta-calculation state fresh for failover; stored values
 * pre-warm the value cache so activation does not need to reload it from
 * the database.
 */
void DCItem::feedValueFromPeer(Timestamp timestamp, const wchar_t *rawValue, const wchar_t *transformedValue, bool storedInDb, bool anomalyDetected)
{
   lock();

   if (timestamp > m_prevValueTimeStamp)
   {
      m_prevRawValue = ItemValue(rawValue, timestamp, false);
      m_prevValueTimeStamp = timestamp;
      m_lastPollTime = timestamp;
      m_anomalyDetected = anomalyDetected;
   }

   // The required cache size is normally calculated by the activation-time
   // cache loading pass and is still 0 on a standby - calculate it on first
   // use (cheap when the item does not qualify for caching)
   if (storedInDb && !m_cacheLoaded && (m_requiredCacheSize == 0))
   {
      auto owner = m_owner.lock();
      if (owner != nullptr)
         m_requiredCacheSize = calculateRequiredCacheSize(*owner);
   }

   // Insert stored values at the cache head, mirroring what a cache reload
   // from the history table would produce. The cache grows towards the
   // required size (the passive loader queue is not serviced on a standby)
   // and is marked loaded once fully populated, so reloadCache() at
   // activation skips the database read.
   if (storedInDb && (m_requiredCacheSize > 0) &&
       ((m_cacheSize == 0) || (timestamp > m_ppValueCache[0]->getTimeStamp())))
   {
      if (m_cacheSize < m_requiredCacheSize)
      {
         m_ppValueCache = MemReallocArray(m_ppValueCache, m_cacheSize + 1);
         memmove(&m_ppValueCache[1], m_ppValueCache, sizeof(ItemValue*) * m_cacheSize);
         m_cacheSize++;
      }
      else
      {
         delete m_ppValueCache[m_cacheSize - 1];
         memmove(&m_ppValueCache[1], m_ppValueCache, sizeof(ItemValue*) * (m_cacheSize - 1));
      }
      m_ppValueCache[0] = new ItemValue(transformedValue, timestamp, false);
      m_lastValueTimestamp = timestamp;
      if ((m_cacheSize == m_requiredCacheSize) && !m_cacheLoaded)
      {
         m_cacheLoaded = true;
         nxlog_debug_tag(DEBUG_TAG_DC_CACHE, 7, _T("Cache for DCI %s [%u] fully populated from cluster data feed"), m_name.cstr(), m_id);
      }
   }

   unlock();
}

/**
 * Process new data collection error
 */
void DCItem::processNewError(DataCollectionError error, Timestamp timestamp)
{
   lock();

   clearInterfaceUtilization();

   m_errorCount++;
   m_lastCollectionError = static_cast<BYTE>(error);

   // Do not check thresholds while threshold processing is suspended
   if ((m_thresholdDisableEndTime != 0) && ((m_thresholdDisableEndTime < 0) || (m_thresholdDisableEndTime >= timestamp.asTime())))
   {
      unlock();
      return;
   }

   bool hasActiveThresholds = false;
   bool thresholdDeactivated = false;
	for(int i = 0; i < getThresholdCount(); i++)
   {
		Threshold *t = m_thresholds->get(i);
		uint32_t thresholdId = t->getId();
      ThresholdCheckResult result = t->checkError(m_errorCount);
      switch(result)
      {
         case ThresholdCheckResult::ACTIVATED:
            {
               shared_ptr<DCObject> sharedThis(shared_from_this());
               EventBuilder(t->getEventCode(), m_ownerId)
                  .dci(m_id)
                  .param(_T("dciName"), m_name)
                  .param(_T("dciDescription"), m_description)
                  .param(_T("thresholdValue"), _T(""))
                  .param(_T("currentValue"), _T(""))
                  .param(_T("dciId"), m_id, EventBuilder::OBJECT_ID_FORMAT)
                  .param(_T("instance"), m_instanceName)
                  .param(_T("isRepeatedEvent"), _T("0"))
                  .param(_T("dciValue"), _T(""))
                  .param(_T("operation"), t->getOperation())
                  .param(_T("function"), t->getFunction())
                  .param(_T("pollCount"), t->getSampleCount())
                  .param(_T("thresholdDefinition"), t->getTextualDefinition())
                  .param(_T("instanceValue"), m_instanceDiscoveryData)
                  .param(_T("instanceName"), m_instanceName)
                  .param(_T("thresholdId"), thresholdId)
                  .post([sharedThis, thresholdId] (Event *e) { static_cast<DCItem&>(*sharedThis).markLastThresholdEvent(thresholdId, e->getSeverity(), e->getMessage()); });

               // Schedule repeat event if interval is configured
               uint32_t repeatInterval = (t->getRepeatInterval() == -1) ? g_thresholdRepeatInterval : static_cast<uint32_t>(t->getRepeatInterval());
               if (repeatInterval > 0)
               {
                  t->incrementActivationSequence();
                  ScheduleThresholdRepeatEvent(m_ownerId, m_id, thresholdId, t->getActivationSequence(), repeatInterval);
               }
            }
            if (!(m_flags & DCF_ALL_THRESHOLDS))
            {
               i = m_thresholds->size();  // Stop processing
            }
            NotifyClientsOnThresholdChange(m_ownerId, m_id, thresholdId, nullptr, result);
            hasActiveThresholds = true;
            break;
         case ThresholdCheckResult::DEACTIVATED:
            {
               shared_ptr<DCObject> sharedThis(shared_from_this());
               EventBuilder(t->getRearmEventCode(), m_ownerId)
                  .dci(m_id)
                  .param(_T("dciName"), m_name)
                  .param(_T("dciDescription"), m_description)
                  .param(_T("dciId"), m_id, EventBuilder::OBJECT_ID_FORMAT)
                  .param(_T("instance"), m_instanceName)
                  .param(_T("thresholdValue"), _T(""))
                  .param(_T("currentValue"), _T(""))
                  .param(_T("dciValue"), _T(""))
                  .param(_T("operation"), t->getOperation())
                  .param(_T("function"), t->getFunction())
                  .param(_T("pollCount"), t->getSampleCount())
                  .param(_T("thresholdDefinition"), t->getTextualDefinition())
                  .param(_T("instanceValue"), m_instanceDiscoveryData)
                  .param(_T("instanceName"), m_instanceName)
                  .param(_T("thresholdId"), thresholdId)
                  .post([sharedThis, thresholdId] (Event *e) { static_cast<DCItem&>(*sharedThis).markLastThresholdEvent(thresholdId, SEVERITY_NORMAL, nullptr); });
            }
            NotifyClientsOnThresholdChange(m_ownerId, m_id, thresholdId, nullptr, result);
            thresholdDeactivated = true;
            break;
         case ThresholdCheckResult::ALREADY_ACTIVE:
            // Note: Repeat events are now handled by dedicated timer, not tied to polling
            if (!(m_flags & DCF_ALL_THRESHOLDS))
            {
               i = m_thresholds->size();  // Threshold condition still true, stop processing
            }
            hasActiveThresholds = true;
            break;
         default:
            break;
      }
   }

   if (thresholdDeactivated && !hasActiveThresholds && (m_allThresholdsRearmEvent != 0))
   {
      EventBuilder(m_allThresholdsRearmEvent, m_ownerId)
         .dci(m_id)
         .param(_T("dciName"), m_name)
         .param(_T("dciDescription"), m_description)
         .param(_T("dciId"), m_id, EventBuilder::OBJECT_ID_FORMAT)
         .param(_T("instance"), m_instanceName)
         .param(_T("dciValue"), _T(""))
         .param(_T("instanceValue"), m_instanceDiscoveryData)
         .param(_T("instanceName"), m_instanceName)
         .post();
   }

   unlock();
}

/**
 * Save information about threshold state before maintenance
 */
void DCItem::saveStateBeforeMaintenance()
{
   lock();
   for(int i = 0; i < getThresholdCount(); i++)
   {
      m_thresholds->get(i)->saveStateBeforeMaintenance();
   }
   unlock();
}

/**
 * Generate events that persist after maintenance
 */
void DCItem::generateEventsAfterMaintenance()
{
   lock();
   int trCount = getThresholdCount() - 1;
   uint32_t ownerId = m_owner.lock()->getId();
   for(int i = trCount; i >= 0; i--)   // go backwards to generate events in correct order
   {
      Threshold *t = m_thresholds->get(i);
      if (t->isReached() != t->wasReachedBeforeMaintenance())
      {
         uint32_t thresholdId = t->getId();
         shared_ptr<DCObject> sharedThis(shared_from_this());
         if (t->isReached())
         {
            EventBuilder builder(t->getEventCode(), ownerId);
            builder
               .dci(m_id)
               .param(_T("dciName"), m_name)
               .param(_T("dciDescription"), m_description)
               .param(_T("thresholdValue"), t->getStringValue())
               .param(_T("currentValue"), t->getLastCheckValue().getString())
               .param(_T("dciId"), m_id, EventBuilder::OBJECT_ID_FORMAT)
               .param(_T("instance"), m_instanceName)
               .param(_T("isRepeatedEvent"), _T("0"))
               .param(_T("dciValue"), (m_cacheLoaded && (m_cacheSize > 0)) ? m_ppValueCache[0]->getString() : _T(""))
               .param(_T("operation"), t->getOperation())
               .param(_T("function"), t->getFunction())
               .param(_T("pollCount"), t->getSampleCount())
               .param(_T("thresholdDefinition"), t->getTextualDefinition())
               .param(_T("instanceValue"), m_instanceDiscoveryData)
               .param(_T("instanceName"), m_instanceName)
               .param(_T("thresholdId"), thresholdId);
            addAnomalyEventParameters(&builder, *t);
            builder.post([sharedThis, thresholdId] (Event *e) { static_cast<DCItem&>(*sharedThis).markLastThresholdEvent(thresholdId, e->getSeverity(), e->getMessage()); });
         }
         else
         {
            EventBuilder(t->getRearmEventCode(), ownerId)
               .dci(m_id)
               .param(_T("dciName"), m_name)
               .param(_T("dciDescription"), m_description)
               .param(_T("dciId"), m_id, EventBuilder::OBJECT_ID_FORMAT)
               .param(_T("instance"), m_instanceName)
               .param(_T("thresholdValue"), t->getStringValue())
               .param(_T("currentValue"), t->getLastCheckValue().getString())
               .param(_T("dciValue"), (m_cacheLoaded && (m_cacheSize > 0)) ? m_ppValueCache[0]->getString() : _T(""))
               .param(_T("operation"), t->getOperation())
               .param(_T("function"), t->getFunction())
               .param(_T("pollCount"), t->getSampleCount())
               .param(_T("thresholdDefinition"), t->getTextualDefinition())
               .param(_T("instanceValue"), m_instanceDiscoveryData)
               .param(_T("instanceName"), m_instanceName)
               .param(_T("thresholdId"), thresholdId)
               .post([sharedThis, thresholdId] (Event *e) { static_cast<DCItem&>(*sharedThis).markLastThresholdEvent(thresholdId, SEVERITY_NORMAL, nullptr); });
         }
      }
   }
   unlock();
}

/**
 * Convert DCI value to given data type
 */
static inline void ConvertValue(ItemValue& value, int destinationDataType, int sourceDataType)
{
   switch(destinationDataType)
   {
      case DCI_DT_INT:
         value.set(value.getInt32());
         break;
      case DCI_DT_INT64:
         // Other data types are good without conversion
         if ((sourceDataType == DCI_DT_STRING) || (sourceDataType == DCI_DT_FLOAT))
            value.set(value.getInt64());
         break;
      case DCI_DT_UINT:
      case DCI_DT_COUNTER32:
         value.set(value.getUInt32());
         break;
      case DCI_DT_UINT64:
      case DCI_DT_COUNTER64:
         value.set(value.getUInt64());
         break;
      case DCI_DT_FLOAT:
         // Other data types are good without conversion
         if (sourceDataType == DCI_DT_STRING)
            value.set(value.getDouble());
         break;
   }
}

/**
 * Transform received value. Assuming that DCI object is locked.
 */
DataCollectionError DCItem::transform(ItemValue &value, int64_t elapsedTime)
{
   // Values of computed DCIs are written by server-side engines in final form, neither delta calculation nor transformation script is applied
   if (m_source == DS_COMPUTED)
      return DCE_SUCCESS;

   if ((m_transformationScript == nullptr) && !m_transformationScriptSource.isNull() && !IsBlankString(m_transformationScriptSource))
      return DCE_COLLECTION_ERROR;  // Transformation script present but cannot be compiled

   bool success = true;
   int deltaDataType = m_dataType;

   switch(m_deltaCalculation)
   {
      case DCM_SIMPLE:
         switch(m_dataType)
         {
            case DCI_DT_INT:
               value = value.getInt32() - m_prevRawValue.getInt32();
               break;
            case DCI_DT_UINT:
               value = value.getUInt32() - m_prevRawValue.getUInt32();
               break;
            case DCI_DT_COUNTER32:
               if (value.getUInt32() >= m_prevRawValue.getUInt32())
               {
                  uint32_t delta = value.getUInt32() - m_prevRawValue.getUInt32();
                  value = delta;
                  m_prevDeltaValue = delta;
               }
               else
               {
                  // discontinuity: counter reset or wrap around
                  uint32_t delta = value.getUInt32() - m_prevRawValue.getUInt32();  // unsigned math
                  if (delta > static_cast<uint32_t>(m_prevDeltaValue))
                  {
                     // Value (probably) too big, return error
                     success = false;
                     m_prevRawValue = value;
                  }
                  else
                  {
                     // Assume counter wrap around, value looks valid
                     value = delta;
                     m_prevDeltaValue = delta;
                  }
               }
               break;
            case DCI_DT_INT64:
               value = value.getInt64() - m_prevRawValue.getInt64();
               break;
            case DCI_DT_UINT64:
               value = value.getUInt64() - m_prevRawValue.getUInt64();
               break;
            case DCI_DT_COUNTER64:
               // assume counter reset if new value is less then previous
               if (value.getUInt64() >= m_prevRawValue.getUInt64())
               {
                  m_prevDeltaValue = value.getUInt64() - m_prevRawValue.getUInt64();
                  value = m_prevDeltaValue;
               }
               else
               {
                  // discontinuity: counter reset or wrap around
                  uint64_t delta = value.getUInt64() - m_prevRawValue.getUInt64();  // unsigned math
                  if (delta > m_prevDeltaValue)
                  {
                     // Value (probably) too big, return error
                     success = false;
                     m_prevRawValue = value;
                  }
                  else
                  {
                     // Assume counter wrap around, value looks valid
                     value = delta;
                     m_prevDeltaValue = delta;
                  }
               }
               break;
            case DCI_DT_FLOAT:
               value = value.getDouble() - m_prevRawValue.getDouble();
               break;
            case DCI_DT_STRING:
               value = static_cast<int32_t>((_tcscmp(value.getString(), m_prevRawValue.getString()) == 0) ? 0 : 1);
               break;
            default:
               // Delta calculation is not supported for other types
               break;
         }
         break;
      case DCM_AVERAGE_PER_MINUTE:
         elapsedTime /= 60;  // Convert to minutes
         /* no break */
      case DCM_AVERAGE_PER_SECOND:
         elapsedTime /= 1000;  // Convert to seconds
         // Check elapsed time to prevent divide-by-zero exception
         if (elapsedTime == 0)
            elapsedTime++;

         deltaDataType = DCI_DT_FLOAT;  // Result will be in float type
         switch(m_dataType)
         {
            case DCI_DT_INT:
               value = static_cast<double>(value.getInt32() - m_prevRawValue.getInt32()) / static_cast<double>(elapsedTime);
               break;
            case DCI_DT_UINT:
               value = static_cast<double>(value.getUInt32() - m_prevRawValue.getUInt32()) / static_cast<double>(elapsedTime);
               break;
            case DCI_DT_COUNTER32:
               if (value.getUInt32() >= m_prevRawValue.getUInt32())
               {
                  uint32_t delta = value.getUInt32() - m_prevRawValue.getUInt32();
                  value = static_cast<double>(delta) / static_cast<double>(elapsedTime);
                  m_prevDeltaValue = delta;
               }
               else
               {
                  // discontinuity: counter reset or wrap around
                  uint32_t delta = value.getUInt32() - m_prevRawValue.getUInt32();  // unsigned math
                  nxlog_debug_tag(DEBUG_TAG_DC_TRANSFORM, 6, L"32-bit counter reset or rollover detected; DCI=\"%s\" [%u]; node=\"%s\" [%u]; new value=%u old value=%u delta=%u prev delta=%u",
                            m_description.cstr(), m_id, getOwnerName(), getOwnerId(), value.getUInt32(), m_prevRawValue.getUInt32(), delta, static_cast<uint32_t>(m_prevDeltaValue));
                  if (delta > static_cast<uint32_t>(m_prevDeltaValue))
                  {
                     // Value (probably) too big, return error
                     success = false;
                     m_prevRawValue = value;
                  }
                  else
                  {
                     // Assume counter wrap around, value looks valid
                     value = static_cast<double>(delta) / static_cast<double>(elapsedTime);
                     m_prevDeltaValue = delta;
                  }
               }
               break;
            case DCI_DT_INT64:
               value = static_cast<double>(value.getInt64() - m_prevRawValue.getInt64()) / static_cast<double>(elapsedTime);
               break;
            case DCI_DT_UINT64:
               value = static_cast<double>(value.getUInt64() - m_prevRawValue.getUInt64()) / static_cast<double>(elapsedTime);
               break;
            case DCI_DT_COUNTER64:
               // assume counter reset if new value is less then previous
               if (value.getUInt64() >= m_prevRawValue.getUInt64())
               {
                  m_prevDeltaValue = value.getUInt64() - m_prevRawValue.getUInt64();
                  value = static_cast<double>(m_prevDeltaValue) / static_cast<double>(elapsedTime);
               }
               else
               {
                  // discontinuity: counter reset or wrap around
                  uint64_t delta = value.getUInt64() - m_prevRawValue.getUInt64();  // unsigned math
                  nxlog_debug_tag(DEBUG_TAG_DC_TRANSFORM, 6, L"64-bit counter reset or rollover detected; DCI=\"%s\" [%u]; node=\"%s\" [%u]; new value=" UINT64_FMT L" old value=" UINT64_FMT L" delta=" UINT64_FMT L" prev delta=" UINT64_FMT,
                            m_description.cstr(), m_id, getOwnerName(), getOwnerId(), value.getUInt64(), m_prevRawValue.getUInt64(), delta, m_prevDeltaValue);
                  if (delta > m_prevDeltaValue)
                  {
                     // Value (probably) too big, return error
                     success = false;
                     m_prevRawValue = value;
                  }
                  else
                  {
                     // Assume counter wrap around, value looks valid
                     value = static_cast<double>(delta) / static_cast<double>(elapsedTime);
                     m_prevDeltaValue = delta;
                  }
               }
               break;
            case DCI_DT_FLOAT:
               value = (value.getDouble() - m_prevRawValue.getDouble()) / static_cast<double>(elapsedTime);
               break;
            case DCI_DT_STRING:
               // I don't see any meaning in _T("average delta per second (minute)") for string
               // values, so result will be 0 if there are no difference between
               // current and previous values, and 1 otherwise
               value = static_cast<int32_t>((_tcscmp(value.getString(), m_prevRawValue.getString()) == 0) ? 0 : 1);
               break;
            default:
               // Delta calculation is not supported for other types
               break;
         }
         break;
      default:    // Default is no transformation
         break;
   }

   if (!success)
      return DCE_COLLECTION_ERROR;

   DataCollectionError error = DCE_SUCCESS;
   if (m_transformationScript != nullptr)
   {
      ScriptVMHandle vm = CreateServerScriptVM(m_transformationScript.get(), m_owner.lock(), createDescriptorInternal());
      if (vm.isValid())
      {
         SetRestrictedSecurityContext(vm);
         NXSL_Value *nxslValue = vm->createValue(value.getString());
         if (nxslValue->isNumeric() && (m_dataType != DCI_DT_STRING))
            nxslValue->convert(getNXSLDataType()); // make sure that input NXSL variable type is the same as DCI type

         // remove lock from DCI for script execution to avoid deadlocks
         unlock();
         success = vm->run(1, &nxslValue);
         lock();
         if (success)
         {
            nxslValue = vm->getResult();
            if (nxslValue->isGuid())
            {
               // Check for special return codes
               error = NXSLExitCodeToDCE(nxslValue->getValueAsGuid());
            }
            if (!nxslValue->isNull() && (error == DCE_SUCCESS))
            {
               switch(getTransformedDataType())
               {
                  case DCI_DT_INT:
                     value.set(nxslValue->getValueAsInt32());
                     break;
                  case DCI_DT_UINT:
                  case DCI_DT_COUNTER32:
                     value.set(nxslValue->getValueAsUInt32());
                     break;
                  case DCI_DT_INT64:
                     value.set(nxslValue->getValueAsInt64());
                     break;
                  case DCI_DT_UINT64:
                  case DCI_DT_COUNTER64:
                     value.set(nxslValue->getValueAsUInt64());
                     break;
                  case DCI_DT_FLOAT:
                     value.set(nxslValue->getValueAsReal());
                     break;
                  case DCI_DT_STRING:
                     value.set(nxslValue->getValueAsCString());
                     break;
                  default:
                     break;
               }
            }
         }
         else if (vm->getErrorCode() == NXSL_ERR_EXECUTION_ABORTED)
         {
            error = DCE_COLLECTION_ERROR;
            nxlog_debug_tag(DEBUG_TAG_DC_TRANSFORM, 6, L"Transformation script for DCI \"%s\" [%d] on node %s [%d] aborted",
                      m_description.cstr(), m_id, getOwnerName(), getOwnerId());
         }
         else
         {
            error = DCE_COLLECTION_ERROR;
            time_t now = time(nullptr);
            if (m_lastScriptErrorReport + ConfigReadInt(L"DataCollection.ScriptErrorReportInterval", 86400) < now)
            {
               ReportScriptError(SCRIPT_CONTEXT_DCI, getOwner().get(), m_id, vm->getErrorText(), L"DCI::%s::%d::TransformationScript", getOwnerName(), m_id);
               nxlog_debug_tag(DEBUG_TAG_DC_TRANSFORM, 6, L"Failed to execute transformation script for object %s [%u] DCI %s [%u] (%s)",
                        getOwnerName(), getOwnerId(), m_name.cstr(), m_id, vm->getErrorText());
               m_lastScriptErrorReport = now;
            }
         }
         vm.destroy();
      }
      else if (vm.failureReason() == ScriptVMFailureReason::SCRIPT_IS_EMPTY)
      {
         if (getTransformedDataType() != m_dataType)
            ConvertValue(value, getTransformedDataType(), m_dataType);
      }
      else
      {
         error = DCE_COLLECTION_ERROR;
         time_t now = time(nullptr);
         if (m_lastScriptErrorReport + ConfigReadInt(L"DataCollection.ScriptErrorReportInterval", 86400) < now)
         {
            ReportScriptError(SCRIPT_CONTEXT_DCI, getOwner().get(), m_id, L"Script load failed", L"DCI::%s::%d::TransformationScript", getOwnerName(), m_id);
            nxlog_debug_tag(DEBUG_TAG_DC_TRANSFORM, 6, L"Failed to load transformation script for object %s [%u] DCI %s [%u]",
                     getOwnerName(), getOwnerId(), m_name.cstr(), m_id);
            m_lastScriptErrorReport = now;
         }
      }
   }
   else if (getTransformedDataType() != deltaDataType)
   {
      ConvertValue(value, getTransformedDataType(), deltaDataType);
   }
   return error;
}

/**
 * Get DCI data type as NXSL data type
 */
int DCItem::getNXSLDataType() const
{
   static int nxslTypes[] = { NXSL_DT_INT32, NXSL_DT_UINT32, NXSL_DT_INT64, NXSL_DT_UINT64, NXSL_DT_STRING, NXSL_DT_REAL, NXSL_DT_NULL, NXSL_DT_UINT32, NXSL_DT_UINT64 };
   return (m_dataType < sizeof(nxslTypes) / sizeof(int)) ? nxslTypes[m_dataType] : NXSL_DT_STRING;
}

/**
 * Set new ID and node/template association
 */
void DCItem::changeBinding(uint32_t newId, shared_ptr<DataCollectionOwner> newOwner, bool doMacroExpansion)
{
	DCObject::changeBinding(newId, newOwner, doMacroExpansion);

   lock();
	if (newId != 0)
	{
		for(int i = 0; i < getThresholdCount(); i++)
         m_thresholds->get(i)->bindToItem(m_id, m_ownerId);
	}

   clearCache();
   updateCacheSizeInternal(true);
   unlock();
}

/**
 * Calculate required cache size depending on thresholds and conditions.
 * Minimum cache size is 1 for data collection targets (so GetLastValue can
 * work) and always 0 for templates and instance discovery source items.
 * Caller must hold the item lock.
 */
uint32_t DCItem::calculateRequiredCacheSize(const NetObj& owner) const
{
   if (!((owner.isDataCollectionTarget() && (owner.getObjectClass() != OBJECT_CLUSTER)) ||
         ((owner.getObjectClass() == OBJECT_CLUSTER) && isAggregateOnCluster())) ||
       (m_instanceDiscoveryMethod != IDM_NONE))
      return 0;

   uint32_t requiredSize = 1;

   for(int i = 0; i < getThresholdCount(); i++)
      if (requiredSize < m_thresholds->get(i)->getRequiredCacheSize())
         requiredSize = m_thresholds->get(i)->getRequiredCacheSize();

   unique_ptr<SharedObjectArray<NetObj>> conditions = g_idxConditionById.getObjects();
   for(int i = 0; i < conditions->size(); i++)
   {
      ConditionObject *c = static_cast<ConditionObject*>(conditions->get(i));
      uint32_t size = c->getCacheSizeForDCI(m_id);
      if (size > requiredSize)
         requiredSize = size;
   }

   return requiredSize;
}

/**
 * Update required cache size depending on thresholds
 */
void DCItem::updateCacheSizeInternal(bool allowLoad)
{
   auto owner = m_owner.lock();

   // Sanity check
   if (owner == nullptr)
   {
      nxlog_debug(3, _T("DCItem::updateCacheSize() called for DCI %d when m_owner == nullptr"), m_id);
      return;
   }

   m_requiredCacheSize = calculateRequiredCacheSize(*owner);

   nxlog_debug_tag(DEBUG_TAG_DC_CACHE, 8, _T("DCItem::updateCacheSizeInternal(dci=\"%s\", node=%s [%d]): requiredSize=%d cacheSize=%d"),
            m_name.cstr(), owner->getName(), owner->getId(), m_requiredCacheSize, m_cacheSize);

   // Update cache if needed
   if (m_requiredCacheSize < m_cacheSize)
   {
      // Destroy unneeded values
      if (m_cacheSize > 0)
		{
         for(uint32_t i = m_requiredCacheSize; i < m_cacheSize; i++)
            delete m_ppValueCache[i];
		}

      m_cacheSize = m_requiredCacheSize;
      if (m_cacheSize > 0)
      {
         m_ppValueCache = MemReallocArray(m_ppValueCache, m_cacheSize);
      }
      else
      {
         MemFree(m_ppValueCache);
         m_ppValueCache = nullptr;
      }
   }
   else if (m_requiredCacheSize > m_cacheSize)
   {
      // Load missing values from database
      // Skip caching for DCIs where estimated time to fill the cache is less then 5 minutes
      // to reduce load on database at server startup
      if (allowLoad &&
          (m_ownerId != 0) &&
          (((m_requiredCacheSize - m_cacheSize) * getEffectivePollingInterval() > 300) ||
           (m_source == DS_PUSH_AGENT) || (m_source == DS_OTLP) || (m_source == DS_COMPUTED) ||
           (m_pollingScheduleType == DC_POLLING_SCHEDULE_ADVANCED)))
      {
         m_cacheLoaded = false;
         g_dciCacheLoaderQueue.put(createDescriptorInternal());
      }
      else
      {
         // will not read data from database, fill cache with empty values
         m_ppValueCache = MemReallocArray(m_ppValueCache, m_requiredCacheSize);
         for(uint32_t i = m_cacheSize; i < m_requiredCacheSize; i++)
            m_ppValueCache[i] = new ItemValue(_T(""), Timestamp::fromMilliseconds(1), false);
         nxlog_debug_tag(DEBUG_TAG_DC_CACHE, 7, _T("Cache load skipped for parameter %s [%u]"), m_name.cstr(), m_id);
         m_cacheSize = m_requiredCacheSize;
         m_cacheLoaded = true;
      }
   }
}

/**
 * Load cache from database
 */
void DCItem::loadCache()
{
   updateCacheSize();
}

/**
 * Reload cache from database
 */
void DCItem::reloadCache(bool forceReload)
{
   lock();
   if (!forceReload && m_cacheLoaded && (m_cacheSize == m_requiredCacheSize))
   {
      unlock();
      return;  // Cache already fully populated
   }
   unlock();

   shared_ptr<DataCollectionOwner> owner = getOwner();
   bool hasV5Table = (owner != nullptr) && (owner->getRuntimeFlags() & ODF_HAS_IDATA_V5_TABLE);

   TCHAR szBuffer[1024];
   switch(g_dbSyntax)
   {
      case DB_SYNTAX_MSSQL:
         if (g_flags & AF_SINGLE_TABLE_PERF_DATA)
         {
            _sntprintf(szBuffer, 1024, _T("SELECT TOP %d idata_value,idata_timestamp FROM idata ")
                              _T("WHERE item_id=%d ORDER BY idata_timestamp DESC"),
                    m_requiredCacheSize, m_id);
         }
         else if (hasV5Table)
         {
            _sntprintf(szBuffer, 1024, _T("SELECT TOP %d idata_value,idata_timestamp FROM ")
                              _T("(SELECT idata_value,idata_timestamp FROM idata_%d WHERE item_id=%d ")
                              _T("UNION ALL SELECT idata_value,%s FROM idata_v5_%d WHERE item_id=%d) d ")
                              _T("ORDER BY idata_timestamp DESC"),
                    m_requiredCacheSize, m_ownerId, m_id, V5TimestampToMs(false), m_ownerId, m_id);
         }
         else
         {
            _sntprintf(szBuffer, 1024, _T("SELECT TOP %d idata_value,idata_timestamp FROM idata_%d ")
                              _T("WHERE item_id=%d ORDER BY idata_timestamp DESC"),
                    m_requiredCacheSize, m_ownerId, m_id);
         }
         break;
      case DB_SYNTAX_ORACLE:
         if (g_flags & AF_SINGLE_TABLE_PERF_DATA)
         {
            _sntprintf(szBuffer, 1024, _T("SELECT * FROM (SELECT idata_value,idata_timestamp FROM idata ")
                              _T("WHERE item_id=%d ORDER BY idata_timestamp DESC) WHERE ROWNUM <= %d"),
                    m_id, m_requiredCacheSize);
         }
         else if (hasV5Table)
         {
            _sntprintf(szBuffer, 1024, _T("SELECT * FROM (SELECT idata_value,idata_timestamp FROM ")
                              _T("(SELECT idata_value,idata_timestamp FROM idata_%d WHERE item_id=%d ")
                              _T("UNION ALL SELECT idata_value,%s FROM idata_v5_%d WHERE item_id=%d) ")
                              _T("ORDER BY idata_timestamp DESC) WHERE ROWNUM <= %d"),
                    m_ownerId, m_id, V5TimestampToMs(false), m_ownerId, m_id, m_requiredCacheSize);
         }
         else
         {
            _sntprintf(szBuffer, 1024, _T("SELECT * FROM (SELECT idata_value,idata_timestamp FROM idata_%d ")
                              _T("WHERE item_id=%d ORDER BY idata_timestamp DESC) WHERE ROWNUM <= %d"),
                    m_ownerId, m_id, m_requiredCacheSize);
         }
         break;
      case DB_SYNTAX_MYSQL:
      case DB_SYNTAX_PGSQL:
      case DB_SYNTAX_SQLITE:
         if (g_flags & AF_SINGLE_TABLE_PERF_DATA)
         {
            _sntprintf(szBuffer, 1024, _T("SELECT idata_value,idata_timestamp FROM idata ")
                              _T("WHERE item_id=%u ORDER BY idata_timestamp DESC LIMIT %u"),
                    m_id, m_requiredCacheSize);
         }
         else if (hasV5Table)
         {
            _sntprintf(szBuffer, 1024, _T("SELECT idata_value,idata_timestamp FROM ")
                              _T("(SELECT idata_value,idata_timestamp FROM idata_%d WHERE item_id=%u ")
                              _T("UNION ALL SELECT idata_value,%s FROM idata_v5_%d WHERE item_id=%u) d ")
                              _T("ORDER BY idata_timestamp DESC LIMIT %u"),
                    m_ownerId, m_id, V5TimestampToMs(false), m_ownerId, m_id, m_requiredCacheSize);
         }
         else
         {
            _sntprintf(szBuffer, 1024, _T("SELECT idata_value,idata_timestamp FROM idata_%d ")
                              _T("WHERE item_id=%u ORDER BY idata_timestamp DESC LIMIT %u"),
                    m_ownerId, m_id, m_requiredCacheSize);
         }
         break;
      case DB_SYNTAX_TSDB:
         if (g_flags & AF_SINGLE_TABLE_PERF_DATA)
         {
            _sntprintf(szBuffer, 1024, _T("SELECT idata_value,timestamptz_to_ms(idata_timestamp) FROM %s ")
                              _T("WHERE item_id=%u AND idata_timestamp >= (SELECT ms_to_timestamptz(cache_timestamp) FROM raw_dci_values WHERE item_id=%u) ORDER BY idata_timestamp DESC LIMIT %u"),
                    getCollectedDataTable().cstr(), m_id, m_id, m_requiredCacheSize);
         }
         else if (hasV5Table)
         {
            _sntprintf(szBuffer, 1024, _T("SELECT idata_value,idata_timestamp FROM ")
                              _T("(SELECT idata_value,idata_timestamp FROM idata_%d WHERE item_id=%u ")
                              _T("UNION ALL SELECT idata_value,%s FROM idata_v5_%d WHERE item_id=%u) d ")
                              _T("ORDER BY idata_timestamp DESC LIMIT %u"),
                    m_ownerId, m_id, V5TimestampToMs(false), m_ownerId, m_id, m_requiredCacheSize);
         }
         else
         {
            _sntprintf(szBuffer, 1024, _T("SELECT idata_value,idata_timestamp FROM idata_%d WHERE item_id=%u ORDER BY idata_timestamp DESC LIMIT %u"),
                    m_ownerId, m_id, m_requiredCacheSize);
         }
         break;
      case DB_SYNTAX_DB2:
         if (g_flags & AF_SINGLE_TABLE_PERF_DATA)
         {
            _sntprintf(szBuffer, 1024, _T("SELECT idata_value,idata_timestamp FROM idata ")
               _T("WHERE item_id=%u ORDER BY idata_timestamp DESC FETCH FIRST %u ROWS ONLY"),
               m_id, m_requiredCacheSize);
         }
         else if (hasV5Table)
         {
            _sntprintf(szBuffer, 1024, _T("SELECT idata_value,idata_timestamp FROM ")
               _T("(SELECT idata_value,idata_timestamp FROM idata_%d WHERE item_id=%u ")
               _T("UNION ALL SELECT idata_value,%s FROM idata_v5_%d WHERE item_id=%u) d ")
               _T("ORDER BY idata_timestamp DESC FETCH FIRST %u ROWS ONLY"),
               m_ownerId, m_id, V5TimestampToMs(false), m_ownerId, m_id, m_requiredCacheSize);
         }
         else
         {
            _sntprintf(szBuffer, 1024, _T("SELECT idata_value,idata_timestamp FROM idata_%d ")
               _T("WHERE item_id=%u ORDER BY idata_timestamp DESC FETCH FIRST %u ROWS ONLY"),
               m_ownerId, m_id, m_requiredCacheSize);
         }
         break;
      default:
         if (g_flags & AF_SINGLE_TABLE_PERF_DATA)
         {
            _sntprintf(szBuffer, 1024, _T("SELECT idata_value,idata_timestamp FROM idata ")
                              _T("WHERE item_id=%u ORDER BY idata_timestamp DESC"), m_id);
         }
         else if (hasV5Table)
         {
            _sntprintf(szBuffer, 1024, _T("SELECT idata_value,idata_timestamp FROM ")
                              _T("(SELECT idata_value,idata_timestamp FROM idata_%d WHERE item_id=%u ")
                              _T("UNION ALL SELECT idata_value,%s FROM idata_v5_%d WHERE item_id=%u) d ")
                              _T("ORDER BY idata_timestamp DESC"),
                    m_ownerId, m_id, V5TimestampToMs(false), m_ownerId, m_id);
         }
         else
         {
            _sntprintf(szBuffer, 1024, _T("SELECT idata_value,idata_timestamp FROM idata_%d ")
                              _T("WHERE item_id=%u ORDER BY idata_timestamp DESC"),
                    m_ownerId, m_id);
         }
         break;
   }

   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
   DB_UNBUFFERED_RESULT hResult = DBSelectUnbuffered(hdb, szBuffer);

   // While reload request was in queue DCI cache may have been already filled
   lock();
   if (forceReload || !m_cacheLoaded || (m_cacheSize != m_requiredCacheSize))
   {
      for(uint32_t i = 0; i < m_cacheSize; i++)
         delete m_ppValueCache[i];

      if (m_cacheSize != m_requiredCacheSize)
      {
         m_ppValueCache = MemReallocArray(m_ppValueCache, m_requiredCacheSize);
      }

      nxlog_debug_tag(DEBUG_TAG_DC_CACHE, 8, _T("DCItem::reloadCache(dci=\"%s\", node=%s [%d]): requiredSize=%d cacheSize=%d"),
               m_name.cstr(), getOwnerName(), m_ownerId, m_requiredCacheSize, m_cacheSize);
      if (hResult != nullptr)
      {
         // Create cache entries
         bool moreData = true;
         uint32_t i;
         for(i = 0; (i < m_requiredCacheSize) && moreData; i++)
         {
            moreData = DBFetch(hResult);
            if (moreData)
            {
               DBGetField(hResult, 0, szBuffer, MAX_DB_STRING);
               m_ppValueCache[i] = new ItemValue(szBuffer, DBGetFieldTimestamp(hResult, 1), false);
            }
            else
            {
               m_ppValueCache[i] = new ItemValue(L"", Timestamp::fromMilliseconds(1), false);   // Empty value
            }
         }

         // Fill up cache with empty values if we don't have enough values in database
         if (i < m_requiredCacheSize)
         {
            nxlog_debug_tag(DEBUG_TAG_DC_CACHE, 8, _T("DCItem::reloadCache(dci=\"%s\", node=%s [%u]): %d values missing in DB"),
                     m_name.cstr(), getOwnerName(), m_ownerId, m_requiredCacheSize - i);
            for(; i < m_requiredCacheSize; i++)
               m_ppValueCache[i] = new ItemValue(L"", Timestamp::fromMilliseconds(1), false);
         }
         DBFreeResult(hResult);
      }
      else
      {
         // Error reading data from database, fill cache with empty values
         for(uint32_t i = 0; i < m_requiredCacheSize; i++)
            m_ppValueCache[i] = new ItemValue(L"", Timestamp::fromMilliseconds(1), false);
      }

      m_cacheSize = m_requiredCacheSize;
      m_cacheLoaded = true;
   }
   else if (hResult != nullptr)
   {
      DBFreeResult(hResult);
   }
   unlock();

   DBConnectionPoolReleaseConnection(hdb);
}

/**
 * Get cache memory usage
 */
uint64_t DCItem::getCacheMemoryUsage() const
{
   lock();
   uint64_t size = m_cacheSize * (sizeof(ItemValue) + sizeof(ItemValue*));
   unlock();
   return size;
}

/**
 * Put last value into NXCP message (single DCI per message)
 */
void DCItem::fillLastValueMessage(NXCPMessage *msg)
{
   lock();
   msg->setField(VID_DCI_SOURCE_TYPE, m_source);
   if (m_cacheSize > 0)
   {
      msg->setField(VID_DCI_DATA_TYPE, static_cast<uint16_t>(getTransformedDataType()));
      msg->setField(VID_VALUE, m_ppValueCache[0]->getString());
      msg->setField(VID_RAW_VALUE, m_prevRawValue.getString());
      msg->setField(VID_TIMESTAMP_MS, m_ppValueCache[0]->getTimeStamp());
   }
   else
   {
      msg->setField(VID_DCI_DATA_TYPE, static_cast<uint16_t>(DCI_DT_NULL));
      msg->setField(VID_VALUE, L"");
      msg->setField(VID_RAW_VALUE, L"");
      msg->setField(VID_TIMESTAMP_MS, static_cast<int64_t>(0));
   }
   msg->setField(VID_DCI_STATUS, static_cast<uint16_t>(matchClusterResource() ? m_status : ITEM_STATUS_DISABLED)); // show resource-bound DCIs as inactive if cluster resource is not on this node
   msg->setField(VID_ERROR_COUNT, m_errorCount);
   msg->setField(VID_LAST_COLLECTION_ERROR, static_cast<uint16_t>(m_lastCollectionError));
   msg->setField(VID_NO_VALUE_OBJECT, !hasValue());
   unlock();
}

/**
 * Put last value into NXCP message
 */
void DCItem::fillLastValueSummaryMessage(NXCPMessage *msg, uint32_t baseId, const TCHAR *column, const TCHAR *instance)
{
	lock();
   uint32_t recordBaseId = baseId;
   msg->setField(baseId++, m_ownerId);
   msg->setField(baseId++, m_id);
   msg->setField(baseId++, m_name);
   msg->setField(baseId++, m_flags);
   msg->setField(baseId++, m_description);
   msg->setField(baseId++, static_cast<uint16_t>(m_source));
   if ((m_cacheSize > 0) && (m_ppValueCache[0]->getTimeStamp().asMilliseconds() > 1))
   {
      msg->setField(baseId++, static_cast<uint16_t>(getTransformedDataType()));
      msg->setField(baseId++, m_ppValueCache[0]->getString());
      msg->setField(baseId++, m_ppValueCache[0]->getTimeStamp());
   }
   else
   {
      msg->setField(baseId++, static_cast<uint16_t>(DCI_DT_NULL));
      msg->setField(baseId++, L"");
      msg->setField(baseId++, static_cast<int64_t>(0));
   }
   msg->setField(baseId++, static_cast<uint16_t>(matchClusterResource() ? m_status : ITEM_STATUS_DISABLED)); // show resource-bound DCIs as inactive if cluster resource is not on this node
	msg->setField(baseId++, static_cast<uint16_t>(getType()));
	msg->setField(baseId++, m_errorCount);
	msg->setField(baseId++, m_templateItemId);
   msg->setField(baseId++, m_unitName);
   msg->setField(baseId++, m_multiplier);
   msg->setField(baseId++, !hasValue());
   msg->setField(baseId++, m_comments);
   msg->setField(baseId++, m_anomalyDetected);
   msg->setField(baseId++, m_userTag);
   msg->setFieldFromTime(baseId++, m_thresholdDisableEndTime);
   msg->setField(baseId++, m_mappingTableId);
   msg->setField(baseId++, static_cast<uint16_t>(m_lastCollectionError));

	if (m_thresholds != nullptr)
	{
      int mostCritical = -1;
      int severity = STATUS_NORMAL;
      for(int i = 0; i < m_thresholds->size(); i++)
      {
         if (m_thresholds->get(i)->isReached())
         {
            if (!(m_flags & DCF_ALL_THRESHOLDS))
            {
               mostCritical = i;
               break;
            }

            int currSeverity = m_thresholds->get(i)->getCurrentSeverity();
            if (currSeverity > severity)
            {
               severity = currSeverity;
               mostCritical = i;
               if (severity == STATUS_CRITICAL)
                  break;
            }
         }
      }
      if (mostCritical != -1)
      {
         msg->setField(baseId++, static_cast<uint16_t>(1));
         m_thresholds->get(mostCritical)->fillMessage(msg, baseId, this);
      }
      else
      {
         msg->setField(baseId++, static_cast<uint16_t>(0));
      }
	}
	else
	{
      msg->setField(baseId++, static_cast<uint16_t>(0));
	}

   // Anomaly detection state is at fixed offsets after threshold information
   if (isAnomalyDetectionEnabled())
   {
      // Value can be out of hard bounds while model is learning
      bool learning = isAnomalyModelLearning();
      msg->setField(recordBaseId + 39, static_cast<uint16_t>(m_anomalyScore.type));
      if (!learning && m_anomalyScore.scored)
      {
         msg->setField(recordBaseId + 40, m_anomalyScore.score);
         msg->setField(recordBaseId + 41, m_anomalyScore.expectedLow);
         msg->setField(recordBaseId + 42, m_anomalyScore.expectedHigh);
      }
      msg->setField(recordBaseId + 43, learning);
      msg->setField(recordBaseId + 44, (m_anomalyModel != nullptr) && (m_anomalyModel->getMode() == AnomalyDetectionMode::RATE));
   }

   // Fields at fixed offsets after anomaly detection state
   msg->setField(recordBaseId + 45, m_templateId);
   msg->setField(recordBaseId + 46, m_relatedObject);
   if (isAnomalyDetectionEnabled())
      msg->setField(recordBaseId + 47, getAnomalyTrainingIssues());

	unlock();
}

/**
 * Put last value into JSON object
 */
json_t *DCItem::lastValueToJSON()
{
   json_t *data = json_object();

   lock();
   json_object_set_new(data, "ownerId", json_integer(m_ownerId));
   json_object_set_new(data, "id", json_integer(m_id));
   json_object_set_new(data, "name", json_string_t(m_name));
   json_object_set_new(data, "flags", json_integer(m_flags));
   json_object_set_new(data, "description", json_string_t(m_description));
   json_object_set_new(data, "origin", json_string_w(CodeToText(m_source, g_dciOriginNames, L"unknown")));

   if ((m_cacheSize > 0) && (m_ppValueCache[0]->getTimeStamp().asMilliseconds() > 1))
   {
      json_object_set_new(data, "dataType", json_string_w(CodeToText(getTransformedDataType(), g_dciDataTypeNames, L"int32")));
      json_object_set_new(data, "value", json_string_t(m_ppValueCache[0]->getString()));
      json_object_set_new(data, "timestamp", m_ppValueCache[0]->getTimeStamp().asJson());
   }
   else
   {
      json_object_set_new(data, "dataType", json_string("null"));
      json_object_set_new(data, "value", json_string(""));
      json_object_set_new(data, "timestamp", json_null());
   }

   // Show resource-bound DCIs as inactive if cluster resource is not on this node
   json_object_set_new(data, "status", json_string_w(CodeToText(matchClusterResource() ? m_status : ITEM_STATUS_DISABLED, g_dciStatusNames, L"active")));
   json_object_set_new(data, "type", json_string("item"));
   json_object_set_new(data, "errorCount", json_integer(m_errorCount));
   json_object_set_new(data, "lastCollectionError", json_string(DataCollectionErrorName(static_cast<DataCollectionError>(m_lastCollectionError))));
   json_object_set_new(data, "templateId", json_integer(m_templateId));
   json_object_set_new(data, "templateItemId", json_integer(m_templateItemId));
   json_object_set_new(data, "relatedObject", json_integer(m_relatedObject));
   json_object_set_new(data, "unitName", json_string_t(m_unitName));
   json_object_set_new(data, "multiplier", json_integer(m_multiplier));
   json_object_set_new(data, "noValue", json_boolean(!hasValue()));
   json_object_set_new(data, "comments", json_string_t(m_comments));
   json_object_set_new(data, "anomalyDetected", json_boolean(m_anomalyDetected));
   if (isAnomalyDetectionEnabled())
      json_object_set_new(data, "anomaly", anomalyScoreToJson());
   json_object_set_new(data, "systemTag", json_string_t(m_systemTag));
   json_object_set_new(data, "userTag", json_string_t(m_userTag));
   json_object_set_new(data, "thresholdDisableEndTime", json_integer(m_thresholdDisableEndTime));
   json_object_set_new(data, "mappingTableId", json_integer(m_mappingTableId));

   if (m_thresholds != nullptr)
   {
      int mostCritical = -1;
      int severity = STATUS_NORMAL;
      for(int i = 0; i < m_thresholds->size(); i++)
      {
         if (m_thresholds->get(i)->isReached())
         {
            if (!(m_flags & DCF_ALL_THRESHOLDS))
            {
               mostCritical = i;
               break;
            }

            int currSeverity = m_thresholds->get(i)->getCurrentSeverity();
            if (currSeverity > severity)
            {
               severity = currSeverity;
               mostCritical = i;
               if (severity == STATUS_CRITICAL)
                  break;
            }
         }
      }

      if (mostCritical != -1)
      {
         json_object_set_new(data, "hasActiveThreshold", json_boolean(true));
         json_object_set_new(data, "threshold", m_thresholds->get(mostCritical)->toJson());
      }
      else
      {
         json_object_set_new(data, "hasActiveThreshold", json_boolean(false));
      }
   }
   else
   {
      json_object_set_new(data, "hasActiveThreshold", json_boolean(false));
   }

   unlock();
   return data;
}

/**
 * Get item's last value for use in NXSL
 */
NXSL_Value *DCItem::getRawValueForNXSL(NXSL_VM *vm)
{
	lock();
   NXSL_Value *value = vm->createValue(m_prevRawValue.getString());
   unlock();
   return value;
}

/**
 * Cast NXSL value to match DCI data type
 */
static inline void CastNXSLValue(NXSL_Value *value, int dciDataType)
{
   switch(dciDataType)
   {
      case DCI_DT_COUNTER64:
      case DCI_DT_UINT64:
         if (value->isNumeric())
            value->convert(NXSL_DT_UINT64);
         break;
      case DCI_DT_INT64:
         if (value->isNumeric())
            value->convert(NXSL_DT_INT64);
         break;
      case DCI_DT_COUNTER32:
      case DCI_DT_UINT:
         if (value->isNumeric())
            value->convert(NXSL_DT_UINT32);
         break;
      case DCI_DT_FLOAT:
         if (value->isNumeric())
            value->convert(NXSL_DT_REAL);
         break;
   }
}

/**
 * Get item's last value for use in NXSL
 */
NXSL_Value *DCItem::getValueForNXSL(NXSL_VM *vm, int function, int sampleCount)
{
   if (!m_cacheLoaded)
      reloadCache(false);

   NXSL_Value *value;

	lock();
   switch(function)
   {
      case F_LAST:
         // cache placeholders will have timestamp 1
         value = (m_cacheLoaded && (m_cacheSize > 0) && (m_ppValueCache[0]->getTimeStamp().asMilliseconds() != 1)) ? vm->createValue(m_ppValueCache[0]->getString()) : vm->createValue();
         CastNXSLValue(value, getTransformedDataType());
         break;
      case F_DIFF:
         if (m_cacheLoaded && (m_cacheSize >= 2))
         {
            ItemValue result;
            CalculateItemValueDiff(&result, getTransformedDataType(), *m_ppValueCache[0], *m_ppValueCache[1]);
            value = vm->createValue(result.getString());
         }
         else
         {
            value = vm->createValue();
         }
         break;
      case F_AVERAGE:
         if (m_cacheLoaded && (m_cacheSize > 0))
         {
            ItemValue result;
            CalculateItemValueAverage(&result, getTransformedDataType(), m_ppValueCache, std::min(m_cacheSize, static_cast<uint32_t>(sampleCount)));
            value = vm->createValue(result.getString());
            CastNXSLValue(value, getTransformedDataType());
         }
         else
         {
            value = vm->createValue();
         }
         break;
      case F_SUM:
         if (m_cacheLoaded && (m_cacheSize > 0))
         {
            ItemValue result;
            CalculateItemValueTotal(&result, getTransformedDataType(), m_ppValueCache, std::min(m_cacheSize, static_cast<uint32_t>(sampleCount)));
            value = vm->createValue(result.getString());
            CastNXSLValue(value, getTransformedDataType());
         }
         else
         {
            value = vm->createValue();
         }
         break;
      case F_MEAN_DEVIATION:
         if (m_cacheLoaded && (m_cacheSize > 0))
         {
            ItemValue result;
            CalculateItemValueMeanDeviation(&result, getTransformedDataType(), m_ppValueCache, std::min(m_cacheSize, static_cast<uint32_t>(sampleCount)));
            value = vm->createValue(result.getString());
         }
         else
         {
            value = vm->createValue();
         }
         break;
      case F_ERROR:
         value = vm->createValue(static_cast<int32_t>((m_errorCount >= static_cast<uint32_t>(sampleCount)) ? 1 : 0));
         break;
      default:
         value = vm->createValue();
         break;
   }
	unlock();
   return value;
}

/**
 * Get last value
 */
String DCItem::getLastValue()
{
   lock();
   String v((m_cacheSize > 0) ? m_ppValueCache[0]->getString() : nullptr);
   unlock();
   return v;
}

/**
 * Get copy of internal last value object. Caller is responsible for destroying returned object.
 */
ItemValue *DCItem::getInternalLastValue()
{
   lock();
   ItemValue *v = (m_cacheSize > 0) ? new ItemValue(*m_ppValueCache[0]) : nullptr;
   unlock();
   return v;
}

/**
 * Get aggregate value. Returned value must be deallocated by caller.
 *
 * @return dynamically allocated value or nullptr on error
 */
TCHAR *DCItem::getAggregateValue(AggregationFunction func, time_t periodStart, time_t periodEnd)
{
	DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
	TCHAR query[1024];
   TCHAR *result = nullptr;
   bool hasV5Table = false;

   static const TCHAR *functions[] = { _T(""), _T("min"), _T("max"), _T("avg"), _T("sum") };

   if (g_flags & AF_SINGLE_TABLE_PERF_DATA)
   {
      switch(g_dbSyntax)
      {
         case DB_SYNTAX_ORACLE:
            _sntprintf(query, 1024,
                  _T("SELECT %s(coalesce(to_number(idata_value),0)) FROM idata WHERE item_id=? AND idata_timestamp BETWEEN ? AND ?"),
                  functions[func]);
            break;
         case DB_SYNTAX_MSSQL:
            _sntprintf(query, 1024,
                  _T("SELECT %s(coalesce(cast(idata_value as float),0)) FROM idata WHERE item_id=? AND (idata_timestamp BETWEEN ? AND ?) AND isnumeric(idata_value)=1"),
                  functions[func]);
            break;
         case DB_SYNTAX_PGSQL:
            _sntprintf(query, 1024,
                  _T("SELECT %s(idata_value::double precision) FROM idata WHERE item_id=? AND idata_timestamp BETWEEN ? AND ? AND idata_value~E'^\\\\d+(\\\\.\\\\d+)*$'"),
                  functions[func]);
            break;
         case DB_SYNTAX_TSDB:
            _sntprintf(query, 1024,
                  _T("SELECT %s(idata_value::double precision) FROM %s WHERE item_id=? AND idata_timestamp BETWEEN ms_to_timestamptz(?) AND ms_to_timestamptz(?) AND idata_value~E'^\\\\d+(\\\\.\\\\d+)*$'"),
                  functions[func], getCollectedDataTable().cstr());
            break;
         case DB_SYNTAX_MYSQL:
            _sntprintf(query, 1024,
                  _T("SELECT %s(coalesce(cast(idata_value as decimal(30,10)),0)) FROM idata WHERE item_id=? AND idata_timestamp BETWEEN ? AND ?"),
                  functions[func]);
            break;
         case DB_SYNTAX_SQLITE:
            _sntprintf(query, 1024,
                  _T("SELECT %s(coalesce(cast(idata_value as double),0)) FROM idata WHERE item_id=? AND idata_timestamp BETWEEN ? AND ?"),
                  functions[func]);
            break;
         default:
            _sntprintf(query, 1024,
                  _T("SELECT %s(coalesce(idata_value,0)) FROM idata WHERE item_id=? AND idata_timestamp BETWEEN ? AND ?"),
                  functions[func]);
      }
   }
   else
   {
      {
         shared_ptr<DataCollectionOwner> owner = getOwner();
         hasV5Table = (owner != nullptr) && (owner->getRuntimeFlags() & ODF_HAS_IDATA_V5_TABLE);
      }
      if (hasV5Table)
      {
         switch(g_dbSyntax)
         {
            case DB_SYNTAX_ORACLE:
               _sntprintf(query, 1024,
                     _T("SELECT %s(coalesce(to_number(idata_value),0)) FROM ")
                     _T("(SELECT idata_value FROM idata_%u WHERE item_id=? AND idata_timestamp BETWEEN ? AND ? ")
                     _T("UNION ALL SELECT idata_value FROM idata_v5_%u WHERE item_id=? AND idata_timestamp BETWEEN ? AND ?) d"),
                     functions[func], m_ownerId, m_ownerId);
               break;
            case DB_SYNTAX_MSSQL:
               _sntprintf(query, 1024,
                     _T("SELECT %s(coalesce(cast(idata_value as float),0)) FROM ")
                     _T("(SELECT idata_value FROM idata_%u WHERE item_id=? AND (idata_timestamp BETWEEN ? AND ?) AND isnumeric(idata_value)=1 ")
                     _T("UNION ALL SELECT idata_value FROM idata_v5_%u WHERE item_id=? AND (idata_timestamp BETWEEN ? AND ?) AND isnumeric(idata_value)=1) d"),
                     functions[func], m_ownerId, m_ownerId);
               break;
            case DB_SYNTAX_PGSQL:
            case DB_SYNTAX_TSDB:
               _sntprintf(query, 1024,
                     _T("SELECT %s(idata_value::double precision) FROM ")
                     _T("(SELECT idata_value FROM idata_%u WHERE item_id=? AND idata_timestamp BETWEEN ? AND ? AND idata_value~E'^\\\\d+(\\\\.\\\\d+)*$' ")
                     _T("UNION ALL SELECT idata_value FROM idata_v5_%u WHERE item_id=? AND idata_timestamp BETWEEN ? AND ? AND idata_value~E'^\\\\d+(\\\\.\\\\d+)*$') d"),
                     functions[func], m_ownerId, m_ownerId);
               break;
            case DB_SYNTAX_MYSQL:
               _sntprintf(query, 1024,
                     _T("SELECT %s(coalesce(cast(idata_value as decimal(30,10)),0)) FROM ")
                     _T("(SELECT idata_value FROM idata_%u WHERE item_id=? AND idata_timestamp BETWEEN ? AND ? ")
                     _T("UNION ALL SELECT idata_value FROM idata_v5_%u WHERE item_id=? AND idata_timestamp BETWEEN ? AND ?) d"),
                     functions[func], m_ownerId, m_ownerId);
               break;
            case DB_SYNTAX_SQLITE:
               _sntprintf(query, 1024,
                     _T("SELECT %s(coalesce(cast(idata_value as double),0)) FROM ")
                     _T("(SELECT idata_value FROM idata_%u WHERE item_id=? AND idata_timestamp BETWEEN ? AND ? ")
                     _T("UNION ALL SELECT idata_value FROM idata_v5_%u WHERE item_id=? AND idata_timestamp BETWEEN ? AND ?) d"),
                     functions[func], m_ownerId, m_ownerId);
               break;
            default:
               _sntprintf(query, 1024,
                     _T("SELECT %s(coalesce(idata_value,0)) FROM ")
                     _T("(SELECT idata_value FROM idata_%u WHERE item_id=? AND idata_timestamp BETWEEN ? AND ? ")
                     _T("UNION ALL SELECT idata_value FROM idata_v5_%u WHERE item_id=? AND idata_timestamp BETWEEN ? AND ?) d"),
                     functions[func], m_ownerId, m_ownerId);
               break;
         }
      }
      else
      {
         switch(g_dbSyntax)
         {
            case DB_SYNTAX_ORACLE:
               _sntprintf(query, 1024,
                     _T("SELECT %s(coalesce(to_number(idata_value),0)) FROM idata_%u WHERE item_id=? AND idata_timestamp BETWEEN ? AND ?"),
                     functions[func], m_ownerId);
               break;
            case DB_SYNTAX_MSSQL:
               _sntprintf(query, 1024,
                     _T("SELECT %s(coalesce(cast(idata_value as float),0)) FROM idata_%u WHERE item_id=? AND (idata_timestamp BETWEEN ? AND ?) AND isnumeric(idata_value)=1"),
                     functions[func], m_ownerId);
               break;
            case DB_SYNTAX_PGSQL:
            case DB_SYNTAX_TSDB:
               _sntprintf(query, 1024,
                     _T("SELECT %s(idata_value::double precision) FROM idata_%u WHERE item_id=? AND idata_timestamp BETWEEN ? AND ? AND idata_value~E'^\\\\d+(\\\\.\\\\d+)*$'"),
                     functions[func], m_ownerId);
               break;
            case DB_SYNTAX_MYSQL:
               _sntprintf(query, 1024,
                     _T("SELECT %s(coalesce(cast(idata_value as decimal(30,10)),0)) FROM idata_%u WHERE item_id=? AND idata_timestamp BETWEEN ? AND ?"),
                     functions[func], m_ownerId);
               break;
            case DB_SYNTAX_SQLITE:
               _sntprintf(query, 1024,
                     _T("SELECT %s(coalesce(cast(idata_value as double),0)) FROM idata_%u WHERE item_id=? AND idata_timestamp BETWEEN ? AND ?"),
                     functions[func], m_ownerId);
               break;
            default:
               _sntprintf(query, 1024,
                     _T("SELECT %s(coalesce(idata_value,0)) FROM idata_%u WHERE item_id=? AND idata_timestamp BETWEEN ? AND ?"),
                     functions[func], m_ownerId);
               break;
         }
      }
   }

	DB_STATEMENT hStmt = DBPrepare(hdb, query);
	if (hStmt != nullptr)
	{
		DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, m_id);
		DBBind(hStmt, 2, DB_SQLTYPE_BIGINT, static_cast<int64_t>(periodStart) * 1000L);
		DBBind(hStmt, 3, DB_SQLTYPE_BIGINT, static_cast<int64_t>(periodEnd) * 1000L);
		if (hasV5Table && !(g_flags & AF_SINGLE_TABLE_PERF_DATA))
		{
		   DBBind(hStmt, 4, DB_SQLTYPE_INTEGER, m_id);
		   DBBind(hStmt, 5, DB_SQLTYPE_BIGINT, static_cast<int64_t>(periodStart));
		   DBBind(hStmt, 6, DB_SQLTYPE_BIGINT, static_cast<int64_t>(periodEnd));
		}
		DB_RESULT hResult = DBSelectPrepared(hStmt);
		if (hResult != nullptr)
		{
			if (DBGetNumRows(hResult) == 1)
			{
				result = DBGetField(hResult, 0, 0, nullptr, 0);
			}
			DBFreeResult(hResult);
		}
		DBFreeStatement(hStmt);
	}

	DBConnectionPoolReleaseConnection(hdb);
   return result;
}

/**
 * Delete all collected data
 */
bool DCItem::deleteAllData()
{
   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();

   lock();
   TCHAR query[256];
   bool success;
   if ((g_flags & AF_SINGLE_TABLE_PERF_DATA) && (g_dbSyntax == DB_SYNTAX_TSDB))
   {
      // Data can be stored in tables of more than one storage class (pending storage class migration, or rows left by
      // migration in older server versions), so tables and continuous aggregates of all storage classes are cleared
      success = true;
      for(int i = 0; success && (i < DC_STORAGE_CLASS_COUNT); i++)
      {
         const wchar_t *cls = getStorageClassName(static_cast<DCObjectStorageClass>(i));
         nx_swprintf(query, 256, L"DELETE FROM idata_sc_%s WHERE item_id=%u", cls, m_id);
         success = DBQuery(hdb, query);
         if (success)
         {
            nx_swprintf(query, 256, L"DELETE FROM idata_1h_sc_%s WHERE item_id=%u", cls, m_id);
            success = DBQuery(hdb, query);
         }
         if (success)
         {
            nx_swprintf(query, 256, L"DELETE FROM idata_1d_sc_%s WHERE item_id=%u", cls, m_id);
            success = DBQuery(hdb, query);
         }
      }
   }
   else
   {
      if (g_flags & AF_SINGLE_TABLE_PERF_DATA)
         _sntprintf(query, 256, _T("DELETE FROM idata WHERE item_id=%u"), m_id);
      else
         _sntprintf(query, 256, _T("DELETE FROM idata_%d WHERE item_id=%u"), m_ownerId, m_id);
      success = DBQuery(hdb, query);
   }
   if (success)
   {
      nx_swprintf(query, 256, L"DELETE FROM dci_sample_attributes WHERE item_id=%u", m_id);
      success = DBQuery(hdb, query);
   }
	clearCache();
	updateCacheSizeInternal(true);
   unlock();

   DBConnectionPoolReleaseConnection(hdb);
	return success;
}

/**
 * Delete single collected data entry
 */
bool DCItem::deleteEntry(Timestamp timestamp)
{
   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
   lock();

   TCHAR query[256];
   bool success;
   if ((g_flags & AF_SINGLE_TABLE_PERF_DATA) && (g_dbSyntax == DB_SYNTAX_TSDB))
   {
      DCObjectStorageClass storageClass = getStorageClass();
      unlock();
      success = DeleteTSDBSample(hdb, m_id, 'I', storageClass, timestamp);
   }
   else
   {
      if (g_flags & AF_SINGLE_TABLE_PERF_DATA)
         _sntprintf(query, 256, _T("DELETE FROM idata WHERE item_id=%d AND idata_timestamp=") INT64_FMT, m_id, timestamp.asMilliseconds());
      else
         _sntprintf(query, 256, _T("DELETE FROM idata_%d WHERE item_id=%d AND idata_timestamp=") INT64_FMT, m_ownerId, m_id, timestamp.asMilliseconds());
      unlock();
      success = DBQuery(hdb, query);
   }
   if (success)
   {
      nx_swprintf(query, 256, L"DELETE FROM dci_sample_attributes WHERE item_id=%u AND sample_timestamp=" INT64_FMT, m_id, timestamp.asMilliseconds());
      success = DBQuery(hdb, query);
   }
   DBConnectionPoolReleaseConnection(hdb);

   if (!success)
      return false;

   lock();
   removeCachedValue(timestamp);
   unlock();

   return success;
}

/**
 * Remove value with given timestamp from cache (DCI should be locked)
 */
void DCItem::removeCachedValue(Timestamp timestamp)
{
   for(uint32_t i = 0; i < m_cacheSize; i++)
   {
      if (m_ppValueCache[i]->getTimeStamp() == timestamp)
      {
         delete m_ppValueCache[i];
         memmove(&m_ppValueCache[i], &m_ppValueCache[i + 1], sizeof(ItemValue *) * (m_cacheSize - (i + 1)));
         m_cacheSize--;
         updateCacheSizeInternal(true);
         break;
      }
   }
}

/**
 * Update from template item
 */
void DCItem::updateFromTemplate(DCObject *src)
{
	DCObject::updateFromTemplate(src);
   if (isTemplateOverride())
      return;  // local changes protected, thresholds must not be touched either

	if (src->getType() != DCO_TYPE_ITEM)
	{
	   nxlog_write_tag(NXLOG_WARNING, DEBUG_TAG_DC_TEMPLATES, _T("INTERNAL ERROR: DCItem::updateFromTemplate(%u, %u): source type is %d"), m_id, src->getId(), src->getType());
		return;
	}

   lock();
	DCItem *item = static_cast<DCItem*>(src);

   m_dataType = item->m_dataType;
   m_transformedDataType = item->m_transformedDataType;
   m_deltaCalculation = item->m_deltaCalculation;
   m_sampleCount = item->m_sampleCount;
   m_sampleSaveInterval = item->m_sampleSaveInterval;
   m_snmpRawValueType = item->m_snmpRawValueType;

	m_multiplier = item->m_multiplier;
	m_unitName = item->m_unitName;
	m_mappingTableId = item->m_mappingTableId;
   m_anomalySettings = item->m_anomalySettings;
   onAnomalyConfigurationChange();

   // Copy thresholds
   // ***************************
   // First, skip matching thresholds
	int count = std::min(getThresholdCount(), item->getThresholdCount());
	int i;
   for(i = 0; i < count; i++)
      if (!m_thresholds->get(i)->equals(*item->m_thresholds->get(i)))
         break;
   count = i;   // First unmatched threshold's position

   // Delete all original thresholds starting from first unmatched
	while(count < getThresholdCount())
		m_thresholds->remove(count);

   // (Re)create thresholds starting from first unmatched
	if ((m_thresholds == nullptr) && (item->getThresholdCount() > 0))
		m_thresholds = new ObjectArray<Threshold>(item->getThresholdCount(), 8, Ownership::True);
	for(i = count; i < item->getThresholdCount(); i++)
   {
      Threshold *t = new Threshold(*item->m_thresholds->get(i), false);
      t->bindToItem(m_id, m_ownerId);
		m_thresholds->add(t);
   }

   // Update data type in thresholds
   for(i = 0; i < getThresholdCount(); i++)
      m_thresholds->get(i)->setDataType(getTransformedDataType());

   updateCacheSizeInternal(true);
   unlock();
}

/**
 * Get list of used events
 */
void DCItem::getEventList(HashSet<uint32_t> *eventList) const
{
   lock();
   if (m_thresholds != nullptr)
   {
      for(int i = 0; i < m_thresholds->size(); i++)
      {
         eventList->put(m_thresholds->get(i)->getEventCode());
         eventList->put(m_thresholds->get(i)->getRearmEventCode());
      }
   }
   unlock();
}

/**
 * Check if given event is used
 */
bool DCItem::isUsingEvent(uint32_t eventCode) const
{
   if (m_thresholds == nullptr)
      return false;
   for (int i = 0; i < m_thresholds->size(); i++)
      if (m_thresholds->get(i)->isUsingEvent(eventCode))
         return true;
   return false;
}

/**
 * Create JSON configuration export record
 */
json_t *DCItem::createExportRecord() const
{
   json_t *root = json_object();

   json_object_set_new(root, "id", json_integer(m_id));
   json_object_set_new(root, "guid", m_guid.toJson());
   json_object_set_new(root, "name", json_string_t(m_name));
   json_object_set_new(root, "description", json_string_t(m_description));
   json_object_set_new(root, "dataType", json_integer(m_dataType));
   json_object_set_new(root, "transformedDataType", json_integer(m_transformedDataType));
   json_object_set_new(root, "samples", json_integer(m_sampleCount));
   json_object_set_new(root, "sampleSaveInterval", json_integer(m_sampleSaveInterval));
   json_object_set_new(root, "origin", json_integer(m_source));
   json_object_set_new(root, "scheduleType", json_integer(m_pollingScheduleType));
   json_object_set_new(root, "interval", json_string_t(m_pollingIntervalSrc));
   json_object_set_new(root, "retentionType", json_integer(m_retentionType));
   json_object_set_new(root, "retention", json_string_t(m_retentionTimeSrc));
   if (m_retentionType == DC_RETENTION_POLICY)
   {
      unique_ptr<RetentionPolicy> policy = FindRetentionPolicyById(m_retentionPolicyId);
      if (policy != nullptr)
         json_object_set_new(root, "retentionPolicy", json_string_t(policy->getName()));
   }
   json_object_set_new(root, "systemTag", json_string_t(m_systemTag));
   json_object_set_new(root, "userTag", json_string_t(m_userTag));
   json_object_set_new(root, "delta", json_integer(m_deltaCalculation));
   json_object_set_new(root, "flags", json_integer(m_flags));
   json_object_set_new(root, "snmpRawValueType", json_integer(m_snmpRawValueType));
   json_object_set_new(root, "snmpPort", json_integer(m_snmpPort));
   json_object_set_new(root, "snmpVersion", json_integer(static_cast<int32_t>(m_snmpVersion)));
   json_object_set_new(root, "snmpContext", json_string_t(m_snmpContext));
   json_object_set_new(root, "snmpAgentName", json_string_t(m_snmpAgentName));
   json_object_set_new(root, "instanceDiscoveryMethod", json_integer(m_instanceDiscoveryMethod));
   json_object_set_new(root, "instanceRetentionTime", json_integer(m_instanceRetentionTime));
   json_object_set_new(root, "comments", json_string_t(m_comments));
   json_object_set_new(root, "isDisabled", json_boolean(m_status == ITEM_STATUS_DISABLED));
   json_object_set_new(root, "unitName", json_string_t(m_unitName));
   json_object_set_new(root, "multiplier", json_integer(m_multiplier));
   json_object_set_new(root, "mappingTableId", json_integer(m_mappingTableId));
   if (m_mappingTableId != 0)
   {
      uuid guid = GetMappingTableGuid(m_mappingTableId);
      if (!guid.isNull())
         json_object_set_new(root, "mappingTable", json_string_t(guid.toString()));
   }
   json_object_set_new(root, "allThresholdsRearmEvent", json_integer(m_allThresholdsRearmEvent));
   if (!m_anomalySettings.isDefault())
      json_object_set_new(root, "anomalySettings", m_anomalySettings.toJson());

   if (!m_transformationScriptSource.isBlank())
   {
      json_object_set_new(root, "transformation", json_string_t(m_transformationScriptSource));
   }

   if ((m_schedules != nullptr) && !m_schedules->isEmpty())
   {
      json_t *schedules = json_array();
      for(int i = 0; i < m_schedules->size(); i++)
      {
         json_array_append_new(schedules, json_string_t(m_schedules->get(i)));
      }
      json_object_set_new(root, "schedules", schedules);
   }

   if (m_thresholds != nullptr)
   {
      json_t *thresholds = json_array();
      for(int i = 0; i < m_thresholds->size(); i++)
      {
         json_array_append_new(thresholds, m_thresholds->get(i)->createExportRecord());
      }
      json_object_set_new(root, "thresholds", thresholds);
   }

   if (!m_perfTabSettings.isEmpty())
   {
      json_object_set_new(root, "perfTabSettings", json_string_t(m_perfTabSettings));
   }

   if (!m_instanceName.isBlank())
   {
      json_object_set_new(root, "instance", json_string_t(m_instanceName));
   }

   if (!m_instanceDiscoveryData.isBlank())
   {
      json_object_set_new(root, "instanceDiscoveryData", json_string_t(m_instanceDiscoveryData));
   }

   if (!m_instanceFilterSource.isBlank())
   {
      json_object_set_new(root, "instanceFilter", json_string_t(m_instanceFilterSource));
   }

   if (m_sourceNode != 0)
   {
      shared_ptr<NetObj> source = FindObjectById(m_sourceNode);
      if (source != nullptr)
      {
         json_t *sourceNode = json_object();
         json_object_set_new(sourceNode, "id", json_integer(source->getId()));
         json_object_set_new(sourceNode, "guid", source->getGuid().toJson());
         json_object_set_new(sourceNode, "name", json_string_w(source->getName()));
         json_object_set_new(sourceNode, "class", json_integer(source->getObjectClass()));
         if (source->getObjectClass() == OBJECT_NODE)
            json_object_set_new(sourceNode, "localManagement", json_boolean(static_cast<Node&>(*source).isLocalManagement()));
         json_object_set_new(root, "sourceNode", sourceNode);
      }
   }

   return root;
}

/**
 * Add threshold to the list
 */
void DCItem::addThreshold(Threshold *pThreshold)
{
	if (m_thresholds == nullptr)
		m_thresholds = new ObjectArray<Threshold>(8, 8, Ownership::True);
	m_thresholds->add(pThreshold);
}

/**
 * Test DCI's transformation script. Script is executed with given security context, which is destroyed by this method.
 */
bool DCItem::testTransformation(DataCollectionTarget *object, const shared_ptr<DCObjectInfo>& dcObjectInfo,
         const TCHAR *script, const TCHAR *value, NXSL_SecurityContext *securityContext, TCHAR *buffer, size_t bufSize)
{
	bool success = false;
	NXSL_CompilationDiagnostic diag;
	NXSL_VM *vm = NXSLCompileAndCreateVM(script, new NXSL_ServerEnv, &diag);
   if (vm != nullptr)
   {
      vm->setSecurityContext(securityContext);
      NXSL_Value *pValue = vm->createValue(value);
      vm->setGlobalVariable("$object", object->createNXSLObject(vm));
      if (object->getObjectClass() == OBJECT_NODE)
      {
         vm->setGlobalVariable("$node", object->createNXSLObject(vm));
      }
      if (dcObjectInfo != nullptr)
      {
         vm->setGlobalVariable(_T("$dci"), vm->createValue(vm->createObject(&g_nxslDciClass, new shared_ptr<DCObjectInfo>(dcObjectInfo))));
      }
      vm->setGlobalVariable("$isCluster", vm->createValue(object->getObjectClass() == OBJECT_CLUSTER));

		if (vm->run(1, &pValue))
      {
         pValue = vm->getResult();
         if (pValue->isNull())
         {
            _tcslcpy(buffer, _T("(null)"), bufSize);
         }
         else if (pValue->isObject())
         {
            _tcslcpy(buffer, _T("(object)"), bufSize);
         }
         else if (pValue->isArray())
         {
            _tcslcpy(buffer, _T("(array)"), bufSize);
         }
         else
         {
            const TCHAR *strval = pValue->getValueAsCString();
            _tcslcpy(buffer, CHECK_NULL(strval), bufSize);
         }
			success = true;
      }
      else
      {
			_tcslcpy(buffer, vm->getErrorText(), bufSize);
      }
   }
   else
   {
      _tcslcpy(buffer, diag.errorText, bufSize);
      delete securityContext;
   }
   delete vm;
	return success;
}

/**
 * Fill NXCP message with thresholds
 */
void DCItem::fillMessageWithThresholds(NXCPMessage *msg)
{
   lock();

   msg->setField(VID_NUM_THRESHOLDS, static_cast<uint32_t>(getThresholdCount()));
   uint32_t fieldId = VID_DCI_THRESHOLD_BASE;
   for(int i = 0; i < getThresholdCount(); i++, fieldId += 20)
      m_thresholds->get(i)->fillMessage(msg, fieldId, this);

   unlock();
}

/**
 * Check if DCI has active threshold
 */
bool DCItem::hasActiveThreshold() const
{
	bool result = false;
	lock();
	int count = getThresholdCount();
	for(int i = 0; i < count; i++)
	{
		if (m_thresholds->get(i)->isReached())
		{
			result = true;
			break;
		}
	}
	unlock();
	return result;
}

/**
 * Get severity of active threshold. If no active threshold exist, returns SEVERITY_NORMAL.
 */
int DCItem::getThresholdSeverity() const
{
   int result = SEVERITY_NORMAL;
	lock();
	for(int i = 0; i < getThresholdCount(); i++)
	{
      Threshold *t = m_thresholds->get(i);
		if (t->isReached())
		{
		   result = MAX(result, t->getCurrentSeverity());
			if(!(m_flags & DCF_ALL_THRESHOLDS) || result == SEVERITY_CRITICAL)
			   break;
		}
	}
	unlock();
	return result;
}

/**
 * Returns true if internal cache is loaded. If data collection object
 * does not have cache should return true
 */
bool DCItem::isCacheLoaded()
{
	return m_cacheLoaded;
}

/**
 * Create DCI from import file
 */
void DCItem::updateFromImport(ConfigEntry *config, bool nxslV5, ImportContext *context)
{
   DCObject::updateFromImport(config, nxslV5, context);

   lock();
   m_dataType = (BYTE)config->getSubEntryValueAsInt(_T("dataType"));
   m_transformedDataType = (BYTE)config->getSubEntryValueAsInt(_T("transformedDataType"), 0, DCI_DT_NULL);
   m_deltaCalculation = (BYTE)config->getSubEntryValueAsInt(_T("delta"));
   m_sampleCount = (BYTE)config->getSubEntryValueAsInt(_T("samples"));
   m_sampleSaveInterval = config->getSubEntryValueAsInt(_T("sampleSaveInterval"), 0, 1);
   m_snmpRawValueType = static_cast<uint16_t>(config->getSubEntryValueAsInt(_T("snmpRawValueType")));
   m_unitName = ImportedUnitName(config->getSubEntryValue(_T("unitName")));
   m_multiplier = config->getSubEntryValueAsInt(_T("multiplier"));
   m_mappingTableId = config->getSubEntryValueAsUInt(_T("mappingTableId"));
   m_allThresholdsRearmEvent = config->getSubEntryValueAsUInt(_T("allThresholdsRearmEvent"));

   // In oldest format same bits were used for schedule and retention type
   if (config->findEntry(L"retentionType") != nullptr)
      normalizeAnomalyDetectionFlags();
   updateAnomalyEffectiveSettings();

   ConfigEntry *thresholdsRoot = config->findEntry(_T("thresholds"));
   if (thresholdsRoot != nullptr)
   {
      unique_ptr<ObjectArray<ConfigEntry>> thresholds = thresholdsRoot->getSubEntries(_T("threshold#*"));
      if (m_thresholds != nullptr)
         m_thresholds->clear();
      else
         m_thresholds = new ObjectArray<Threshold>(thresholds->size(), 8, Ownership::True);
      for(int i = 0; i < thresholds->size(); i++)
      {
         m_thresholds->add(new Threshold(thresholds->get(i), this, nxslV5));
      }
   }
   else
   {
      delete_and_null(m_thresholds);
   }

   updateCacheSizeInternal(true);
   unlock();
}

/**
 * Update DCItem from imported JSON configuration
 */
void DCItem::updateFromImport(json_t *json, ImportContext *context)
{
   DCObject::updateFromImport(json, context);

   lock();
   m_dataType = static_cast<BYTE>(json_object_get_int32(json, "dataType"));
   m_transformedDataType = static_cast<BYTE>(json_object_get_int32(json, "transformedDataType", DCI_DT_NULL));
   m_deltaCalculation = static_cast<BYTE>(json_object_get_int32(json, "delta"));
   m_sampleCount = static_cast<BYTE>(json_object_get_int32(json, "samples"));
   m_sampleSaveInterval = json_object_get_int32(json, "sampleSaveInterval", 1);
   m_snmpRawValueType = static_cast<uint16_t>(json_object_get_int32(json, "snmpRawValueType"));
   m_unitName = ImportedUnitName(json_object_get_string(json, "unitName", _T("")));
   m_multiplier = json_object_get_int32(json, "multiplier");
   m_mappingTableId = ResolveImportedMappingTableId(json, context);
   m_allThresholdsRearmEvent = json_object_get_int32(json, "allThresholdsRearmEvent");
   m_anomalySettings = AnomalySettings(json_object_get(json, "anomalySettings"));
   normalizeAnomalyDetectionFlags();
   updateAnomalyEffectiveSettings();

   json_t *thresholdsArray = json_object_get(json, "thresholds");
   if (json_is_array(thresholdsArray))
   {
      if (m_thresholds != nullptr)
         m_thresholds->clear();
      else
         m_thresholds = new ObjectArray<Threshold>(json_array_size(thresholdsArray), 8, Ownership::True);

      size_t index;
      json_t *thresholdJson;
      json_array_foreach(thresholdsArray, index, thresholdJson)
      {
         if (json_is_object(thresholdJson))
         {
            m_thresholds->add(new Threshold(thresholdJson, this));
         }
      }
   }
   else
   {
      delete_and_null(m_thresholds);
   }

   updateCacheSizeInternal(true);
   unlock();
}


/*
 * Clone DCI
 */
DCObject *DCItem::clone() const
{
   return new DCItem(this, false);
}

/**
 * Serialize object to JSON
 */
json_t *DCItem::toJson()
{
   json_t *root = DCObject::toJson();
   lock();
   json_object_set_new(root, "deltaCalculation", json_string_w(CodeToText(m_deltaCalculation, g_dciDeltaCalculationNames, L"none")));
   json_object_set_new(root, "dataType", json_string_w(CodeToText(m_dataType, g_dciDataTypeNames, L"int32")));
   json_object_set_new(root, "transformedDataType", json_string_w(CodeToText(m_transformedDataType, g_dciDataTypeNames, L"int32")));
   json_object_set_new(root, "sampleCount", json_integer(m_sampleCount));
   json_object_set_new(root, "sampleSaveInterval", json_integer(m_sampleSaveInterval));
   json_object_set_new(root, "thresholds", json_object_array(m_thresholds));
   json_object_set_new(root, "prevRawValue", json_string_t(m_prevRawValue));
   json_object_set_new(root, "prevValueTimeStamp", m_prevValueTimeStamp.asJson());
   json_object_set_new(root, "multiplier", json_integer(m_multiplier));
   json_object_set_new(root, "unitName", json_string_t(m_unitName));
   json_object_set_new(root, "mappingTableId", json_integer(m_mappingTableId));
   json_object_set_new(root, "snmpRawValueType", json_string_w(CodeToText(m_snmpRawValueType, g_dciSnmpRawTypeNames, L"none")));
   json_object_set_new(root, "predictionEngine", json_string_t(m_predictionEngine));
   json_object_set_new(root, "allThresholdsRearmEvent", json_integer(m_allThresholdsRearmEvent));
   json_object_set_new(root, "aiHint", json_string_t(m_aiHint));
   json_object_set_new(root, "anomalyDetection", anomalyDetectionToJson());
   json_object_set_new(root, "aggregationDisabled", json_boolean(m_aggregationDisabled));
   json_object_set_new(root, "hourlyRetention", json_integer(m_hourlyRetention));
   json_object_set_new(root, "dailyRetention", json_integer(m_dailyRetention));
   unlock();
   return root;
}

/**
 * Update item from JSON document (REST API). Applies merge-patch semantics for scalar fields; the
 * "thresholds" array, when present, replaces the whole set (existing thresholds are matched by "id"
 * so their runtime state is preserved). Returns RCC_SUCCESS or an error code.
 */
uint32_t DCItem::updateFromJSON(json_t *json, bool create)
{
   uint32_t rcc = DCObject::updateFromJSON(json, create);
   if (rcc != RCC_SUCCESS)
      return rcc;

   lock();

   if (!UpdateSharedStringFromJson(json, "unitName", &m_unitName) ||
       !UpdateSharedStringFromJson(json, "aiHint", &m_aiHint) ||
       !json_object_update_string(json, "predictionEngine", m_predictionEngine, MAX_NPE_NAME_LEN))
   {
      unlock();
      return RCC_INVALID_ARGUMENT;
   }

   if (!json_object_update_enum(json, "dataType", g_dciDataTypeNames, &m_dataType) ||
       !json_object_update_enum(json, "transformedDataType", g_dciDataTypeNames, &m_transformedDataType) ||
       !json_object_update_enum(json, "deltaCalculation", g_dciDeltaCalculationNames, &m_deltaCalculation) ||
       !json_object_update_enum(json, "snmpRawValueType", g_dciSnmpRawTypeNames, &m_snmpRawValueType) ||
       !json_object_update_integer(json, "sampleCount", &m_sampleCount) ||
       !json_object_update_integer(json, "sampleSaveInterval", &m_sampleSaveInterval) ||
       !json_object_update_integer(json, "multiplier", &m_multiplier) ||
       !json_object_update_integer(json, "mappingTableId", &m_mappingTableId) ||
       !json_object_update_integer(json, "allThresholdsRearmEvent", &m_allThresholdsRearmEvent) ||
       !json_object_update_integer(json, "hourlyRetention", &m_hourlyRetention) ||
       !json_object_update_integer(json, "dailyRetention", &m_dailyRetention) ||
       !json_object_update_boolean(json, "aggregationDisabled", &m_aggregationDisabled))
   {
      unlock();
      return RCC_INVALID_ARGUMENT;
   }

   // Anomaly detection: merge-patch over current settings, "enabled" and "llmTuning" control corresponding flags
   json_t *anomalyDetection = json_object_get(json, "anomalyDetection");
   if (json_is_object(anomalyDetection))
   {
      uint32_t setFlags = 0, mask = 0;
      if (!json_object_update_flag(anomalyDetection, "enabled", DCF_DETECT_ANOMALIES, &setFlags, &mask) ||
          !json_object_update_flag(anomalyDetection, "llmTuning", DCF_ANOMALY_LLM_TUNING, &setFlags, &mask))
      {
         unlock();
         return RCC_INVALID_ARGUMENT;
      }
      if ((mask & DCF_DETECT_ANOMALIES) && !(setFlags & DCF_DETECT_ANOMALIES))
      {
         // LLM tuning cannot be on for disabled anomaly detection, so disabling detection turns it off
         if (setFlags & DCF_ANOMALY_LLM_TUNING)
         {
            unlock();
            return RCC_INVALID_ARGUMENT;
         }
         mask |= DCF_ANOMALY_LLM_TUNING;
      }

      if (!updateAnomalySettings(anomalyDetection))
      {
         unlock();
         return RCC_INVALID_ARGUMENT;
      }
      m_flags = (m_flags & ~mask) | setFlags;
   }
   else if ((anomalyDetection != nullptr) && !json_is_null(anomalyDetection))
   {
      unlock();
      return RCC_INVALID_ARGUMENT;
   }
   onAnomalyConfigurationChange();

   // Thresholds: whole-array replace, matching existing entries by id to preserve runtime state
   json_t *thresholdsArray = json_object_get(json, "thresholds");
   if (json_is_array(thresholdsArray))
   {
      ObjectArray<Threshold> *newList = new ObjectArray<Threshold>(json_array_size(thresholdsArray), 8, Ownership::True);
      size_t i;
      json_t *element;
      json_array_foreach(thresholdsArray, i, element)
      {
         Threshold *threshold = nullptr;
         uint32_t id = static_cast<uint32_t>(json_object_get_int32(element, "id", 0));
         if ((id != 0) && (m_thresholds != nullptr))
         {
            for(int j = 0; j < m_thresholds->size(); j++)
            {
               if (m_thresholds->get(j)->getId() == id)
               {
                  m_thresholds->setOwner(Ownership::False);
                  threshold = m_thresholds->get(j);
                  m_thresholds->remove(j);
                  m_thresholds->setOwner(Ownership::True);
                  break;
               }
            }
         }
         if (threshold != nullptr)
            threshold->updateFromJson(element);
         else
            threshold = new Threshold(element, this);
         newList->add(threshold);
      }

      delete m_thresholds;   // deletes any leftover (removed) thresholds
      if (newList->size() > 0)
      {
         m_thresholds = newList;
      }
      else
      {
         delete newList;
         m_thresholds = nullptr;
      }

      // Update data type in thresholds
      for(int j = 0; j < getThresholdCount(); j++)
         m_thresholds->get(j)->setDataType(getTransformedDataType());
   }
   else if (json_is_null(thresholdsArray))
   {
      delete_and_null(m_thresholds);
   }

   updateCacheSizeInternal(true);
   unlock();
   return RCC_SUCCESS;
}

/**
 * Prepare DCI object for recalculation (should be executed on DCI copy)
 */
void DCItem::prepareForRecalc()
{
   m_prevValueTimeStamp = Timestamp::fromMilliseconds(0);
   m_lastPollTime = Timestamp::fromMilliseconds(0);
   updateCacheSizeInternal(false);
}

/**
 * Recalculate value using this DCI's delta calculation method and transformation script (should be executed on DCI copy).
 * On transformation failure value is left unchanged and error code is returned.
 */
DataCollectionError DCItem::recalculateValue(ItemValue &value)
{
   lock();  // transform() expects locked DCI and releases the lock for the duration of script execution

   if (m_prevValueTimeStamp.isNull())
      m_prevRawValue = value;  // Delta should be zero for first poll
   ItemValue rawValue = value;

   // Cluster can have only aggregated data, and transformation
   // should not be used on aggregation
   auto owner = m_owner.lock();
   if ((owner->getObjectClass() != OBJECT_CLUSTER) || (m_flags & DCF_TRANSFORM_AGGREGATED))
   {
      DataCollectionError rc = transform(value, (value.getTimeStamp() > m_prevValueTimeStamp) ? (value.getTimeStamp() - m_prevValueTimeStamp) : 0);
      if (rc != DCE_SUCCESS)
      {
         unlock();
         return rc;
      }
   }

   if (value.getTimeStamp() > m_prevValueTimeStamp)
   {
      m_prevRawValue = rawValue;
      m_prevValueTimeStamp = value.getTimeStamp();
   }

   if ((m_cacheSize > 0) && (value.getTimeStamp() >= m_prevValueTimeStamp))
   {
      delete m_ppValueCache[m_cacheSize - 1];
      memmove(&m_ppValueCache[1], m_ppValueCache, sizeof(ItemValue *) * (m_cacheSize - 1));
      m_ppValueCache[0] = new ItemValue(value);
   }

   m_lastPollTime = value.getTimeStamp();
   unlock();
   return DCE_SUCCESS;
}

/**
 * Check if this DCI has script thresholds
 */
bool DCItem::hasScriptThresholds() const
{
   if (m_thresholds == nullptr)
      return false;

   for(int i = 0; i < m_thresholds->size(); i++)
   {
      Threshold *t = m_thresholds->get(i);
      if ((t->getFunction() == F_SCRIPT) || t->needValueExpansion()) // Macro expansion can invoke script
         return true;
   }
   return false;
}

/**
 * Get threshold object by it's ID
 */
Threshold *DCItem::getThresholdById(uint32_t id) const
{
   if (m_thresholds == nullptr)
      return nullptr;

   for(int i = 0; i < m_thresholds->size(); i++)
      if (m_thresholds->get(i)->getId() == id)
         return m_thresholds->get(i);

   return nullptr;
}

/**
 * Reload runtime state of thresholds from given query result (see
 * ReloadThresholdStates). Thresholds without a database record keep their state.
 */
void DCItem::reloadThresholdState(DB_RESULT hResult, const std::map<uint32_t, int>& rows)
{
   lock();
   if (m_thresholds != nullptr)
   {
      for(int i = 0; i < m_thresholds->size(); i++)
      {
         Threshold *t = m_thresholds->get(i);
         auto it = rows.find(t->getId());
         if (it != rows.end())
            t->loadRuntimeState(hResult, it->second);
      }
   }
   unlock();
}

/**
 * Create descriptor for this object
 */
shared_ptr<DCObjectInfo> DCItem::createDescriptorInternal() const
{
   shared_ptr<DCObjectInfo> info = DCObject::createDescriptorInternal();

   for(int i = 0; i < getThresholdCount(); i++)
   {
      Threshold *t = m_thresholds->get(i);
      if (t->isReached())
      {
         info->m_hasActiveThreshold = true;
         info->m_thresholdSeverity = std::max(info->m_thresholdSeverity, t->getCurrentSeverity());
         if (!(m_flags & DCF_ALL_THRESHOLDS) || (info->m_thresholdSeverity == SEVERITY_CRITICAL))
            break;
      }
   }

   return info;
}

/**
 * Get all script dependencies for this object
 */
void DCItem::getScriptDependencies(StringSet *dependencies) const
{
   DCObject::getScriptDependencies(dependencies);

   if (m_thresholds != nullptr)
   {
      for(int i = 0; i < m_thresholds->size(); i++)
      {
         m_thresholds->get(i)->getScriptDependencies(dependencies);
      }
   }
}

/**
 * Post threshold repeat event. Called from threshold repeat callback.
 * Returns repeat interval if should reschedule, 0 otherwise.
 */
uint32_t DCItem::postThresholdRepeatEvent(uint32_t thresholdId, uint64_t activationSequence)
{
   lock();

   Threshold *t = getThresholdById(thresholdId);
   if (t == nullptr)
   {
      nxlog_debug_tag(DEBUG_TAG_DC_THRESHOLDS, 7, _T("Threshold %u not found on DCI %u"), thresholdId, m_id);
      unlock();
      return 0;
   }

   if (!t->isReached() || t->getActivationSequence() != activationSequence)
   {
      nxlog_debug_tag(DEBUG_TAG_DC_THRESHOLDS, 7, _T("Threshold %u on DCI %u: state changed (reached=%s, seq=") UINT64_FMT _T(" vs ") UINT64_FMT _T(")"),
         thresholdId, m_id,
         t->isReached() ? _T("yes") : _T("no"),
         t->getActivationSequence(), activationSequence);
      unlock();
      return 0;
   }

   uint32_t repeatInterval = (t->getRepeatInterval() == -1) ? g_thresholdRepeatInterval : t->getRepeatInterval();
   if (repeatInterval == 0)
   {
      unlock();
      return 0;
   }

   if (t->isDisabled() || (m_status == ITEM_STATUS_DISABLED))
   {
      nxlog_debug_tag(DEBUG_TAG_DC_THRESHOLDS, 7, _T("Threshold %u on DCI %u is disabled"), thresholdId, m_id);
      unlock();
      return repeatInterval;
   }

   if ((m_thresholdDisableEndTime < 0) || ((m_thresholdDisableEndTime > 0) && (m_thresholdDisableEndTime >= time(nullptr))))
   {
      nxlog_debug_tag(DEBUG_TAG_DC_THRESHOLDS, 7, _T("Threshold processing is disabled on DCI %u"), m_id);
      unlock();
      return repeatInterval;
   }

   // Gather values for event
   const wchar_t *dciValue = (m_cacheSize > 0) ? m_ppValueCache[0]->getString() : L"";
   String currentValue = t->getLastCheckValue().getString();
   String thresholdValue = t->getStringValue();

   shared_ptr<DCObject> sharedThis = shared_from_this();

   EventBuilder builder(t->getEventCode(), m_ownerId);
   builder
      .dci(m_id)
      .param(_T("dciName"), m_name)
      .param(_T("dciDescription"), m_description)
      .param(_T("thresholdValue"), thresholdValue)
      .param(_T("currentValue"), currentValue)
      .param(_T("dciId"), m_id, EventBuilder::OBJECT_ID_FORMAT)
      .param(_T("instance"), m_instanceName)
      .param(_T("isRepeatedEvent"), _T("1"))
      .param(_T("dciValue"), dciValue)
      .param(_T("operation"), t->getOperation())
      .param(_T("function"), t->getFunction())
      .param(_T("pollCount"), t->getSampleCount())
      .param(_T("thresholdDefinition"), t->getTextualDefinition())
      .param(_T("instanceValue"), m_instanceDiscoveryData)
      .param(_T("instanceName"), m_instanceName)
      .param(_T("thresholdId"), thresholdId);
   addAnomalyEventParameters(&builder, *t);
   builder.post(
         [sharedThis, thresholdId] (Event *e) -> void
         {
            static_cast<DCItem&>(*sharedThis).markLastThresholdEvent(thresholdId, e->getSeverity(), e->getMessage());
         });

   unlock();
   return repeatInterval;
}

/**
 * Schedule repeat events for all reached thresholds
 */
uint32_t DCItem::scheduleThresholdRepeatEvents()
{
   LockGuard lockGuard(m_mutex);
   if (m_thresholds == nullptr)
      return 0;

   uint32_t scheduledCount = 0;
   time_t now = time(nullptr);
   for (int j = 0; j < m_thresholds->size(); j++)
   {
      Threshold *t = m_thresholds->get(j);
      if (!t->isReached())
         continue;

      uint32_t repeatInterval = (t->getRepeatInterval() == -1) ? g_thresholdRepeatInterval : t->getRepeatInterval();
      if (repeatInterval <= 0)
         continue;

      // Calculate delay based on time since last event
      time_t elapsed = now - t->getLastEventTimestamp();
      uint32_t delay = (elapsed >= repeatInterval) ? 1 : static_cast<uint32_t>(repeatInterval - elapsed);

      t->incrementActivationSequence();
      ScheduleThresholdRepeatEvent(m_ownerId, m_id, t->getId(), t->getActivationSequence(), delay);
      scheduledCount++;
   }

   return scheduledCount;
}

/**
 * Clear result of last anomaly check
 */
void DCItem::clearAnomalyScore()
{
   m_anomalyScore.type = AnomalyType::NONE;
   m_anomalyScore.learning = false;
   m_anomalyScore.scored = false;
   m_anomalyScore.score = 0;
   m_anomalyScore.expectedLow = 0;
   m_anomalyScore.expectedHigh = 0;
   m_anomalyScore.driftOnset = 0;
   m_anomalyScoreTimestamp = 0;
}

/**
 * Update settings used for scoring. Sensitivity, direction, and hard bounds suggested by LLM take
 * precedence over configured ones while LLM tuning is enabled. Each hard bound is replaced separately,
 * so configured bound stays in effect if LLM did not suggest one for that side.
 */
void DCItem::updateAnomalyEffectiveSettings()
{
   if ((m_anomalyTuning == nullptr) || !(m_flags & DCF_ANOMALY_LLM_TUNING))
   {
      m_anomalyEffectiveSettings = m_anomalySettings;
      return;
   }

   static const char *tunableSettings[] = { "sensitivity", "direction", "hardBounds" };
   json_t *settings = m_anomalySettings.toJson();
   for(size_t i = 0; i < sizeof(tunableSettings) / sizeof(const char *); i++)
   {
      json_t *value = json_object_get(m_anomalyTuning, tunableSettings[i]);
      if (value == nullptr)
         continue;
      json_t *current = json_object_get(settings, tunableSettings[i]);
      if (json_is_object(current) && json_is_object(value))
         json_object_update(current, value);
      else
         json_object_set(settings, tunableSettings[i], value);
   }
   m_anomalyEffectiveSettings = AnomalySettings(settings);
   json_decref(settings);

   // Suggested bound can contradict configured bound for the other side
   if (!std::isnan(m_anomalyEffectiveSettings.hardMin) && !std::isnan(m_anomalyEffectiveSettings.hardMax) &&
       (m_anomalyEffectiveSettings.hardMin > m_anomalyEffectiveSettings.hardMax))
   {
      m_anomalyEffectiveSettings.hardMin = m_anomalySettings.hardMin;
      m_anomalyEffectiveSettings.hardMax = m_anomalySettings.hardMax;
   }
}

/**
 * Process change of anomaly detection configuration (flags or settings). Model for changed configuration
 * is requested on next collected value, even if training was already requested recently (see
 * requestAnomalyModelTraining). Should be called with DCI locked.
 */
void DCItem::onAnomalyConfigurationChange()
{
   normalizeAnomalyDetectionFlags();
   updateAnomalyEffectiveSettings();
   m_anomalyTrainingRequestTime = 0;
}

/**
 * Enable or disable anomaly detection and LLM tuning of its settings (flags DCF_DETECT_ANOMALIES and
 * DCF_ANOMALY_LLM_TUNING, other flags are not changed)
 */
void DCItem::setAnomalyDetectionFlags(uint32_t flags)
{
   lock();
   m_flags = (m_flags & ~(DCF_DETECT_ANOMALIES | DCF_ANOMALY_LLM_TUNING)) | (flags & (DCF_DETECT_ANOMALIES | DCF_ANOMALY_LLM_TUNING));
   onAnomalyConfigurationChange();
   unlock();
}

/**
 * Update anomaly detection settings from JSON document. Elements present in the document replace current
 * values (null resets element to default), other settings are kept. Returns false, without changing
 * anything, if resulting settings are not valid.
 */
bool DCItem::updateAnomalySettings(json_t *update)
{
   lock();
   json_t *settings = m_anomalySettings.toJson();
   const char *key;
   json_t *value;
   json_object_foreach(update, key, value)
   {
      json_t *current = json_object_get(settings, key);
      if (json_is_object(current) && json_is_object(value))
         json_object_update(current, value);
      else
         json_object_set(settings, key, value);
   }
   bool valid = AnomalySettings::validate(settings);
   if (valid)
   {
      m_anomalySettings = AnomalySettings(settings);
      onAnomalyConfigurationChange();
   }
   json_decref(settings);
   unlock();
   return valid;
}

/**
 * Set trained model and LLM tuning. Drift detector keeps its state unless detection mode has changed.
 */
void DCItem::setAnomalyProfileInternal(const shared_ptr<AnomalyModel>& model, json_t *tuning, time_t timestamp)
{
   if ((m_anomalyModel != nullptr) && (model != nullptr) && (m_anomalyModel->getMode() != model->getMode()))
   {
      m_anomalyState.reset();
      m_anomalyStateModified = true;
   }
   m_anomalyModel = model;
   if (tuning != m_anomalyTuning)
   {
      json_decref(m_anomalyTuning);
      m_anomalyTuning = json_incref(tuning);
   }
   m_anomalyProfileTimestamp = timestamp;
   updateAnomalyEffectiveSettings();
}

/**
 * Set trained model and LLM tuning from profile document as stored in database
 */
void DCItem::setAnomalyProfileFromJson(json_t *profile, time_t timestamp)
{
   shared_ptr<AnomalyModel> model = AnomalyModel::createFromJson(profile);
   json_t *tuning = json_object_get(profile, "tuning");
   setAnomalyProfileInternal(model, json_is_object(tuning) ? tuning : nullptr, (model != nullptr) ? timestamp : 0);
   m_anomalyHistoryInsufficient = json_object_get_boolean(profile, "insufficientHistory", false);
}

/**
 * Set anomaly detection profile - trained model and optional LLM tuning
 *
 * @param insufficientHistory true if model was trained on all history that can be available and it has less days with
 *                            data than minimum number of training days
 */
void DCItem::setAnomalyProfile(const shared_ptr<AnomalyModel>& model, json_t *tuning, bool insufficientHistory)
{
   lock();
   setAnomalyProfileInternal(model, tuning, time(nullptr));
   m_anomalyHistoryInsufficient = insufficientHistory;
   unlock();
}

/**
 * Set LLM tuning, keeping trained model
 */
void DCItem::setAnomalyTuning(json_t *tuning)
{
   lock();
   setAnomalyProfileInternal(m_anomalyModel, tuning, m_anomalyProfileTimestamp);
   unlock();
}

/**
 * Mark LLM tuning request as pending. Returns false if another request is already pending.
 */
bool DCItem::startAnomalyTuningRequest()
{
   lock();
   bool success = !m_anomalyTuningPending;
   m_anomalyTuningPending = true;
   unlock();
   return success;
}

/**
 * Get problems with training of anomaly detection model (ANOMALY_TRAINING_* bits). Should be called with DCI locked.
 */
uint32_t DCItem::getAnomalyTrainingIssues() const
{
   if (!isDataStorageEnabled())
      return ANOMALY_TRAINING_NO_STORAGE;
   if (isStoreChangesOnly())
      return ANOMALY_TRAINING_CHANGES_ONLY;

   uint32_t issues = 0;
   if (m_anomalyTrainingFailed)
      issues |= ANOMALY_TRAINING_READ_ERROR;
   if (m_sampleSaveInterval > 1)
      issues |= ANOMALY_TRAINING_SPARSE_SAMPLES;
   if (getEffectiveRetentionTime() * 86400 < ANOMALY_TRAINING_LAG + ANOMALY_RAW_TRAINING_RANGE)
      issues |= ANOMALY_TRAINING_SHORT_RETENTION;
   if (m_anomalyHistoryInsufficient && (m_anomalyModel != nullptr) && isAnomalyModelLearning())
      issues |= ANOMALY_TRAINING_INSUFFICIENT_HISTORY;   // model is no longer learning if minimum number of training days was lowered after training
   return issues;
}

/**
 * Add names of problems with training of anomaly detection model to JSON object (element is omitted if there are none)
 */
static void AddAnomalyTrainingIssuesToJson(json_t *json, uint32_t issues)
{
   if (issues == 0)
      return;

   static const char *names[] = { "storageDisabled", "dataReadError", "sparseSamples", "shortRetention", "changesOnly", "insufficientHistory" };
   json_t *list = json_array();
   for(size_t i = 0; i < sizeof(names) / sizeof(const char *); i++)
      if (issues & (1 << i))
         json_array_append_new(list, json_string(names[i]));
   json_object_set_new(json, "trainingIssues", list);
}

/**
 * Get copy of settings suggested by LLM (nullptr if there are none)
 */
json_t *DCItem::getAnomalyTuning() const
{
   lock();
   json_t *tuning = (m_anomalyTuning != nullptr) ? json_deep_copy(m_anomalyTuning) : nullptr;
   unlock();
   return tuning;
}

/**
 * Create anomaly profile document for saving in database (nullptr if there is no trained model)
 */
json_t *DCItem::createAnomalyProfileDocument() const
{
   if (m_anomalyModel == nullptr)
      return nullptr;

   json_t *profile = m_anomalyModel->toJson();
   if (m_anomalyTuning != nullptr)
      json_object_set(profile, "tuning", m_anomalyTuning);
   if (m_anomalyHistoryInsufficient)
      json_object_set_new(profile, "insufficientHistory", json_true());
   return profile;
}

/**
 * Save anomaly profile and baseline start time directly to database, without waiting for owning object to be saved
 */
bool DCItem::saveAnomalyProfileToDatabase()
{
   lock();
   json_t *profile = createAnomalyProfileDocument();
   time_t timestamp = m_anomalyProfileTimestamp;
   time_t baselineStart = m_anomalyBaselineStart;
   unlock();

   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
   DB_STATEMENT hStmt = DBPrepare(hdb, L"UPDATE items SET anomaly_profile=?,anomaly_profile_timestamp=?,anomaly_baseline_start=? WHERE item_id=?");
   if (hStmt == nullptr)
   {
      DBConnectionPoolReleaseConnection(hdb);
      json_decref(profile);
      return false;
   }

   DBBind(hStmt, 1, DB_SQLTYPE_TEXT, profile, DB_BIND_DYNAMIC);
   DBBind(hStmt, 2, DB_SQLTYPE_BIGINT, static_cast<int64_t>(timestamp));
   DBBind(hStmt, 3, DB_SQLTYPE_BIGINT, static_cast<int64_t>(baselineStart));
   DBBind(hStmt, 4, DB_SQLTYPE_INTEGER, m_id);
   bool success = DBExecute(hStmt);

   DBFreeStatement(hStmt);
   DBConnectionPoolReleaseConnection(hdb);
   return success;
}

/**
 * Queue update of anomaly detector state in database
 */
void DCItem::saveAnomalyDetectorState()
{
   m_anomalyStateModified = false;

   json_t *state = m_anomalyState.toJson();
   char *text = json_dumps(state, JSON_COMPACT);
   json_decref(state);

   wchar_t query[512];
   nx_swprintf(query, 512, L"UPDATE raw_dci_values SET anomaly_state='%hs' WHERE item_id=%u", text, m_id);
   MemFree(text);
   QueueSQLRequest(query);
}

/**
 * Start new baseline for anomaly detection: data collected before estimated start of current level shift
 * (or before current time if drift is not detected) will not be used for training, and detector
 * state is reset. Baseline start is left unchanged if there is no trained model yet.
 *
 * @return baseline start time
 */
time_t DCItem::startNewAnomalyBaseline()
{
   lock();
   if (m_anomalyModel != nullptr)
   {
      time_t start = 0;
      if ((m_anomalyState.driftUp > m_anomalyEffectiveSettings.driftH) && (m_anomalyState.driftUp >= m_anomalyState.driftDown))
         start = m_anomalyState.driftUpOnset;
      else if (m_anomalyState.driftDown > m_anomalyEffectiveSettings.driftH)
         start = m_anomalyState.driftDownOnset;
      m_anomalyBaselineStart = (start != 0) ? start : time(nullptr);

      m_anomalyModel.reset();
      m_anomalyProfileTimestamp = 0;
      m_anomalyState.reset();
      m_anomalyDetected = false;
      clearAnomalyScore();
      saveAnomalyDetectorState();
   }
   time_t baselineStart = m_anomalyBaselineStart;
   unlock();
   return baselineStart;
}

/**
 * Replace anomaly profile, baseline start time and detector state with those read from database (see ReloadAnomalyProfiles)
 */
void DCItem::reloadAnomalyProfile(json_t *profile, time_t timestamp, time_t baselineStart, json_t *detectorState)
{
   lock();
   setAnomalyProfileFromJson(profile, timestamp);
   m_anomalyBaselineStart = baselineStart;
   m_anomalyState.loadFromJson(detectorState);
   m_anomalyStateModified = false;
   unlock();
}

/**
 * Maximum age of anomaly model, in seconds. Scheduled training updates models every day, so older model
 * means that it was skipped by scheduled training.
 */
#define ANOMALY_MODEL_MAX_AGE                172800

/**
 * Minimum interval between model training requests made by DCI itself for same configuration, in seconds
 */
#define ANOMALY_TRAINING_REQUEST_INTERVAL    3600

/**
 * Request model training if there is no model, model was not updated by scheduled training (detection was
 * enabled or server was down at that time), or model was trained for different detection mode. This way
 * change of configuration takes effect on next collected value, whatever way configuration was changed.
 * Should be called with DCI locked.
 */
void DCItem::requestAnomalyModelTraining()
{
   time_t now = time(nullptr);
   if ((m_anomalyModel != nullptr) && (now - m_anomalyProfileTimestamp < ANOMALY_MODEL_MAX_AGE) &&
       (m_anomalyModel->getRequestedMode() == GetAnomalyTrainingMode(m_anomalySettings, (m_flags & DCF_ANOMALY_LLM_TUNING) ? m_anomalyTuning : nullptr)))
      return;

   if (now - m_anomalyTrainingRequestTime < ANOMALY_TRAINING_REQUEST_INTERVAL)
      return;

   m_anomalyTrainingRequestTime = now;
   TrainAnomalyModelAsync(m_id, m_ownerId);
}

/**
 * Check new value for being an anomaly. Should be called with DCI locked, for values in chronological order.
 */
void DCItem::checkForAnomaly(Timestamp timestamp, const ItemValue& value)
{
   // Model is trained on stored values and needs every collected value, so it cannot be trained if collected
   // values are not stored or only changed values are stored
   bool enabled = isAnomalyDetectionEnabled();
   bool trainable = isDataStorageEnabled() && !isStoreChangesOnly();
   if (!enabled || !trainable)
   {
      // Profile and detector state would be outdated by the time detection is enabled or model can be trained again
      if ((m_anomalyModel != nullptr) || (m_anomalyTuning != nullptr))
      {
         setAnomalyProfileInternal(shared_ptr<AnomalyModel>(), nullptr, 0);

         // Owning object could be saved after configuration change but before profile is dropped here
         wchar_t query[256];
         nx_swprintf(query, 256, L"UPDATE items SET anomaly_profile=NULL,anomaly_profile_timestamp=0 WHERE item_id=%u", m_id);
         QueueSQLRequest(query);
      }
      if (m_anomalyState.lastTimestamp != 0)
      {
         m_anomalyState.reset();
         saveAnomalyDetectorState();
      }
      m_anomalyTrainingRequestTime = 0;   // new model is needed as soon as this is no longer the case
   }
   if (!enabled)
   {
      m_anomalyDetected = false;
      clearAnomalyScore();
      return;
   }

   if (trainable)
      requestAnomalyModelTraining();
   if (m_anomalyModel == nullptr)
   {
      // Hard bounds do not need a model
      clearAnomalyScore();
      m_anomalyScore.learning = true;
      if (m_anomalyEffectiveSettings.isOutOfHardBounds(value.getDouble()))
         m_anomalyScore.type = AnomalyType::RANGE;
      m_anomalyScoreTimestamp = timestamp.asTime();
      m_anomalyDetected = (m_anomalyScore.type != AnomalyType::NONE);
      return;
   }

   time_t bucketStart = m_anomalyState.bucketStart;
   double driftUp = m_anomalyState.driftUp, driftDown = m_anomalyState.driftDown;
   m_anomalyScore = ScoreAnomalySample(*m_anomalyModel, m_anomalyEffectiveSettings, &m_anomalyState, timestamp.asTime(), value.getDouble());
   m_anomalyScoreTimestamp = timestamp.asTime();
   m_anomalyDetected = (m_anomalyScore.type != AnomalyType::NONE);

   // Drift sums are updated when hour changes; most of the time they stay at zero and there is nothing to save
   if ((m_anomalyState.driftUp != driftUp) || (m_anomalyState.driftDown != driftDown))
      m_anomalyStateModified = true;
   if (m_anomalyStateModified && (bucketStart != 0) && (m_anomalyState.bucketStart != bucketStart))
      saveAnomalyDetectorState();

   nxlog_debug_tag(DEBUG_TAG_DC_ANOMALY, m_anomalyDetected ? 6 : 8, L"DCI \"%s\" [%u]: value %f - %hs%hs (score %f, expected range %f .. %f, drift %f / %f)",
      m_name.cstr(), m_id, value.getDouble(), (m_anomalyScore.learning && !m_anomalyDetected) ? "not checked" : AnomalyTypeName(m_anomalyScore.type),
      m_anomalyScore.learning ? " (learning)" : "", m_anomalyScore.score, m_anomalyScore.expectedLow, m_anomalyScore.expectedHigh,
      m_anomalyState.driftUp, m_anomalyState.driftDown);
}

/**
 * Add description of last anomaly check to activation event of anomaly threshold
 */
void DCItem::addAnomalyEventParameters(EventBuilder *builder, const Threshold& threshold) const
{
   if (threshold.getFunction() != F_ANOMALY)
      return;

   builder->paramUtf8String(L"anomalyType", AnomalyTypeName(m_anomalyScore.type));
   builder->param(L"anomalyScore", m_anomalyScore.score);
   if (m_anomalyScore.scored)
   {
      builder->param(L"anomalyExpectedLow", m_anomalyScore.expectedLow);
      builder->param(L"anomalyExpectedHigh", m_anomalyScore.expectedHigh);
   }
   else
   {
      builder->param(L"anomalyExpectedLow", L"");
      builder->param(L"anomalyExpectedHigh", L"");
   }
   builder->param(L"anomalySlot", ((m_anomalyModel != nullptr) && (m_anomalyScoreTimestamp != 0)) ? m_anomalyModel->describeSlot(m_anomalyScoreTimestamp).cstr() : L"");
   builder->paramUtf8String(L"anomalyDirection", AnomalyDirectionName(m_anomalyEffectiveSettings.direction));
   builder->paramUtf8String(L"anomalyMode", (m_anomalyModel != nullptr) ? AnomalyDetectionModeName(m_anomalyModel->getMode()) : "");
}

/**
 * Create JSON document describing result of last anomaly check
 */
json_t *DCItem::anomalyScoreToJson() const
{
   json_t *json = json_object();
   bool learning = isAnomalyModelLearning();
   json_object_set_new(json, "learning", json_boolean(learning));
   AddAnomalyTrainingIssuesToJson(json, getAnomalyTrainingIssues());

   // Value can be out of hard bounds while model is learning
   if (!learning || (m_anomalyScore.type != AnomalyType::NONE))
      json_object_set_new(json, "type", json_string(AnomalyTypeName(m_anomalyScore.type)));
   if (!learning)
   {
      json_object_set_new(json, "mode", json_string(AnomalyDetectionModeName(m_anomalyModel->getMode())));
      if (m_anomalyScore.scored)
      {
         json_object_set_new(json, "score", json_real(m_anomalyScore.score));
         json_object_set_new(json, "expectedLow", json_real(m_anomalyScore.expectedLow));
         json_object_set_new(json, "expectedHigh", json_real(m_anomalyScore.expectedHigh));
         json_object_set_new(json, "slot", json_string_t(m_anomalyModel->describeSlot(m_anomalyScoreTimestamp)));
      }
   }
   return json;
}

/**
 * Create JSON document describing anomaly detection configuration and state of trained model
 */
json_t *DCItem::anomalyDetectionToJson() const
{
   json_t *json = m_anomalySettings.toJson();
   json_object_set_new(json, "enabled", json_boolean((m_flags & DCF_DETECT_ANOMALIES) != 0));
   json_object_set_new(json, "llmTuning", json_boolean((m_flags & DCF_ANOMALY_LLM_TUNING) != 0));
   if (isAnomalyDetectionEnabled())
      AddAnomalyTrainingIssuesToJson(json, getAnomalyTrainingIssues());
   addAnomalyModelStateToJson(json);
   return json;
}

/**
 * Create JSON document describing state of anomaly detection: result of last check (as in last value),
 * baseline start time, settings suggested by LLM, and trained model
 */
json_t *DCItem::anomalyDetectionStateToJson() const
{
   lock();
   json_t *json = anomalyScoreToJson();
   addAnomalyModelStateToJson(json);
   unlock();
   return json;
}

/**
 * Add baseline start time, settings suggested by LLM, and description of trained model to JSON object
 * (each is omitted if not set). Should be called with DCI locked.
 */
void DCItem::addAnomalyModelStateToJson(json_t *json) const
{
   if (m_anomalyBaselineStart != 0)
      json_object_set_new(json, "baselineStart", json_time_string(m_anomalyBaselineStart));
   if (m_anomalyTuning != nullptr)
   {
      json_t *tuning = json_deep_copy(m_anomalyTuning);
      json_object_set_new(tuning, "generatedAt", json_time_string(json_object_get_time(m_anomalyTuning, "generatedAt")));
      json_object_set_new(json, "tuning", tuning);
   }
   if (m_anomalyModel != nullptr)
   {
      json_t *model = json_object();
      json_object_set_new(model, "timestamp", json_time_string(m_anomalyProfileTimestamp));
      json_object_set_new(model, "mode", json_string(AnomalyDetectionModeName(m_anomalyModel->getMode())));
      json_object_set_new(model, "learning", json_boolean(m_anomalyModel->isLearning(m_anomalyEffectiveSettings)));
      json_object_set_new(model, "trainingDays", json_integer(m_anomalyModel->getTrainingDays()));
      json_object_set_new(model, "trainedFrom", json_time_string(m_anomalyModel->getTrainedFrom()));
      json_object_set_new(model, "trainedTo", json_time_string(m_anomalyModel->getTrainedTo()));
      json_object_set_new(model, "individualWeekdays", json_boolean(m_anomalyModel->isUsingWeekdays()));
      json_object_set_new(json, "model", model);
   }
}
