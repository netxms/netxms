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
** File: dctable.cpp
**
**/

#include "nxcore.h"

/**
 * Copy constructor
 */
DCTable::DCTable(const DCTable *src, bool shadowCopy) : DCObject(src, shadowCopy)
{
	m_columns = new ObjectArray<DCTableColumn>(src->m_columns->size(), 8, Ownership::True);
	for(int i = 0; i < src->m_columns->size(); i++)
		m_columns->add(new DCTableColumn(src->m_columns->get(i)));
   m_thresholds = new ObjectArray<DCTableThreshold>(src->m_thresholds->size(), 4, Ownership::True);
	for(int i = 0; i < src->m_thresholds->size(); i++)
		m_thresholds->add(new DCTableThreshold(src->m_thresholds->get(i), shadowCopy));
	if (shadowCopy && (src->m_lastValue != nullptr))
	{
	   m_lastValue = make_shared<Table>(*src->m_lastValue);
	}
}

/**
 * Constructor for creating new DCTable from scratch
 */
DCTable::DCTable(uint32_t id, const TCHAR *name, int source, BYTE scheduleType, const TCHAR *pollingInterval,
      BYTE retentionType, const TCHAR *retentionTime, const shared_ptr<DataCollectionOwner>& owner,
      const TCHAR *description, const TCHAR *systemTag, uint32_t retentionPolicyId)
        : DCObject(id, name, source, scheduleType, pollingInterval, retentionType, retentionTime,
              owner, description, systemTag, retentionPolicyId)
{
	m_columns = new ObjectArray<DCTableColumn>(8, 8, Ownership::True);
   m_thresholds = new ObjectArray<DCTableThreshold>(0, 4, Ownership::True);
}

/**
 * Constructor for creating DCTable from database
 * Assumes that fields in SELECT query are in following order:
 *    item_id,template_id,template_item_id,name,
 *    description,flags,source,snmp_port,polling_interval,retention_time,
 *    status,system_tag,resource_id,proxy_node,perftab_settings,
 *    transformation_script,comments,guid,instd_method,instd_data,
 *    instd_filter,instance,instance_retention_time,grace_period_start,
 *    related_object,polling_schedule_type,retention_type,polling_interval_src,
 *    retention_time_src,snmp_version,state_flags,user_tag,thresholds_disable_end_time,snmp_context,snmp_agent_name,
 *    retention_policy_id
 */
DCTable::DCTable(DB_HANDLE hdb, DB_STATEMENT *preparedStatements, DB_RESULT hResult, int row, const shared_ptr<DataCollectionOwner>& owner, bool useStartupDelay) : DCObject(owner)
{
   m_id = DBGetFieldUInt32(hResult, row, 0);
   m_templateId = DBGetFieldUInt32(hResult, row, 1);
   m_templateItemId = DBGetFieldUInt32(hResult, row, 2);
	m_name = DBGetFieldAsSharedString(hResult, row, 3);
   m_description = DBGetFieldAsSharedString(hResult, row, 4);
   m_flags = DBGetFieldUInt32(hResult, row, 5);
   m_source = (BYTE)DBGetFieldLong(hResult, row, 6);
	m_snmpPort = DBGetFieldUInt16(hResult, row, 7);
   m_pollingInterval = DBGetFieldInt32(hResult, row, 8);
   m_retentionTime = DBGetFieldInt32(hResult, row, 9);
   m_status = (BYTE)DBGetFieldLong(hResult, row, 10);
	m_systemTag = DBGetFieldAsSharedString(hResult, row, 11);
	m_resourceId = DBGetFieldUInt32(hResult, row, 12);
	m_sourceNode = DBGetFieldUInt32(hResult, row, 13);
	m_perfTabSettings = DBGetFieldAsSharedString(hResult, row, 14);
	setTransformationScriptInternal(DBGetFieldAsString(hResult, row, 15));
   m_comments = DBGetFieldAsSharedString(hResult, row, 16);
   m_guid = DBGetFieldGUID(hResult, row, 17);
   m_instanceDiscoveryMethod = DBGetFieldUInt16(hResult, row, 18);
   m_instanceDiscoveryData = DBGetFieldAsSharedString(hResult, row, 19);
   setInstanceFilter(DBGetFieldAsString(hResult, row, 20));
   m_instanceName = DBGetFieldAsSharedString(hResult, row, 21);
   m_instanceRetentionTime = DBGetFieldInt32(hResult, row, 22);
   m_instanceGracePeriodStart = DBGetFieldLong(hResult, row, 23);
   m_relatedObject = DBGetFieldUInt32(hResult, row, 24);
   m_pollingScheduleType = static_cast<BYTE>(DBGetFieldULong(hResult, row, 25));
   m_retentionType = static_cast<BYTE>(DBGetFieldULong(hResult, row, 26));
   m_pollingIntervalSrc = (m_pollingScheduleType == DC_POLLING_SCHEDULE_CUSTOM) ? DBGetFieldAsString(hResult, row, 27) : nullptr;
   m_retentionTimeSrc = (m_retentionType == DC_RETENTION_CUSTOM) ? DBGetFieldAsString(hResult, row, 28) : nullptr;
   m_snmpVersion = static_cast<SNMP_Version>(DBGetFieldInt32(hResult, row, 29));
   m_stateFlags = DBGetFieldUInt32(hResult, row, 30);
   m_userTag = DBGetFieldAsSharedString(hResult, row, 31);
   m_thresholdDisableEndTime = DBGetFieldTime(hResult, row, 32);
   m_snmpContext = DBGetFieldAsSharedString(hResult, row, 33);
   m_snmpAgentName = DBGetFieldAsSharedString(hResult, row, 34);
   m_retentionPolicyId = DBGetFieldUInt32(hResult, row, 35);

   int effectivePollingInterval = getEffectivePollingInterval();
   m_startTime = (useStartupDelay && (effectivePollingInterval >= 10)) ? time(nullptr) + rand() % (effectivePollingInterval / 2) : 0;

	m_columns = new ObjectArray<DCTableColumn>(8, 8, Ownership::True);
	DB_STATEMENT hStmt = PrepareObjectLoadStatement(hdb, preparedStatements, LSI_DCI_TABLE_COLUMNS, _T("SELECT column_name,flags,snmp_oid,display_name FROM dc_table_columns WHERE table_id=? ORDER BY sequence_number"));
	if (hStmt != nullptr)
	{
		DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, m_id);
		DB_RESULT hColumnList = DBSelectPrepared(hStmt);
		if (hColumnList != nullptr)
		{
			int count = DBGetNumRows(hColumnList);
			for(int i = 0; i < count; i++)
				m_columns->add(new DCTableColumn(hColumnList, i));
			DBFreeResult(hColumnList);
		}
	}

   loadAccessList(hdb, preparedStatements);
   loadCustomSchedules(hdb, preparedStatements);

   m_thresholds = new ObjectArray<DCTableThreshold>(0, 4, Ownership::True);
   loadThresholds(hdb);

   updateTimeIntervalsInternal();
}

/**
 * Create DCTable from import file
 */
DCTable::DCTable(ConfigEntry *config, const shared_ptr<DataCollectionOwner>& owner, bool nxslV5, ImportContext *context) : DCObject(config, owner, nxslV5, context)
{
	ConfigEntry *columnsRoot = config->findEntry(_T("columns"));
	if (columnsRoot != nullptr)
	{
      unique_ptr<ObjectArray<ConfigEntry>> columns = columnsRoot->getSubEntries(_T("column#*"));
      m_columns = new ObjectArray<DCTableColumn>(columns->size(), 8, Ownership::True);
      for (int i = 0; i < columns->size(); i++)
      {
         m_columns->add(new DCTableColumn(columns->get(i)));
      }
   }
   else
   {
      m_columns = new ObjectArray<DCTableColumn>(8, 8, Ownership::True);
   }

   ConfigEntry *thresholdsRoot = config->findEntry(_T("thresholds"));
   if (thresholdsRoot != nullptr)
   {
      unique_ptr<ObjectArray<ConfigEntry>> thresholds = thresholdsRoot->getSubEntries(_T("threshold#*"));
      m_thresholds = new ObjectArray<DCTableThreshold>(thresholds->size(), 8, Ownership::True);
      for (int i = 0; i < thresholds->size(); i++)
      {
         m_thresholds->add(new DCTableThreshold(thresholds->get(i)));
      }
   }
   else
   {
      m_thresholds = new ObjectArray<DCTableThreshold>(0, 4, Ownership::True);
   }
}

/**
 * Create DCTable from imported JSON configuration
 */
DCTable::DCTable(json_t *json, const shared_ptr<DataCollectionOwner>& owner, ImportContext *context) : DCObject(json, owner, context)
{
   m_columns = new ObjectArray<DCTableColumn>(0, 8, Ownership::True);
   m_thresholds = new ObjectArray<DCTableThreshold>(0, 8, Ownership::True);

   json_t *columnsArray = json_object_get(json, "columns");
   if (json_is_array(columnsArray))
   {
      size_t index;
      json_t *columnJson;
      json_array_foreach(columnsArray, index, columnJson)
      {
         if (json_is_object(columnJson))
         {
            m_columns->add(new DCTableColumn(columnJson));
         }
      }
   }

   json_t *thresholdsArray = json_object_get(json, "thresholds");
   if (json_is_array(thresholdsArray))
   {
      size_t index;
      json_t *thresholdJson;
      json_array_foreach(thresholdsArray, index, thresholdJson)
      {
         if (json_is_object(thresholdJson))
         {
            m_thresholds->add(new DCTableThreshold(thresholdJson));
         }
      }
   }
}

/**
 * Destructor
 */
DCTable::~DCTable()
{
	delete m_columns;
   delete m_thresholds;
}

/**
 * Delete all collected data
 */
bool DCTable::deleteAllData()
{
   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();

   lock();
   TCHAR query[256];
   bool success;
   if ((g_flags & AF_SINGLE_TABLE_PERF_DATA) && (g_dbSyntax == DB_SYNTAX_TSDB))
   {
      // Data can be stored in tables of more than one storage class (pending storage class migration, or rows left by
      // migration in older server versions), so tables of all storage classes are cleared
      success = true;
      for(int i = 0; success && (i < DC_STORAGE_CLASS_COUNT); i++)
      {
         nx_swprintf(query, 256, L"DELETE FROM tdata_sc_%s WHERE item_id=%u", getStorageClassName(static_cast<DCObjectStorageClass>(i)), m_id);
         success = DBQuery(hdb, query);
      }
   }
   else
   {
      if (g_flags & AF_SINGLE_TABLE_PERF_DATA)
         _sntprintf(query, 256, _T("DELETE FROM tdata WHERE item_id=%u"), m_id);
      else
         _sntprintf(query, 256, _T("DELETE FROM tdata_%u WHERE item_id=%u"), m_ownerId, m_id);
      success = DBQuery(hdb, query);
   }
   unlock();

   DBConnectionPoolReleaseConnection(hdb);
   return success;
}

/**
 * Delete single DCI entry
 */
bool DCTable::deleteEntry(Timestamp timestamp)
{
   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();

   lock();
   bool success;
   if ((g_flags & AF_SINGLE_TABLE_PERF_DATA) && (g_dbSyntax == DB_SYNTAX_TSDB))
   {
      success = DeleteTSDBSample(hdb, m_id, 'T', getStorageClass(), timestamp);
   }
   else
   {
      TCHAR query[256];
      if (g_flags & AF_SINGLE_TABLE_PERF_DATA)
         _sntprintf(query, 256, _T("DELETE FROM tdata WHERE item_id=%u AND tdata_timestamp=") INT64_FMT, m_id, timestamp.asMilliseconds());
      else
         _sntprintf(query, 256, _T("DELETE FROM tdata_%u WHERE item_id=%u AND tdata_timestamp=") INT64_FMT, m_ownerId, m_id, timestamp.asMilliseconds());
      success = DBQuery(hdb, query);
   }
   unlock();

   DBConnectionPoolReleaseConnection(hdb);
   return success;
}

/**
 * Process new collected value. Any returned value other than DCE_SUCCESS or DCE_IGNORE will be converted
 * into data collection error with that error as a reason code.
 * If allowPastDataPoints is false, data points with timestamp older than last stored one
 * will be skipped and DCE_IGNORE returned.
 *
 * @return DCE_SUCCESS on success, DCE_IGNORE if value was skipped, or reason code on failure
 */
DataCollectionError DCTable::processNewValue(Timestamp timestamp, const shared_ptr<Table>& value, bool *updateStatus, bool allowPastDataPoints)
{
   *updateStatus = false;
   lock();

   auto owner = m_owner.lock();

   // Normally m_owner shouldn't be nullptr for polled items, but who knows...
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

   // Transform input value
   // Cluster can have only aggregated data, and transformation
   // should not be used on aggregation
   if ((owner->getObjectClass() != OBJECT_CLUSTER) || (m_flags & DCF_TRANSFORM_AGGREGATED))
   {
      DataCollectionError error = transform(value);
      if (error != DCE_SUCCESS)
      {
         unlock();
         return error;
      }
   }

   m_errorCount = 0;
   m_lastCollectionError = DCE_SUCCESS;
	m_lastValue = value;
	m_lastValue->setTitle(m_description);
   m_lastValue->setSource(m_source);
   m_lastValueTimestamp = timestamp;

	// Copy required fields into local variables
	uint32_t tableId = m_id;
	uint32_t nodeId = owner->getId();
   bool save = (m_retentionType != DC_RETENTION_NONE);

   unlock();

	// Save data to database
	// Object is unlocked, so only local variables can be used
   if (save)
   {
	   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
      if (!DBBegin(hdb))
      {
   	   DBConnectionPoolReleaseConnection(hdb);
         return DCE_SUCCESS;
      }

      bool success = false;

	   DB_STATEMENT hStmt;
	   if (g_flags & AF_SINGLE_TABLE_PERF_DATA)
	   {
	      if (g_dbSyntax == DB_SYNTAX_TSDB)
	      {
	         wchar_t query[256];
	         _sntprintf(query, 256, _T("INSERT INTO tdata_sc_%s (item_id,tdata_timestamp,tdata_value) VALUES (?,ms_to_timestamptz(?),?)"),
	                  getStorageClassName(getStorageClass()));
            hStmt = DBPrepare(hdb, query);
	      }
	      else
	      {
	         hStmt = DBPrepare(hdb, _T("INSERT INTO tdata (item_id,tdata_timestamp,tdata_value) VALUES (?,?,?)"));
	      }
	   }
	   else
	   {
	      wchar_t query[256];
	      _sntprintf(query, 256, _T("INSERT INTO tdata_%u (item_id,tdata_timestamp,tdata_value) VALUES (?,?,?)"), nodeId);
	      hStmt = DBPrepare(hdb, query);
	   }
	   if (hStmt != nullptr)
	   {
		   DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, tableId);
		   DBBind(hStmt, 2, DB_SQLTYPE_BIGINT, timestamp);
		   DBBind(hStmt, 3, DB_SQLTYPE_TEXT, DB_CTYPE_UTF8_STRING, value->toPackedXML(), DB_BIND_DYNAMIC);
	      success = DBExecute(hStmt);
		   DBFreeStatement(hStmt);
	   }

      if (success)
         DBCommit(hdb);
      else
         DBRollback(hdb);

	   DBConnectionPoolReleaseConnection(hdb);
   }

   Timestamp now = Timestamp::now();
   if (((g_offlineDataRelevanceTime <= 0) || (timestamp > (now - g_offlineDataRelevanceTime))) &&
       ((m_thresholdDisableEndTime == 0) || (m_thresholdDisableEndTime > 0 && m_thresholdDisableEndTime < timestamp.asTime())))
   {
      checkThresholds(value.get());

      if ((m_thresholdDisableEndTime > 0) && (m_thresholdDisableEndTime < now.asTime()))
      {
         // Thresholds were disabled, reset disable end time
         m_thresholdDisableEndTime = 0;
         getOwner()->markAsModified(MODIFY_DATA_COLLECTION);
      }
   }

   if (g_flags & AF_PERFDATA_STORAGE_DRIVER_LOADED)
      PerfDataStorageRequest(this, timestamp, value.get());

   return DCE_SUCCESS;
}

/**
 * Transform received value. Expected to be called while object is locked.
 */
DataCollectionError DCTable::transform(const shared_ptr<Table>& value)
{
   // Values of computed DCIs are written by server-side engines in final form, transformation script is not applied
   if (m_source == DS_COMPUTED)
      return DCE_SUCCESS;

   if (m_transformationScript == nullptr)
   {
      // Return error if transformation script is present but cannot be compiled
      return (m_transformationScriptSource.isNull() || IsBlankString(m_transformationScriptSource)) ? DCE_SUCCESS : DCE_COLLECTION_ERROR;
   }

   DataCollectionError error = DCE_COLLECTION_ERROR;
   ScriptVMHandle vm = CreateServerScriptVM(m_transformationScript.get(), m_owner.lock(), createDescriptorInternal());
   if (vm.isValid())
   {
      SetRestrictedSecurityContext(vm);
      NXSL_Value *nxslValue = vm->createValue(vm->createObject(&g_nxslTableClass, new shared_ptr<Table>(value)));

      // remove lock from DCI for script execution to avoid deadlocks
      unlock();
      bool success = vm->run(1, &nxslValue);
      lock();
      if (success)
      {
         error = vm->getResult()->isGuid() ? NXSLExitCodeToDCE(vm->getResult()->getValueAsGuid()) : DCE_SUCCESS;
      }
      else
      {
         if (vm->getErrorCode() == NXSL_ERR_EXECUTION_ABORTED)
         {
            nxlog_debug_tag(DEBUG_TAG_DC_TRANSFORM, 6, _T("Transformation script for DCI \"%s\" [%d] on node %s [%d] aborted"),
                            m_description.cstr(), m_id, getOwnerName(), getOwnerId());
         }
         else
         {
            time_t now = time(nullptr);
            if (m_lastScriptErrorReport + ConfigReadInt(_T("DataCollection.ScriptErrorReportInterval"), 86400) < now)
            {
               ReportScriptError(SCRIPT_CONTEXT_DCI, getOwner().get(), m_id, vm->getErrorText(), _T("DCI::%s::%d::TransformationScript"), getOwnerName(), m_id);
               nxlog_debug_tag(DEBUG_TAG_DC_TRANSFORM, 6, _T("Failed to execute transformation script for object %s [%u] DCI %s [%u] (%s)"),
                        getOwnerName(), m_ownerId, m_name.cstr(), m_id, vm->getErrorText());
               m_lastScriptErrorReport = now;
            }
         }
      }
      vm.destroy();
   }
   else if (vm.failureReason() != ScriptVMFailureReason::SCRIPT_IS_EMPTY)
   {
      time_t now = time(nullptr);
      if (m_lastScriptErrorReport + ConfigReadInt(_T("DataCollection.ScriptErrorReportInterval"), 86400) < now)
      {
         ReportScriptError(SCRIPT_CONTEXT_DCI, getOwner().get(), m_id, _T("Script load error"), _T("DCI::%s::%d::TransformationScript"), getOwnerName(), m_id);
         nxlog_debug_tag(DEBUG_TAG_DC_TRANSFORM, 6, _T("Failed to load transformation script for object %s [%u] DCI %s [%u]"),
                  getOwnerName(), m_ownerId, m_name.cstr(), m_id);
         m_lastScriptErrorReport = now;
      }
   }
   return error;
}

/**
 * Threshold event pending until threshold state is saved
 */
struct TableThresholdEvent
{
   DCTableThreshold *threshold;
   ThresholdCheckResult result;
   int row;          // -1 for missing instance
   String instance;

   TableThresholdEvent(DCTableThreshold *_threshold, ThresholdCheckResult _result, int _row, const TCHAR *_instance) : instance(_instance)
   {
      threshold = _threshold;
      result = _result;
      row = _row;
   }
};

/**
 * Check thresholds. Events are posted after instance state of every changed
 * threshold is saved (state must be durable before an event is observable).
 */
void DCTable::checkThresholds(Table *value)
{
   lock();
   std::vector<TableThresholdEvent> events;
   StringList instanceList;
   for(int row = 0; row < value->getNumRows(); row++)
   {
      TCHAR instance[MAX_RESULT_LENGTH];
      value->buildInstanceString(row, instance, MAX_RESULT_LENGTH);
      instanceList.add(instance);
      for(int i = 0; i < m_thresholds->size(); i++)
      {
         DCTableThreshold *t = m_thresholds->get(i);
         ThresholdCheckResult result = t->check(value, row, instance);
         switch(result)
         {
            case ThresholdCheckResult::ACTIVATED:
               events.emplace_back(t, result, row, instance);
               if (!(m_flags & DCF_ALL_THRESHOLDS))
                  i = m_thresholds->size();  // Stop processing (for current row)
               break;
            case ThresholdCheckResult::DEACTIVATED:
               events.emplace_back(t, result, row, instance);
               break;
            case ThresholdCheckResult::ALREADY_ACTIVE:
               i = m_thresholds->size();  // Threshold condition still true, stop processing
               break;
            default:
               break;
         }
      }
   }

   for(int i = 0; i < m_thresholds->size(); i++)
   {
      DCTableThreshold *t = m_thresholds->get(i);
      StringList missingInstances = t->removeMissingInstances(instanceList);
      for (int i = 0; i < missingInstances.size(); i++)
         events.emplace_back(t, ThresholdCheckResult::DEACTIVATED, -1, missingInstances.get(i));
   }

   // Save each changed threshold once
   for(size_t i = 0; i < events.size(); i++)
   {
      DCTableThreshold *t = events[i].threshold;
      bool saved = false;
      for(size_t j = 0; j < i; j++)
      {
         if (events[j].threshold == t)
         {
            saved = true;
            break;
         }
      }
      if (!saved)
         t->saveInstanceState();
   }

   for(const TableThresholdEvent& e : events)
   {
      if (e.result == ThresholdCheckResult::ACTIVATED)
      {
         EventBuilder(e.threshold->getActivationEvent(), m_ownerId)
            .dci(m_id)
            .param(_T("dciName"), m_name)
            .param(_T("dciDescription"), m_description)
            .param(_T("dciId"), m_id, EventBuilder::OBJECT_ID_FORMAT)
            .param(_T("row"), e.row)
            .param(_T("instance"), e.instance)
            .post();
      }
      else
      {
         EventBuilder(e.threshold->getDeactivationEvent(), m_ownerId)
            .dci(m_id)
            .param(_T("dciName"), m_name)
            .param(_T("dciDescription"), m_description)
            .param(_T("dciId"), m_id, EventBuilder::OBJECT_ID_FORMAT)
            .param(_T("row"), e.row)
            .param(_T("instance"), e.instance)
            .param(_T("instanceMissing"), e.row == -1)
            .post();
      }
      NotifyClientsOnThresholdChange(m_ownerId, m_id, e.threshold->getId(), e.instance, e.result);
   }
   unlock();
}

/**
 * Process new data collection error
 */
void DCTable::processNewError(DataCollectionError error, Timestamp timestamp)
{
	m_errorCount++;
	m_lastCollectionError = static_cast<BYTE>(error);
}

/**
 * Save information about threshold state before maintenance
 */
void DCTable::saveStateBeforeMaintenance()
{
   lock();
   for(int i = 0; i < m_thresholds->size(); i++)
   {
      m_thresholds->get(i)->saveStateBeforeMaintenance();
   }
   unlock();
}

/**
 * Generate events based on saved state before maintenance
 */
void DCTable::generateEventsAfterMaintenance()
{
   lock();
   for(int i = 0; i < m_thresholds->size(); i++)
   {
      m_thresholds->get(i)->generateEventsAfterMaintenance(this);
   }
   unlock();
}

/**
 * Save to database
 */
bool DCTable::saveToDatabase(DB_HANDLE hdb)
{
   static const WCHAR *columns[] = {
      L"node_id", L"template_id", L"template_item_id", L"name", L"description", L"flags", L"source",
      L"snmp_port", L"polling_interval", L"retention_time", L"status", L"system_tag", L"resource_id",
      L"proxy_node", L"perftab_settings", L"transformation_script", L"comments", L"guid",
      L"instd_method", L"instd_data", L"instd_filter", L"instance", L"instance_retention_time",
      L"grace_period_start", L"related_object", L"polling_interval_src", L"retention_time_src",
      L"polling_schedule_type", L"retention_type", L"snmp_version", L"state_flags", L"user_tag",
      L"thresholds_disable_end_time", L"snmp_context", L"snmp_agent_name", L"retention_policy_id", nullptr
   };

	DB_STATEMENT hStmt = DBPrepareMerge(hdb, L"dc_tables", L"item_id", m_id, columns);
	if (hStmt == nullptr)
		return false;

   lock();

	DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, m_ownerId);
	DBBind(hStmt, 2, DB_SQLTYPE_INTEGER, m_templateId);
	DBBind(hStmt, 3, DB_SQLTYPE_INTEGER, m_templateItemId);
	DBBind(hStmt, 4, DB_SQLTYPE_VARCHAR, m_name, DB_BIND_STATIC, MAX_ITEM_NAME - 1);
	DBBind(hStmt, 5, DB_SQLTYPE_VARCHAR, m_description, DB_BIND_STATIC, MAX_DB_STRING - 1);
	DBBind(hStmt, 6, DB_SQLTYPE_INTEGER, m_flags);
	DBBind(hStmt, 7, DB_SQLTYPE_INTEGER, (INT32)m_source);
	DBBind(hStmt, 8, DB_SQLTYPE_INTEGER, (UINT32)m_snmpPort);
	DBBind(hStmt, 9, DB_SQLTYPE_INTEGER, (INT32)m_pollingInterval);
	DBBind(hStmt, 10, DB_SQLTYPE_INTEGER, (INT32)m_retentionTime);
	DBBind(hStmt, 11, DB_SQLTYPE_INTEGER, (INT32)m_status);
	DBBind(hStmt, 12, DB_SQLTYPE_VARCHAR, m_systemTag, DB_BIND_STATIC, MAX_DCI_TAG_LENGTH - 1);
	DBBind(hStmt, 13, DB_SQLTYPE_INTEGER, m_resourceId);
	DBBind(hStmt, 14, DB_SQLTYPE_INTEGER, m_sourceNode);
	DBBind(hStmt, 15, DB_SQLTYPE_TEXT, m_perfTabSettings, DB_BIND_STATIC);
   DBBind(hStmt, 16, DB_SQLTYPE_TEXT, m_transformationScriptSource, DB_BIND_STATIC);
   DBBind(hStmt, 17, DB_SQLTYPE_TEXT, m_comments, DB_BIND_STATIC);
   DBBind(hStmt, 18, DB_SQLTYPE_VARCHAR, m_guid);
   DBBind(hStmt, 19, DB_SQLTYPE_INTEGER, (INT32)m_instanceDiscoveryMethod);
   DBBind(hStmt, 20, DB_SQLTYPE_VARCHAR, m_instanceDiscoveryData, DB_BIND_STATIC, MAX_INSTANCE_LEN - 1);
   DBBind(hStmt, 21, DB_SQLTYPE_TEXT, m_instanceFilterSource, DB_BIND_STATIC);
   DBBind(hStmt, 22, DB_SQLTYPE_VARCHAR, m_instanceName, DB_BIND_STATIC, MAX_INSTANCE_LEN - 1);
   DBBind(hStmt, 23, DB_SQLTYPE_INTEGER, m_instanceRetentionTime);
   DBBind(hStmt, 24, DB_SQLTYPE_INTEGER, (INT32)m_instanceGracePeriodStart);
   DBBind(hStmt, 25, DB_SQLTYPE_INTEGER, m_relatedObject);
   DBBind(hStmt, 26, DB_SQLTYPE_VARCHAR, m_pollingIntervalSrc, DB_BIND_STATIC, MAX_DB_STRING - 1);
   DBBind(hStmt, 27, DB_SQLTYPE_VARCHAR, m_retentionTimeSrc, DB_BIND_STATIC, MAX_DB_STRING - 1);
   TCHAR pt[2], rt[2];
   pt[0] = m_pollingScheduleType + '0';
   pt[1] = 0;
   rt[0] = m_retentionType + '0';
   rt[1] = 0;
   DBBind(hStmt, 28, DB_SQLTYPE_VARCHAR, pt, DB_BIND_STATIC);
   DBBind(hStmt, 29, DB_SQLTYPE_VARCHAR, rt, DB_BIND_STATIC);
   DBBind(hStmt, 30, DB_SQLTYPE_INTEGER, m_snmpVersion);
   DBBind(hStmt, 31, DB_SQLTYPE_INTEGER, m_stateFlags);
   DBBind(hStmt, 32, DB_SQLTYPE_VARCHAR, m_userTag, DB_BIND_STATIC, MAX_DCI_TAG_LENGTH - 1);
   DBBind(hStmt, 33, DB_SQLTYPE_INTEGER, static_cast<uint32_t>(m_thresholdDisableEndTime));
   DBBind(hStmt, 34, DB_SQLTYPE_VARCHAR, m_snmpContext, DB_BIND_STATIC);
   DBBind(hStmt, 35, DB_SQLTYPE_VARCHAR, m_snmpAgentName, DB_BIND_STATIC, MAX_OBJECT_NAME - 1);
   DBBind(hStmt, 36, DB_SQLTYPE_INTEGER, m_retentionPolicyId);
   DBBind(hStmt, 37, DB_SQLTYPE_INTEGER, m_id);

	bool result = DBExecute(hStmt);
	DBFreeStatement(hStmt);

	if (result)
	{
		// Save column configuration
		hStmt = DBPrepare(hdb, L"DELETE FROM dc_table_columns WHERE table_id=?");
		if (hStmt != nullptr)
		{
			DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, m_id);
			result = DBExecute(hStmt);
			DBFreeStatement(hStmt);
		}
		else
		{
			result = false;
		}

		if (result && (m_columns->size() > 0))
		{
			hStmt = DBPrepare(hdb, L"INSERT INTO dc_table_columns (table_id,sequence_number,column_name,snmp_oid,flags,display_name) VALUES (?,?,?,?,?,?)");
			if (hStmt != nullptr)
			{
				DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, m_id);
				for(int i = 0; i < m_columns->size(); i++)
				{
					DCTableColumn *column = m_columns->get(i);
               DBBind(hStmt, 2, DB_SQLTYPE_INTEGER, i + 1);
					DBBind(hStmt, 3, DB_SQLTYPE_VARCHAR, column->getName(), DB_BIND_STATIC);
					const SNMP_ObjectId& oid = column->getSnmpOid();
					DBBind(hStmt, 4, DB_SQLTYPE_VARCHAR, oid.isValid() ? oid.toString().cstr() : nullptr, DB_BIND_TRANSIENT);
					DBBind(hStmt, 5, DB_SQLTYPE_INTEGER, (INT32)column->getFlags());
					DBBind(hStmt, 6, DB_SQLTYPE_VARCHAR, column->getDisplayName(), DB_BIND_STATIC);

					result = DBExecute(hStmt);
					if (!result)
						break;
				}
				DBFreeStatement(hStmt);
			}
			else
			{
				result = false;
			}
		}
	}

   saveThresholds(hdb);

   unlock();
	return result ? DCObject::saveToDatabase(hdb) : false;
}

/**
 * Load thresholds from database
 */
bool DCTable::loadThresholds(DB_HANDLE hdb)
{
   DB_STATEMENT hStmt = DBPrepare(hdb, L"SELECT id,activation_event,deactivation_event,sample_count,deactivation_sample_count FROM dct_thresholds WHERE table_id=? ORDER BY sequence_number");
   if (hStmt == nullptr)
      return false;

   DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, m_id);
   DB_RESULT hResult = DBSelectPrepared(hStmt);
   if (hResult != nullptr)
   {
      int count = DBGetNumRows(hResult);
      for(int i = 0; i < count; i++)
      {
         DCTableThreshold *t = new DCTableThreshold(hdb, hResult, i);
         m_thresholds->add(t);
      }
      DBFreeResult(hResult);
   }
   DBFreeStatement(hStmt);
   return true;
}

/**
 * Save thresholds to database
 */
bool DCTable::saveThresholds(DB_HANDLE hdb)
{
   // Delete conditions and instances of all thresholds stored for this table, including ones removed from configuration
   if (!ExecuteQueryOnObject(hdb, m_id, L"DELETE FROM dct_threshold_conditions WHERE threshold_id IN (SELECT id FROM dct_thresholds WHERE table_id=?)") ||
       !ExecuteQueryOnObject(hdb, m_id, L"DELETE FROM dct_threshold_instances WHERE threshold_id IN (SELECT id FROM dct_thresholds WHERE table_id=?)"))
      return false;

   // Current thresholds may not be stored for this table yet, so also delete their conditions and instances by ID
   DB_STATEMENT hStmt = DBPrepare(hdb, L"DELETE FROM dct_threshold_conditions WHERE threshold_id=?");
   if (hStmt == nullptr)
      return false;

   for(int i = 0; i < m_thresholds->size(); i++)
   {
      DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, m_thresholds->get(i)->getId());
      DBExecute(hStmt);
   }
   DBFreeStatement(hStmt);

   hStmt = DBPrepare(hdb, L"DELETE FROM dct_threshold_instances WHERE threshold_id=?");
   if (hStmt == nullptr)
      return false;

   for(int i = 0; i < m_thresholds->size(); i++)
   {
      DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, m_thresholds->get(i)->getId());
      DBExecute(hStmt);
   }
   DBFreeStatement(hStmt);

   hStmt = DBPrepare(hdb, L"DELETE FROM dct_thresholds WHERE table_id=?");
   if (hStmt == nullptr)
      return false;
   DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, m_id);
   DBExecute(hStmt);
   DBFreeStatement(hStmt);

   for(int i = 0; i < m_thresholds->size(); i++)
      m_thresholds->get(i)->saveToDatabase(hdb, m_id, i);
   return true;
}

/**
 * Delete table object and collected data from database
 */
void DCTable::deleteFromDatabase()
{
	DCObject::deleteFromDatabase();

   TCHAR szQuery[256];
   _sntprintf(szQuery, sizeof(szQuery) / sizeof(TCHAR), _T("DELETE FROM dc_tables WHERE item_id=%d"), (int)m_id);
   QueueSQLRequest(szQuery);
   _sntprintf(szQuery, sizeof(szQuery) / sizeof(TCHAR), _T("DELETE FROM dc_table_columns WHERE table_id=%d"), (int)m_id);
   QueueSQLRequest(szQuery);

   _sntprintf(szQuery, sizeof(szQuery) / sizeof(TCHAR), _T("DELETE FROM dct_threshold_conditions WHERE threshold_id IN (SELECT id FROM dct_thresholds WHERE table_id=%d)"), (int)m_id);
   QueueSQLRequest(szQuery);
   _sntprintf(szQuery, sizeof(szQuery) / sizeof(TCHAR), _T("DELETE FROM dct_threshold_instances WHERE threshold_id IN (SELECT id FROM dct_thresholds WHERE table_id=%d)"), (int)m_id);
   QueueSQLRequest(szQuery);
   _sntprintf(szQuery, sizeof(szQuery) / sizeof(TCHAR), _T("DELETE FROM dct_thresholds WHERE table_id=%d"), (int)m_id);
   QueueSQLRequest(szQuery);

   auto owner = m_owner.lock();
   if (owner->isDataCollectionTarget() && g_dbSyntax != DB_SYNTAX_TSDB)
      static_cast<DataCollectionTarget*>(owner.get())->scheduleTableDataCleanup(m_id);
}

/**
 * Create NXCP message with item data
 */
void DCTable::createMessage(NXCPMessage *msg)
{
	DCObject::createMessage(msg);

   lock();
   msg->setField(VID_NUM_COLUMNS, (UINT32)m_columns->size());
	uint32_t fieldId = VID_DCI_COLUMN_BASE;
	for(int i = 0; i < m_columns->size(); i++)
	{
		m_columns->get(i)->fillMessage(msg, fieldId);
		fieldId += 10;
	}

	msg->setField(VID_NUM_THRESHOLDS, (UINT32)m_thresholds->size());
   fieldId = VID_DCI_THRESHOLD_BASE;
   for(int i = 0; i < m_thresholds->size(); i++)
   {
      fieldId = m_thresholds->get(i)->fillMessage(msg, fieldId);
   }

   unlock();
}

/**
 * Update data collection object from NXCP message
 */
void DCTable::updateFromMessage(const NXCPMessage& msg)
{
	DCObject::updateFromMessage(msg);

   lock();

	m_columns->clear();
	int count = msg.getFieldAsInt32(VID_NUM_COLUMNS);
	uint32_t fieldId = VID_DCI_COLUMN_BASE;
   StringSet usedNames;
	for(int i = 0; i < count; i++)
	{
      DCTableColumn *column = new DCTableColumn(msg, fieldId);
      if (usedNames.contains(column->getName()))
      {
         TCHAR newName[MAX_COLUMN_NAME];
         for(int suffix = 2; ; suffix++)
         {
            _sntprintf(newName, MAX_COLUMN_NAME, _T("%s_%d"), column->getName(), suffix);
            if (!usedNames.contains(newName))
               break;
         }
         nxlog_debug_tag(_T("obj.dc"), 5, _T("DCTable::updateFromMessage(): duplicate column name \"%s\" renamed to \"%s\""), column->getName(), newName);
         column->setName(newName);
      }
      usedNames.add(column->getName());
		m_columns->add(column);
		fieldId += 10;
	}

	count = msg.getFieldAsInt32(VID_NUM_THRESHOLDS);
   ObjectArray<DCTableThreshold> *newThresholds = new ObjectArray<DCTableThreshold>(count, 8, Ownership::True);
	fieldId = VID_DCI_THRESHOLD_BASE;
	for(int i = 0; i < count; i++)
	{
      DCTableThreshold *t = new DCTableThreshold(msg, &fieldId);
		newThresholds->add(t);
      for(int j = 0; j < m_thresholds->size(); j++)
      {
         DCTableThreshold *old = m_thresholds->get(j);
         if (old->getId() == t->getId())
         {
            t->copyState(old);
            break;
         }
      }
	}
   delete m_thresholds;
   m_thresholds = newThresholds;

	unlock();
}

/**
 * Get last collected value
 */
void DCTable::fillLastValueMessage(NXCPMessage *msg)
{
   lock();
	if (m_lastValue != nullptr)
	{
      msg->setField(VID_TIMESTAMP_MS, m_lastValueTimestamp);
      m_lastValue->fillMessage(msg, 0, -1);
	}
	else
	{
      msg->setField(VID_TIMESTAMP_MS, static_cast<int64_t>(0));
	}
   msg->setField(VID_DCI_STATUS, static_cast<uint16_t>(matchClusterResource() ? m_status : ITEM_STATUS_DISABLED)); // show resource-bound DCIs as inactive if cluster resource is not on this node
   msg->setField(VID_ERROR_COUNT, m_errorCount);
   msg->setField(VID_LAST_COLLECTION_ERROR, static_cast<uint16_t>(m_lastCollectionError));
   msg->setField(VID_NO_VALUE_OBJECT, !hasValue());
   unlock();
}

/**
 * Get summary of last collected value as JSON object (same shape as DCItem::lastValueToJSON,
 * table content itself is not included)
 */
json_t *DCTable::lastValueToJSON()
{
   json_t *data = json_object();

   lock();
   json_object_set_new(data, "ownerId", json_integer(m_ownerId));
   json_object_set_new(data, "id", json_integer(m_id));
   json_object_set_new(data, "name", json_string_t(m_name));
   json_object_set_new(data, "flags", json_integer(m_flags));
   json_object_set_new(data, "description", json_string_t(m_description));
   json_object_set_new(data, "origin", json_string_w(CodeToText(m_source, g_dciOriginNames, L"unknown")));
   json_object_set_new(data, "dataType", json_string("null"));
   json_object_set_new(data, "value", json_string(""));
   json_object_set_new(data, "timestamp", (m_lastValue != nullptr) ? m_lastValueTimestamp.asJson() : json_null());

   // Show resource-bound DCIs as inactive if cluster resource is not on this node
   json_object_set_new(data, "status", json_string_w(CodeToText(matchClusterResource() ? m_status : ITEM_STATUS_DISABLED, g_dciStatusNames, L"active")));
   json_object_set_new(data, "type", json_string("table"));
   json_object_set_new(data, "errorCount", json_integer(m_errorCount));
   json_object_set_new(data, "lastCollectionError", json_string(DataCollectionErrorName(static_cast<DataCollectionError>(m_lastCollectionError))));
   json_object_set_new(data, "templateId", json_integer(m_templateId));
   json_object_set_new(data, "templateItemId", json_integer(m_templateItemId));
   json_object_set_new(data, "relatedObject", json_integer(m_relatedObject));
   json_object_set_new(data, "unitName", json_string(""));
   json_object_set_new(data, "multiplier", json_integer(0));
   json_object_set_new(data, "noValue", json_boolean(!hasValue()));
   json_object_set_new(data, "comments", json_string_t(m_comments));
   json_object_set_new(data, "anomalyDetected", json_boolean(false));
   json_object_set_new(data, "systemTag", json_string_t(m_systemTag));
   json_object_set_new(data, "userTag", json_string_t(m_userTag));
   json_object_set_new(data, "thresholdDisableEndTime", json_integer(m_thresholdDisableEndTime));
   json_object_set_new(data, "mappingTableId", json_integer(0));

   DCTableThreshold *threshold = nullptr;
   int severity = -1;
   if (m_thresholds != nullptr)
   {
      for(int i = 0; (i < m_thresholds->size()) && (severity != STATUS_CRITICAL); i++)
      {
         DCTableThreshold *t = m_thresholds->get(i);
         if (t->isActive())
         {
            shared_ptr<EventTemplate> event = FindEventTemplateByCode(t->getActivationEvent());
            if ((event != nullptr) && (event->getSeverity() > severity))
            {
               threshold = t;
               severity = event->getSeverity();
            }
         }
      }
   }

   if (threshold != nullptr)
   {
      json_object_set_new(data, "hasActiveThreshold", json_boolean(true));
      json_t *thresholdData = threshold->toJson();
      json_object_set_new(thresholdData, "condition", json_string_t(threshold->getConditionAsText()));
      json_object_set_new(thresholdData, "currentSeverity", json_string_w(CodeToText(severity, g_severityNames, L"normal")));
      json_object_set_new(thresholdData, "isReached", json_boolean(true));
      json_object_set_new(data, "threshold", thresholdData);
   }
   else
   {
      json_object_set_new(data, "hasActiveThreshold", json_boolean(false));
   }

   unlock();
   return data;
}

/**
 * Get summary of last collected value (to show along simple DCI values)
 */
void DCTable::fillLastValueSummaryMessage(NXCPMessage *msg, uint32_t fieldId, const TCHAR *column, const TCHAR *instance)
{
   lock();
   uint32_t recordBaseId = fieldId;
   msg->setField(fieldId++, m_ownerId);
   msg->setField(fieldId++, m_id);
   msg->setField(fieldId++, m_name);
   msg->setField(fieldId++, m_flags);
   msg->setField(fieldId++, m_description);
   msg->setField(fieldId++, static_cast<uint16_t>(m_source));
   if ((m_lastValue != nullptr) && (instance != nullptr) && (column != nullptr))
   {
      int columnIndex =  m_lastValue->getColumnIndex(column);
      if (columnIndex >= 0)
      {
         int rowIndex = m_lastValue->findRowByInstance(instance);
         msg->setField(fieldId++, m_lastValue->getColumnDataType(columnIndex));
         msg->setField(fieldId++, m_lastValue->getAsString(rowIndex, columnIndex));
      }
      else
      {
         msg->setField(fieldId++, static_cast<uint16_t>(DCI_DT_NULL));  // compatibility: data type
         msg->setField(fieldId++, _T(""));             // compatibility: value
      }
   }
   else
   {
      msg->setField(fieldId++, static_cast<uint16_t>(DCI_DT_NULL));  // compatibility: data type
      msg->setField(fieldId++, _T(""));             // compatibility: value
   }
   msg->setField(fieldId++, m_lastValueTimestamp);
   msg->setField(fieldId++, static_cast<uint16_t>(matchClusterResource() ? m_status : ITEM_STATUS_DISABLED)); // show resource-bound DCIs as inactive if cluster resource is not on this node
   msg->setField(fieldId++, static_cast<uint16_t>(getType()));
   msg->setField(fieldId++, m_errorCount);
   msg->setField(fieldId++, m_templateItemId);
   msg->setField(fieldId++, _T(""));
   msg->setField(fieldId++, 0);
   msg->setField(fieldId++, !hasValue());
   msg->setField(fieldId++, m_comments);
   msg->setField(fieldId++, false); // Anomaly detected
   msg->setField(fieldId++, m_userTag);
   msg->setFieldFromTime(fieldId++, m_thresholdDisableEndTime);
   msg->setField(fieldId++, static_cast<uint32_t>(0));   // mapping_table_id placeholder; tables don't carry one
   msg->setField(fieldId++, static_cast<uint16_t>(m_lastCollectionError));

   if (m_thresholds != nullptr)
   {
      int severity = -1;
      DCTableThreshold *threshold = nullptr;
      for(int i = 0; (i < m_thresholds->size()) && (severity != STATUS_CRITICAL); i++)
      {
         DCTableThreshold *t = m_thresholds->get(i);
         if (t->isActive())
         {
            shared_ptr<EventTemplate> event = FindEventTemplateByCode(t->getActivationEvent());
            if ((event != nullptr) && (event->getSeverity() > severity))
            {
               threshold = t;
               severity = event->getSeverity();
            }
         }
      }
      if (severity != -1)
      {
         msg->setField(fieldId++, static_cast<uint16_t>(1));   // number of thresholds
         msg->setField(fieldId++, threshold->getId());
         msg->setField(fieldId++, threshold->getActivationEvent());
         msg->setField(fieldId++, threshold->getDeactivationEvent());
         msg->setField(fieldId++, static_cast<uint16_t>(0));   // function
         msg->setField(fieldId++, static_cast<uint16_t>(0));   // operation
         msg->setField(fieldId++, static_cast<uint32_t>(threshold->getSampleCount()));
         msg->setField(fieldId++, _T(""));   // script source
         msg->setField(fieldId++, static_cast<uint32_t>(0));   // compatibility: repeat interval
         msg->setField(fieldId++, threshold->getConditionAsText());
         msg->setField(fieldId++, true);  // Is active
         msg->setField(fieldId++, static_cast<uint16_t>(severity));
         msg->setFieldFromTime(fieldId++, static_cast<uint32_t>(0)); // compatibility: last activation timestamp
      }
      else
      {
         msg->setField(fieldId++, static_cast<uint16_t>(0));   // number of thresholds
      }
   }
   else
   {
      msg->setField(fieldId++, static_cast<uint16_t>(0));   // number of thresholds
   }

   // Fields at fixed offsets after anomaly detection state (offsets 39-44, not used by tables)
   msg->setField(recordBaseId + 45, m_templateId);
   msg->setField(recordBaseId + 46, m_relatedObject);

   unlock();
}

/**
 * Get data type of given column
 */
int DCTable::getColumnDataType(const TCHAR *name) const
{
   int dt = DCI_DT_STRING;
   bool found = false;

   lock();

   // look in column definition first
	for(int i = 0; i < m_columns->size(); i++)
	{
		DCTableColumn *column = m_columns->get(i);
      if (!_tcsicmp(column->getName(), name))
      {
         dt = column->getDataType();
         found = true;
         break;
      }
   }

   // use last values if not found in definitions
   if (!found && (m_lastValue != nullptr))
   {
      int index = m_lastValue->getColumnIndex(name);
      if (index != -1)
         dt = m_lastValue->getColumnDataType(index);
   }

   unlock();
   return dt;
}

/**
 * Get last collected value. If timestamp pointer is not null, timestamp of the last collected value is
 * stored there together with the value (both read under lock, so they always match).
 */
shared_ptr<Table> DCTable::getLastValue(Timestamp *timestamp)
{
   lock();
   shared_ptr<Table> value = m_lastValue;
   if (timestamp != nullptr)
      *timestamp = m_lastValueTimestamp;
   unlock();
   return value;
}

/**
 * Update destination value from source value
 */
#define RECALCULATE_VALUE(dst, src, func, count) \
   { \
      switch(func) \
      { \
         case DCF_FUNCTION_MIN: \
            if (src < dst) dst = src; \
            break; \
         case DCF_FUNCTION_MAX: \
            if (src > dst) dst = src; \
            break; \
         case DCF_FUNCTION_SUM: \
            dst += src; \
            break; \
         case DCF_FUNCTION_AVG: \
            dst = (dst * count + src) / (count + 1); \
            break; \
      } \
   }

/**
 * Merge values
 */
void DCTable::mergeValues(Table *dest, Table *src, int count) const
{
   for(int sRow = 0; sRow < src->getNumRows(); sRow++)
   {
      wchar_t instance[MAX_RESULT_LENGTH];

      src->buildInstanceString(sRow, instance, MAX_RESULT_LENGTH);
      int dRow = dest->findRowByInstance(instance);
      if (dRow >= 0)
      {
         for(int j = 0; j < m_columns->size(); j++)
         {
            DCTableColumn *cd = m_columns->get(j);
            if ((cd == nullptr) || cd->isInstanceColumn() || (cd->getDataType() == DCI_DT_STRING))
               continue;
            int column = dest->getColumnIndex(cd->getName());
            if (column == -1)
               continue;

            if (cd->getDataType() == DCI_DT_FLOAT)
            {
               double sval = src->getAsDouble(sRow, column);
               double dval = dest->getAsDouble(dRow, column);

               RECALCULATE_VALUE(dval, sval, cd->getAggregationFunction(), count);

               dest->setAt(dRow, column, dval);
            }
            else if ((cd->getDataType() == DCI_DT_UINT) || (cd->getDataType() == DCI_DT_UINT64))
            {
               uint64_t sval = src->getAsUInt64(sRow, column);
               uint64_t dval = dest->getAsUInt64(dRow, column);

               RECALCULATE_VALUE(dval, sval, cd->getAggregationFunction(), count);

               dest->setAt(dRow, column, dval);
            }
            else
            {
               int64_t sval = src->getAsInt64(sRow, column);
               int64_t dval = dest->getAsInt64(dRow, column);

               RECALCULATE_VALUE(dval, sval, cd->getAggregationFunction(), count);

               dest->setAt(dRow, column, dval);
            }
         }
      }
      else
      {
         // no such instance
         dest->copyRow(src, sRow);
      }
   }
}

/**
 * Update columns in resulting table according to definition
 */
void DCTable::updateResultColumns(const shared_ptr<Table>& t) const
{
   lock();
   // Synthetic instance OID column, if enabled, occupies index 0 in collected table and is not part of configured column list.
   // Check actual presence of that column because table can be collected by old agent that does not support it.
   int baseIndex = ((m_flags & DCF_ADD_INSTANCE_OID_COLUMN) && (m_source == DS_SNMP_AGENT) &&
                    (t->getNumColumns() > 0) && !_tcscmp(t->getColumnName(0), _T("INSTANCE"))) ? 1 : 0;
   for(int i = 0; i < m_columns->size(); i++)
   {
      DCTableColumn *col = m_columns->get(i);
      int index = t->getColumnIndex(col->getName());
      if (index == -1)
      {
         t->insertColumn(i + baseIndex, col->getName(), col->getDataType(), col->getDisplayName(), col->isInstanceColumn());
      }
      else if (_tcscmp(t->getColumnName(i + baseIndex), col->getName()) != 0)
      {
         t->swapColumns(i + baseIndex, index);
         TableColumnDefinition *cd = t->getColumnDefinitions().get(i + baseIndex);
         if (cd != nullptr)
         {
            cd->setDataType(col->getDataType());
            cd->setInstanceColumn(col->isInstanceColumn());
            cd->setDisplayName(col->getDisplayName());
         }
      }
      else
      {
         TableColumnDefinition *cd = t->getColumnDefinitions().get(i + baseIndex);
         if (cd != nullptr)
         {
            cd->setDataType(col->getDataType());
            cd->setInstanceColumn(col->isInstanceColumn());
            cd->setDisplayName(col->getDisplayName());
         }
      }
   }
   unlock();
}

/**
 * Update from template item
 */
void DCTable::updateFromTemplate(DCObject *src)
{
	DCObject::updateFromTemplate(src);
   if (isTemplateOverride())
      return;  // local changes protected, columns and thresholds must not be touched either

	if (src->getType() != DCO_TYPE_TABLE)
	{
	   nxlog_debug_tag(DEBUG_TAG_DC_TEMPLATES, 2, _T("INTERNAL ERROR: DCTable::updateFromTemplate(%d, %d): source type is %d"), (int)m_id, (int)src->getId(), src->getType());
		return;
	}

   lock();
	DCTable *table = (DCTable *)src;

   m_columns->clear();
	for(int i = 0; i < table->m_columns->size(); i++)
		m_columns->add(new DCTableColumn(table->m_columns->get(i)));

   // Copy thresholds
   // ***************************
   // First, skip matching thresholds
   int count = std::min(m_thresholds->size(), table->m_thresholds->size());
   int i;
   for(i = 0; i < count; i++)
      if (!m_thresholds->get(i)->equals(table->m_thresholds->get(i)))
         break;
   count = i;   // First unmatched threshold's position

   // Delete all original thresholds starting from first unmatched
   while(count < m_thresholds->size())
      m_thresholds->remove(count);

   // (Re)create thresholds starting from first unmatched
   for(i = count; i < table->m_thresholds->size(); i++)
      m_thresholds->add(new DCTableThreshold(table->m_thresholds->get(i), false));

   unlock();
}

/**
 * Create JSON configuration export record
 */
json_t *DCTable::createExportRecord() const
{
   json_t *root = json_object();

   json_object_set_new(root, "id", json_integer(m_id));
   json_object_set_new(root, "guid", m_guid.toJson());
   json_object_set_new(root, "name", json_string_t(m_name));
   json_object_set_new(root, "description", json_string_t(m_description));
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
   json_object_set_new(root, "flags", json_integer(m_flags));
   json_object_set_new(root, "snmpPort", json_integer(m_snmpPort));
   json_object_set_new(root, "snmpVersion", json_integer(static_cast<int32_t>(m_snmpVersion)));
   json_object_set_new(root, "snmpContext", json_string_t(m_snmpContext));
   json_object_set_new(root, "snmpAgentName", json_string_t(m_snmpAgentName));
   json_object_set_new(root, "instanceDiscoveryMethod", json_integer(m_instanceDiscoveryMethod));
   json_object_set_new(root, "instance", json_string_t(m_instanceName));
   json_object_set_new(root, "instanceRetentionTime", json_integer(m_instanceRetentionTime));
   json_object_set_new(root, "comments", json_string_t(m_comments));
   json_object_set_new(root, "isDisabled", json_boolean(m_status == ITEM_STATUS_DISABLED));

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

   if (m_columns != nullptr)
   {
      json_t *columns = json_array();
      for(int i = 0; i < m_columns->size(); i++)
      {
         json_array_append_new(columns, m_columns->get(i)->createExportRecord());
      }
      json_object_set_new(root, "columns", columns);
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
 * Create DCObject from import file
 */
void DCTable::updateFromImport(ConfigEntry *config, bool nxslV5, ImportContext *context)
{
   DCObject::updateFromImport(config, nxslV5, context);

   lock();
   m_columns->clear();
   ConfigEntry *columnsRoot = config->findEntry(_T("columns"));
   if (columnsRoot != nullptr)
   {
      unique_ptr<ObjectArray<ConfigEntry>> columns = columnsRoot->getSubEntries(_T("column#*"));
      for(int i = 0; i < columns->size(); i++)
      {
         m_columns->add(new DCTableColumn(columns->get(i)));
      }
   }

   m_thresholds->clear();
   ConfigEntry *thresholdsRoot = config->findEntry(_T("thresholds"));
   if (thresholdsRoot != nullptr)
   {
      unique_ptr<ObjectArray<ConfigEntry>> thresholds = thresholdsRoot->getSubEntries(_T("threshold#*"));
      for(int i = 0; i < thresholds->size(); i++)
      {
         m_thresholds->add(new DCTableThreshold(thresholds->get(i)));
      }
   }
   unlock();
}

/**
 * Update DCTable from imported JSON configuration
 */
void DCTable::updateFromImport(json_t *json, ImportContext *context)
{
   DCObject::updateFromImport(json, context);

   lock();

   m_columns->clear();
   json_t *columnsArray = json_object_get(json, "columns");
   if (json_is_array(columnsArray))
   {
      size_t index;
      json_t *columnJson;
      json_array_foreach(columnsArray, index, columnJson)
      {
         if (json_is_object(columnJson))
         {
            m_columns->add(new DCTableColumn(columnJson));
         }
      }
   }

   m_thresholds->clear();
   json_t *thresholdsArray = json_object_get(json, "thresholds");
   if (json_is_array(thresholdsArray))
   {
      size_t index;
      json_t *thresholdJson;
      json_array_foreach(thresholdsArray, index, thresholdJson)
      {
         if (json_is_object(thresholdJson))
         {
            m_thresholds->add(new DCTableThreshold(thresholdJson));
         }
      }
   }

   unlock();
}

/**
 * Get list of used events
 */
void DCTable::getEventList(HashSet<uint32_t> *eventList) const
{
   lock();
   if (m_thresholds != nullptr)
   {
      for(int i = 0; i < m_thresholds->size(); i++)
      {
         eventList->put(m_thresholds->get(i)->getActivationEvent());
         eventList->put(m_thresholds->get(i)->getDeactivationEvent());
      }
   }
   unlock();
}

/**
 * Check if given event is used
 */
bool DCTable::isUsingEvent(uint32_t eventCode) const
{
   for (int i = 0; i < m_thresholds->size(); i++)
      if (m_thresholds->get(i)->isUsingEvent(eventCode))
         return true;
   return false;
}

/*
 * Clone DCTable
 */
DCObject *DCTable::clone() const
{
   return new DCTable(this, false);
}

/**
 * Convert table to JSON for REST API, with data origin and column data types as symbolic names
 */
json_t NXCORE_EXPORTABLE *TableToJson(const Table& table)
{
   json_t *root = table.toJson();
   json_object_set_new(root, "origin", json_string_w(CodeToText(table.getSource(), g_dciOriginNames, L"unknown")));
   json_object_del(root, "source");

   json_t *columns = json_object_get(root, "columns");
   size_t index;
   json_t *column;
   json_array_foreach(columns, index, column)
   {
      json_object_set_new(column, "dataType", json_string_w(CodeToText(table.getColumnDataType(static_cast<int>(index)), g_dciDataTypeNames, L"int32")));
   }
   return root;
}

/**
 * Serialize object to JSON
 */
json_t *DCTable::toJson()
{
   json_t *root = DCObject::toJson();
   lock();
   json_object_set_new(root, "columns", json_object_array(m_columns));
   json_object_set_new(root, "thresholds", json_object_array(m_thresholds));
   unlock();
   return root;
}

/**
 * Update table DCI from JSON document (REST API). Applies merge-patch semantics; the "columns" and
 * "thresholds" arrays, when present, replace the whole set (table thresholds are matched by "id" so
 * their runtime instance state is preserved). Returns RCC_SUCCESS or an error code.
 */
uint32_t DCTable::updateFromJSON(json_t *json, bool create)
{
   uint32_t rcc = DCObject::updateFromJSON(json, create);
   if (rcc != RCC_SUCCESS)
      return rcc;

   lock();

   json_t *columnsArray = json_object_get(json, "columns");
   if (json_is_array(columnsArray))
   {
      m_columns->clear();
      StringSet usedNames;
      size_t i;
      json_t *element;
      json_array_foreach(columnsArray, i, element)
      {
         if (!json_is_object(element))
            continue;
         DCTableColumn *column = new DCTableColumn(element);
         if (usedNames.contains(column->getName()))
         {
            wchar_t newName[MAX_COLUMN_NAME];
            for(int suffix = 2; ; suffix++)
            {
               _sntprintf(newName, MAX_COLUMN_NAME, L"%s_%d", column->getName(), suffix);
               if (!usedNames.contains(newName))
                  break;
            }
            column->setName(newName);
         }
         usedNames.add(column->getName());
         m_columns->add(column);
      }
   }
   else if (json_is_null(columnsArray))
   {
      m_columns->clear();
   }

   json_t *thresholdsArray = json_object_get(json, "thresholds");
   if (json_is_array(thresholdsArray))
   {
      ObjectArray<DCTableThreshold> *newThresholds = new ObjectArray<DCTableThreshold>(json_array_size(thresholdsArray), 8, Ownership::True);
      size_t i;
      json_t *element;
      json_array_foreach(thresholdsArray, i, element)
      {
         if (!json_is_object(element))
            continue;
         DCTableThreshold *threshold = new DCTableThreshold(element);
         // DCTableThreshold(json_t*) always assigns a fresh id; for an update, honor the id supplied
         // by the client so existing runtime instance state can be matched and preserved.
         uint32_t suppliedId = static_cast<uint32_t>(json_object_get_int32(element, "id", 0));
         if (suppliedId != 0)
            threshold->setId(suppliedId);
         newThresholds->add(threshold);
         for(int j = 0; j < m_thresholds->size(); j++)
         {
            DCTableThreshold *old = m_thresholds->get(j);
            if (old->getId() == threshold->getId())
            {
               threshold->copyState(old);
               break;
            }
         }
      }
      delete m_thresholds;
      m_thresholds = newThresholds;
   }
   else if (json_is_null(thresholdsArray))
   {
      m_thresholds->clear();
   }

   unlock();
   return RCC_SUCCESS;
}

/**
 * Get list of all threshold IDs
 */
void DCTable::getThresholdIdList(IntegerArray<uint32_t> *idList) const
{
   lock();
   if (m_thresholds != nullptr)
   {
      for(int i = 0; i < m_thresholds->size(); i++)
      {
         idList->add(m_thresholds->get(i)->getId());
      }
   }
   unlock();
}

/**
 * Reload threshold instance state from given query result (see
 * ReloadThresholdStates). Thresholds without stored instances have none.
 */
void DCTable::reloadThresholdState(DB_RESULT hResult, const std::map<uint32_t, std::pair<int, int>>& ranges)
{
   lock();
   if (m_thresholds != nullptr)
   {
      for(int i = 0; i < m_thresholds->size(); i++)
      {
         DCTableThreshold *t = m_thresholds->get(i);
         auto it = ranges.find(t->getId());
         if (it != ranges.end())
            t->loadInstances(hResult, it->second.first, it->second.second);
         else
            t->loadInstances(hResult, 0, 0);
      }
   }
   unlock();
}

/**
 * Get severity of most critical active threshold. If no active threshold exists, returns SEVERITY_NORMAL.
 */
int DCTable::getThresholdSeverity() const
{
   int result = SEVERITY_NORMAL;
   lock();
   if (m_thresholds != nullptr)
   {
      for(int i = 0; i < m_thresholds->size(); i++)
      {
         DCTableThreshold *t = m_thresholds->get(i);
         if (t->isActive())
         {
            shared_ptr<EventTemplate> e = FindEventTemplateByCode(t->getActivationEvent());
            if (e != nullptr)
               result = std::max(result, e->getSeverity());
            if (result == SEVERITY_CRITICAL)
               break;
         }
      }
   }
   unlock();
   return result;
}

/**
 * Create descriptor for this object
 */
shared_ptr<DCObjectInfo> DCTable::createDescriptorInternal() const
{
   shared_ptr<DCObjectInfo> info = DCObject::createDescriptorInternal();
   if (m_thresholds != nullptr)
   {
      for(int i = 0; i < m_thresholds->size(); i++)
      {
         DCTableThreshold *t = m_thresholds->get(i);
         if (t->isActive())
         {
            info->m_hasActiveThreshold = true;
            shared_ptr<EventTemplate> e = FindEventTemplateByCode(t->getActivationEvent());
            if (e != nullptr)
               info->m_thresholdSeverity = std::max(info->m_thresholdSeverity, e->getSeverity());
            if (info->m_thresholdSeverity == SEVERITY_CRITICAL)
               break;
         }
      }
   }
   return info;
}

/**
 * Loads DCTable last value
 */
void DCTable::loadCache()
{
   if (m_lastValue != nullptr)
      return;  // Value already collected

   TCHAR query[512];
   if (g_flags & AF_SINGLE_TABLE_PERF_DATA)
   {
      switch(g_dbSyntax)
      {
         case DB_SYNTAX_MSSQL:
            _sntprintf(query, 512, _T("SELECT TOP 1 tdata_value,tdata_timestamp FROM tdata WHERE item_id=%u ORDER BY tdata_timestamp DESC"), m_id);
            break;
         case DB_SYNTAX_ORACLE:
            _sntprintf(query, 512, _T("SELECT * FROM (SELECT tdata_value,tdata_timestamp FROM tdata WHERE item_id=%u ORDER BY tdata_timestamp DESC) WHERE ROWNUM<=1"), m_id);
            break;
         case DB_SYNTAX_MYSQL:
         case DB_SYNTAX_PGSQL:
         case DB_SYNTAX_SQLITE:
            _sntprintf(query, 512, _T("SELECT tdata_value,tdata_timestamp FROM tdata WHERE item_id=%u ORDER BY tdata_timestamp DESC LIMIT 1"), m_id);
            break;
         case DB_SYNTAX_DB2:
            _sntprintf(query, 512, _T("SELECT tdata_value,tdata_timestamp FROM tdata WHERE item_id=%u ORDER BY tdata_timestamp DESC FETCH FIRST 1 ROWS ONLY"), m_id);
            break;
         case DB_SYNTAX_TSDB:
            _sntprintf(query, 512, _T("SELECT tdata_value,tdata_timestamp FROM %s WHERE item_id=%u ORDER BY tdata_timestamp DESC LIMIT 1"), getCollectedDataTable().cstr(), m_id);
            break;
         default:
            nxlog_debug_tag(_T("dc"), 2, _T("INTERNAL ERROR: unsupported database in DCTable::loadCache"));
            query[0] = 0;   // Unsupported database
            break;
      }
   }
   else
   {
      shared_ptr<DataCollectionOwner> owner = getOwner();
      bool hasV5Table = (owner != nullptr) && (owner->getRuntimeFlags() & ODF_HAS_TDATA_V5_TABLE);
      if (hasV5Table)
      {
         switch(g_dbSyntax)
         {
            case DB_SYNTAX_MSSQL:
               _sntprintf(query, 512, _T("SELECT TOP 1 tdata_value,tdata_timestamp FROM ")
                  _T("(SELECT tdata_value,tdata_timestamp FROM tdata_%u WHERE item_id=%u ")
                  _T("UNION ALL SELECT tdata_value,%s FROM tdata_v5_%u WHERE item_id=%u) d ")
                  _T("ORDER BY tdata_timestamp DESC"), m_ownerId, m_id, V5TimestampToMs(true), m_ownerId, m_id);
               break;
            case DB_SYNTAX_ORACLE:
               _sntprintf(query, 512, _T("SELECT * FROM (SELECT tdata_value,tdata_timestamp FROM ")
                  _T("(SELECT tdata_value,tdata_timestamp FROM tdata_%u WHERE item_id=%u ")
                  _T("UNION ALL SELECT tdata_value,%s FROM tdata_v5_%u WHERE item_id=%u) ")
                  _T("ORDER BY tdata_timestamp DESC) WHERE ROWNUM<=1"), m_ownerId, m_id, V5TimestampToMs(true), m_ownerId, m_id);
               break;
            case DB_SYNTAX_MYSQL:
            case DB_SYNTAX_PGSQL:
            case DB_SYNTAX_SQLITE:
            case DB_SYNTAX_TSDB:
               _sntprintf(query, 512, _T("SELECT tdata_value,tdata_timestamp FROM ")
                  _T("(SELECT tdata_value,tdata_timestamp FROM tdata_%u WHERE item_id=%u ")
                  _T("UNION ALL SELECT tdata_value,%s FROM tdata_v5_%u WHERE item_id=%u) d ")
                  _T("ORDER BY tdata_timestamp DESC LIMIT 1"), m_ownerId, m_id, V5TimestampToMs(true), m_ownerId, m_id);
               break;
            case DB_SYNTAX_DB2:
               _sntprintf(query, 512, _T("SELECT tdata_value,tdata_timestamp FROM ")
                  _T("(SELECT tdata_value,tdata_timestamp FROM tdata_%u WHERE item_id=%u ")
                  _T("UNION ALL SELECT tdata_value,%s FROM tdata_v5_%u WHERE item_id=%u) d ")
                  _T("ORDER BY tdata_timestamp DESC FETCH FIRST 1 ROWS ONLY"), m_ownerId, m_id, V5TimestampToMs(true), m_ownerId, m_id);
               break;
            default:
               nxlog_debug_tag(_T("dc"), 2, _T("INTERNAL ERROR: unsupported database in DCTable::loadCache"));
               query[0] = 0;
               break;
         }
      }
      else
      {
         switch(g_dbSyntax)
         {
            case DB_SYNTAX_MSSQL:
               _sntprintf(query, 512, _T("SELECT TOP 1 tdata_value,tdata_timestamp FROM tdata_%u WHERE item_id=%u ORDER BY tdata_timestamp DESC"), m_ownerId, m_id);
               break;
            case DB_SYNTAX_ORACLE:
               _sntprintf(query, 512, _T("SELECT * FROM (SELECT tdata_value,tdata_timestamp FROM tdata_%u WHERE item_id=%u ORDER BY tdata_timestamp DESC) WHERE ROWNUM<=1"), m_ownerId, m_id);
               break;
            case DB_SYNTAX_MYSQL:
            case DB_SYNTAX_PGSQL:
            case DB_SYNTAX_SQLITE:
            case DB_SYNTAX_TSDB:
               _sntprintf(query, 512, _T("SELECT tdata_value,tdata_timestamp FROM tdata_%u WHERE item_id=%u ORDER BY tdata_timestamp DESC LIMIT 1"), m_ownerId, m_id);
               break;
            case DB_SYNTAX_DB2:
               _sntprintf(query, 512, _T("SELECT tdata_value,tdata_timestamp FROM tdata_%u WHERE item_id=%u ORDER BY tdata_timestamp DESC FETCH FIRST 1 ROWS ONLY"), m_ownerId, m_id);
               break;
            default:
               nxlog_debug_tag(_T("dc"), 2, _T("INTERNAL ERROR: unsupported database in DCTable::loadCache"));
               query[0] = 0;   // Unsupported database
               break;
         }
      }
   }

   char *encodedTable = nullptr;
   Timestamp timestamp = Timestamp::fromMilliseconds(0);
   if (query[0] != 0)
   {
      DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
      DB_RESULT hResult = DBSelect(hdb, query);
      if (hResult != nullptr)
      {
         if (DBGetNumRows(hResult) > 0)
         {
            encodedTable = DBGetFieldUTF8(hResult, 0, 0, nullptr, 0);
            timestamp = DBGetFieldTimestamp(hResult, 0, 1);
         }
         DBFreeResult(hResult);
      }
      DBConnectionPoolReleaseConnection(hdb);
   }

   lock();
   if (encodedTable != nullptr && m_lastValue == nullptr) //m_lastValue can be changed while query is executed
   {
      m_lastValue = shared_ptr<Table>(Table::createFromPackedXML(encodedTable));
      m_lastValueTimestamp = timestamp;
   }
   unlock();
   MemFree(encodedTable);
}
