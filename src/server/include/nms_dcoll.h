/*
** NetXMS - Network Management System
** Copyright (C) 2003-2025 Victor Kirhenshtein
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
** File: nms_dcoll.h
**
**/

#ifndef _nms_dcoll_h_
#define _nms_dcoll_h_

#include <map>
#include <nxcore_anomaly.h>

class ImportContext;
class EventBuilder;

/**
 * Max. length for prediction engine name
 */
#define MAX_NPE_NAME_LEN            16

/**
 * Code/name lookup tables for symbolic representation of data collection enumerations in
 * JSON (REST API). Each table is terminated by a { 0, nullptr } element and is used both for
 * emitting symbolic names (CodeToText) and for parsing them back (CodeFromText / json_object_update_enum).
 */
extern NXCORE_EXPORTABLE CodeLookupElement g_dciOriginNames[];
extern NXCORE_EXPORTABLE CodeLookupElement g_dciStatusNames[];
extern NXCORE_EXPORTABLE CodeLookupElement g_dciPollingScheduleTypeNames[];
extern NXCORE_EXPORTABLE CodeLookupElement g_dciRetentionTypeNames[];
extern NXCORE_EXPORTABLE CodeLookupElement g_dciInstanceDiscoveryMethodNames[];
extern NXCORE_EXPORTABLE CodeLookupElement g_dciDeltaCalculationNames[];
extern NXCORE_EXPORTABLE CodeLookupElement g_dciSnmpRawTypeNames[];
extern NXCORE_EXPORTABLE CodeLookupElement g_dciThresholdFunctionNames[];
extern NXCORE_EXPORTABLE CodeLookupElement g_dciThresholdOperationNames[];
extern NXCORE_EXPORTABLE CodeLookupElement g_dctColumnAggregationNames[];

json_t NXCORE_EXPORTABLE *TableToJson(const Table& table);

/**
 * Apply a JSON string property to a SharedString field using merge semantics (used by updateFromJSON).
 * Field left unchanged when property absent; null or string applied. Returns false on incompatible type.
 */
bool UpdateSharedStringFromJson(json_t *json, const char *key, SharedString *field);

/**
 * Interface for objects that can be searched
 */
class NXCORE_EXPORTABLE SearchAttributeProvider
{
public:
   virtual ~SearchAttributeProvider() {}

   virtual SharedString getText() const = 0;
   virtual SharedString getAttribute(const TCHAR *attribute) const = 0;
};

/**
 * Instance discovery data
 */
class InstanceDiscoveryData
{
private:
   TCHAR *m_instanceName;
   uint32_t m_relatedObjectId;

public:
   InstanceDiscoveryData(const TCHAR *instanceName, uint32_t relatedObject)
   {
      m_instanceName = MemCopyString(instanceName);
      m_relatedObjectId = relatedObject;
   }
   ~InstanceDiscoveryData()
   {
      MemFree(m_instanceName);
   }

   const TCHAR *getInstanceName() const { return m_instanceName; }
   uint32_t getRelatedObject() const { return m_relatedObjectId; }
};

/**
 * Threshold check results
 */
enum class ThresholdCheckResult
{
   ACTIVATED = 0,
   DEACTIVATED = 1,
   ALREADY_ACTIVE = 2,
   ALREADY_INACTIVE = 3,
   VALUE_CHANGED = 4
};

/**
 * Statistic type
 */
enum class StatisticType
{
   CURRENT, MIN, MAX, AVERAGE
};

/**
 * DCI value
 */
class NXCORE_EXPORTABLE ItemValue
{
private:
   double m_double;
   int64_t m_int64;
   uint64_t m_uint64;
   Timestamp m_timestamp;
   wchar_t m_string[MAX_DB_STRING];

   void parseStringValue(bool parseSuffix);

public:
   ItemValue();
   ItemValue(const wchar_t *value, Timestamp timestamp, bool parseSuffix);
   ItemValue(DB_RESULT hResult, int row, int column, Timestamp timestamp, bool parseSuffix);
   ItemValue(const ItemValue& src) = default;

   void setTimeStamp(Timestamp timestamp) { m_timestamp = timestamp; }
   Timestamp getTimeStamp() const { return m_timestamp; }

   int32_t getInt32() const { return static_cast<int32_t>(m_int64); }
   uint32_t getUInt32() const { return static_cast<uint32_t>(m_uint64); }
   int64_t getInt64() const { return m_int64; }
   uint64_t getUInt64() const { return m_uint64; }
   double getDouble() const { return m_double; }
   const wchar_t *getString() const { return m_string; }

   void set(const TCHAR *stringValue, bool parseSuffix = false);
   void set(double value, const TCHAR *stringValue = nullptr);
   void set(int32_t value, const TCHAR *stringValue = nullptr);
   void set(int64_t value, const TCHAR *stringValue = nullptr);
   void set(uint32_t value, const TCHAR *stringValue = nullptr);
   void set(uint64_t value, const TCHAR *stringValue = nullptr);

   operator double() const { return m_double; }
   operator uint32_t() const { return static_cast<uint32_t>(m_uint64); }
   operator uint64_t() const { return m_uint64; }
   operator int32_t() const { return static_cast<int32_t>(m_int64); }
   operator int64_t() const { return m_int64; }
   operator const TCHAR*() const { return m_string; }

   ItemValue& operator=(const ItemValue& src) = default;
   ItemValue& operator=(const TCHAR *value) { set(value); return *this; }
   ItemValue& operator=(double value) { set(value); return *this; }
   ItemValue& operator=(int32_t value) { set(value); return *this; }
   ItemValue& operator=(int64_t value) { set(value); return *this; }
   ItemValue& operator=(uint32_t value) { set(value); return *this; }
   ItemValue& operator=(uint64_t value) { set(value); return *this; }
};

class DCItem;
class DataCollectionTarget;
class NetObj;
class Node;

/**
 * Threshold definition class
 */
class NXCORE_EXPORTABLE Threshold
{
private:
   uint32_t m_id;             // Unique threshold id
   uint32_t m_itemId;         // Parent item id
   uint32_t m_targetId;       // Parent data collection target ID
   uint32_t m_eventCode;      // Event code to be generated
   uint32_t m_rearmEventCode;
   ItemValue m_value;
   bool m_expandValue;
   ItemValue m_lastCheckValue;
   uint8_t m_function;          // Function code
   uint8_t m_operation;         // Comparision operation code
   uint8_t m_dataType;          // Related item data type
   uint8_t m_currentSeverity;   // Current everity (NORMAL if threshold is inactive)
   int m_sampleCount;        // Number of samples to calculate function on
   int m_deactivationSampleCount; // Number of consecutive non-matching polls before deactivation
   TCHAR *m_scriptSource;
   NXSL_Program *m_script;
   time_t m_lastScriptErrorReport;
   bool m_isReached;
   bool m_wasReachedBeforeMaint;
   bool m_disabled;
   bool m_regenerateOnValueChange;
	int m_numMatches;			// Number of consecutive matches
	int m_numClearMatches;		// Number of consecutive non-matches (for deactivation counting)
	int m_repeatInterval;		// -1 = default, 0 = off, >0 = seconds between repeats
	time_t m_lastEventTimestamp;
	wchar_t *m_lastEventMessage;
   uint64_t m_activationSequence;  // Incremented on each activation, used for repeat event scheduling

   const ItemValue& value() const { return m_value; }
   void calculateAverage(ItemValue *result, const ItemValue &lastValue, ItemValue **ppPrevValues);
   void calculateTotal(ItemValue *result, const ItemValue &lastValue, ItemValue **ppPrevValues);
   void calculateAbsoluteDeviation(ItemValue *result, const ItemValue &lastValue, ItemValue **ppPrevValues);
   void calculateMeanDeviation(ItemValue *result, const ItemValue &lastValue, ItemValue **ppPrevValues);
   void setScript(TCHAR *script);

public:
	Threshold();
   Threshold(DCItem *relatedItem);
   Threshold(const Threshold& src, bool shadowCopy);
   Threshold(DB_RESULT hResult, int row, DCItem *relatedItem);
	Threshold(ConfigEntry *config, DCItem *parentItem, bool nxslV5);
   Threshold(json_t *json, DCItem *parentItem);
   ~Threshold();

   void bindToItem(uint32_t itemId, uint32_t targetId) { m_itemId = itemId; m_targetId = targetId; }

   uint32_t getId() const { return m_id; }
   uint32_t getEventCode() const { return m_eventCode; }
   uint32_t getRearmEventCode() const { return m_rearmEventCode; }
	int getFunction() const { return m_function; }
	int getOperation() const { return m_operation; }
	int getSampleCount() const { return m_sampleCount; }
	int getDeactivationSampleCount() const { return m_deactivationSampleCount; }
   const wchar_t *getStringValue() const { return m_value.getString(); }
   bool isReached() const { return m_isReached; }
   bool wasReachedBeforeMaintenance() const { return m_wasReachedBeforeMaint; }
   bool isDisabled() const { return m_disabled; }
   bool isRegenerateOnValueChange() const { return m_regenerateOnValueChange; }
   const ItemValue& getLastCheckValue() const { return m_lastCheckValue; }
	int getRepeatInterval() const { return m_repeatInterval; }
	time_t getLastEventTimestamp() const { return m_lastEventTimestamp; }
	int getCurrentSeverity() const { return m_currentSeverity; }
	bool needValueExpansion() const { return m_expandValue; }
	String getTextualDefinition() const;
	void getScriptDependencies(StringSet *dependencies) const;

	void markLastEvent(int severity, const wchar_t *message);
   void saveStateBeforeMaintenance() { m_wasReachedBeforeMaint = m_isReached; }
   void setLastCheckedValue(const ItemValue &value) { m_lastCheckValue = value; }
   uint64_t getActivationSequence() const { return m_activationSequence; }
   void incrementActivationSequence() { m_activationSequence++; }

   bool saveToDB(DB_HANDLE hdb, uint32_t index);
   void loadRuntimeState(DB_RESULT hResult, int row);
   ThresholdCheckResult check(ItemValue &value, ItemValue **ppPrevValues, ItemValue &fvalue, ItemValue &tvalue, shared_ptr<NetObj> target, DCItem *dci);
   ThresholdCheckResult checkError(uint32_t errorCount);

   void fillMessage(NXCPMessage *msg, uint32_t baseId) const;
   void fillMessage(NXCPMessage *msg, uint32_t baseId, DCItem *dci) const;
   void updateFromMessage(const NXCPMessage& msg, uint32_t baseId);
   void updateFromJson(json_t *json);

   void createId();
   uint32_t getRequiredCacheSize() { return ((m_function == F_LAST) || (m_function == F_ERROR)) ? 0 : m_sampleCount; }

   bool equals(const Threshold& t) const;

   json_t *createExportRecord() const;
   json_t *toJson() const;

	void associate(DCItem *pItem);
	void setDataType(BYTE type) { m_dataType = type; }

	void reconcile(const Threshold& src);

   bool isUsingEvent(uint32_t eventCode) const { return (eventCode == m_eventCode || eventCode == m_rearmEventCode); }
};

class DataCollectionOwner;
class DCObjectInfo;
class DCObject;

/**
 * DCObject storage class
 */
enum class DCObjectStorageClass
{
   DEFAULT = 0,
   BELOW_7 = 1,
   BELOW_30 = 2,
   BELOW_90 = 3,
   BELOW_180 = 4,
   OTHER = 5
};

/**
 * Number of DCObject storage classes (values of DCObjectStorageClass are 0 .. DC_STORAGE_CLASS_COUNT - 1)
 */
#define DC_STORAGE_CLASS_COUNT   6

/**
 * Storage class migration support (TimescaleDB with single table for collected data only)
 */
bool IsStorageClassMigrationPending(uint32_t dciId);
bool DeleteTSDBSample(DB_HANDLE hdb, uint32_t dciId, char dciType, DCObjectStorageClass storageClass, Timestamp timestamp);

/**
 * Data collection object poll schedule types
 */
enum DCObjectPollingScheduleType
{
   DC_POLLING_SCHEDULE_DEFAULT = 0,
   DC_POLLING_SCHEDULE_CUSTOM = 1,
   DC_POLLING_SCHEDULE_ADVANCED = 2
};

/**
 * ID of built-in "default" DCI retention policy
 */
#define DEFAULT_RETENTION_POLICY_ID ((uint32_t)1)

/**
 * Retention value of DCI retention policy
 */
enum class RetentionPolicyValue
{
   RAW_DATA,
   HOURLY_AGGREGATES,
   DAILY_AGGREGATES
};

bool NXCORE_EXPORTABLE IsRetentionPolicyExist(uint32_t id);
int32_t NXCORE_EXPORTABLE GetRetentionPolicyValue(uint32_t id, RetentionPolicyValue value);

/**
 * Data collection object retention types
 */
enum DCObjectRetentionType
{
   DC_RETENTION_POLICY = 0,
   DC_RETENTION_CUSTOM = 1,
   DC_RETENTION_NONE = 2
};

/**
 * DCI history query tier (selects which aggregation table to read from).
 * Sent over the wire in VID_DCI_TIER and VID_DCI_TIER_USED.
 */
enum DciTier
{
   DCI_TIER_AUTO   = 0,   // Server picks raw/hourly/daily based on range and MaxAutoSelectPoints
   DCI_TIER_RAW    = 1,   // Read raw idata/idata_<N>
   DCI_TIER_HOURLY = 2,   // Read idata_1h/idata_1h_<N>
   DCI_TIER_DAILY  = 3    // Read idata_1d/idata_1d_<N>
};

/**
 * DCI history aggregation function (selects which aggregate column(s) to return).
 * Sent over the wire in VID_DCI_AGG_FUNCTION. Names are prefixed DCI_HAGG_ to avoid
 * collision with the cluster-side AggregationFunction enum (LAST/MIN/MAX/AVG/SUM)
 * defined in nxcldefs.h, which uses incompatible integer values.
 */
enum DciAggregationFunction
{
   DCI_HAGG_AVG    = 0,   // Average value
   DCI_HAGG_MIN    = 1,   // Minimum value
   DCI_HAGG_MAX    = 2,   // Maximum value
   DCI_HAGG_MINMAX = 3    // Avg, min, and max in a single response (band graphs)
};

/**
 * Generic data collection object
 */
class NXCORE_EXPORTABLE DCObject : public enable_shared_from_this<DCObject>, public SearchAttributeProvider
{
   friend class DCObjectInfo;

protected:
   uint32_t m_id;
   uuid m_guid;
   weak_ptr<DataCollectionOwner> m_owner;  // Pointer to node or template object this item related to
   uint32_t m_ownerId;                     // Cached owner object ID
   SharedString m_name;
   SharedString m_description;
   SharedString m_systemTag;
   SharedString m_userTag;
   Timestamp m_lastValueTimestamp; // Timestamp of last obtained value, in milliseconds
   Timestamp m_lastPollTime;       // Last poll time, in milliseconds
   time_t m_nextPollTime;       // If set, do not poll earlier than given time
   int32_t m_pollingInterval;   // Polling interval in seconds
   int32_t m_retentionTime;     // Retention time in days
   uint32_t m_retentionPolicyId;
   StringContainer<6> m_pollingIntervalSrc;
   StringContainer<6> m_retentionTimeSrc;
   BYTE m_pollingScheduleType;   // Polling schedule type - default, custom fixed, advanced
   BYTE m_retentionType;         // Retention type - policy, custom, do not store
   BYTE m_source;                // origin: SNMP, agent, etc.
   BYTE m_status;                // Item status: active, disabled or not supported
   BYTE m_busy;                  // 1 when item is queued for polling or processed by instance discovery, 0 if not
	BYTE m_scheduledForDeletion;  // 1 when item is scheduled for deletion, 0 if not
   uint32_t m_flags;             // user flags
   uint32_t m_stateFlags;        // runtime flags
   uint32_t m_templateId;        // Related template's id
   uint32_t m_templateItemId;    // Related template item's id
   Mutex m_mutex;
   StringList *m_schedules;
   time_t m_tLastCheck;          // Last schedule checking time
   uint32_t m_errorCount;        // Consequtive collection error count
   BYTE m_lastCollectionError;   // Reason code of the last collection error (DCE_SUCCESS if last poll was successful)
   uint32_t m_resourceId;	   	// Associated cluster resource ID
   uint32_t m_sourceNode;        // Source object (node or sensor) ID or 0 to disable
	uint16_t m_snmpPort;          // Custom SNMP port or 0 for node default
	SNMP_Version m_snmpVersion;   // Custom SNMP version or SNMP_VERSION_DEFAULT for node default
	SharedString m_snmpContext;   // Custom SNMP context or empty for node default
	SharedString m_snmpAgentName; // Name of additional SNMP agent on the node or empty for node's primary agent
	SharedString m_perfTabSettings;
	SharedString m_transformationScriptSource;   // Transformation script (source code)
   shared_ptr<NXSL_Program> m_transformationScript;  // Compiled transformation script
   time_t m_lastScriptErrorReport;
   SharedString m_comments;
	bool m_doForcePoll;                    // Force poll indicator
	session_id_t m_pollingSessionId;       // Force poll requestor session ID
   uint16_t m_instanceDiscoveryMethod;
   SharedString m_instanceDiscoveryData;  // Instance discovery data (instance value for discovered DCIs and method specific data for prototype)
   SharedString m_instanceFilterSource;
   shared_ptr<NXSL_Program> m_instanceFilter;
   SharedString m_instanceName;           // Instance display name (used only for display purposes)
   IntegerArray<uint32_t> m_accessList;
   time_t m_instanceGracePeriodStart;  // Start of grace period for missing instance
   int32_t m_instanceRetentionTime;      // Retention time if instance is not found
   time_t m_startTime;                 // Time to start data collection
   time_t m_thresholdDisableEndTime;   // If not 0, time until which thresholds are not processed (-1 = forever)
   uint32_t m_relatedObject;

   void lock() const { m_mutex.lock(); }
   bool tryLock() const { return m_mutex.tryLock(); }
   void unlock() const { m_mutex.unlock(); }

   bool loadAccessList(DB_HANDLE hdb, DB_STATEMENT *preparedStatements);
	bool loadCustomSchedules(DB_HANDLE hdb, DB_STATEMENT *preparedStatements);
	String expandSchedule(const TCHAR *schedule);

   void updateTimeIntervalsInternal();
   void updateRetentionFromPolicy();
   void queueStorageClassMigration(DCObjectStorageClass oldStorageClass);

	StringBuffer expandMacros(const TCHAR *src, size_t dstLen);

   void setTransformationScriptInternal(const wchar_t *source);

	virtual bool isCacheLoaded();
   virtual shared_ptr<DCObjectInfo> createDescriptorInternal() const;
   virtual void clearRelatedObjectData();

	// --- constructors ---
   DCObject(const shared_ptr<DataCollectionOwner>& owner);
   DCObject(uint32_t id, const TCHAR *name, int source, BYTE scheduleType, const TCHAR *pollingInterval,
         BYTE retentionType, const TCHAR *retentionTime, const shared_ptr<DataCollectionOwner>& owner,
         const TCHAR *description = nullptr, const TCHAR *systemTag = nullptr, uint32_t retentionPolicyId = DEFAULT_RETENTION_POLICY_ID);
	DCObject(ConfigEntry *config, const shared_ptr<DataCollectionOwner>& owner, bool nxslV5, ImportContext *context = nullptr);
	DCObject(json_t *json, const shared_ptr<DataCollectionOwner>& owner, ImportContext *context = nullptr);
   DCObject(const DCObject *src, bool shadowCopy);

public:
	virtual ~DCObject();

   virtual DCObject *clone() const = 0;

	virtual int getType() const { return DCO_TYPE_GENERIC; }

   virtual void updateFromTemplate(DCObject *dcObject);
   virtual void updateFromImport(ConfigEntry *config, bool nxslV5, ImportContext *context = nullptr);

   virtual bool saveToDatabase(DB_HANDLE hdb);
   virtual void deleteFromDatabase();
   virtual bool loadThresholdsFromDB(DB_HANDLE hdb, DB_STATEMENT *preparedStatements);
   virtual void loadCache() = 0;

   virtual void processNewError(DataCollectionError error, Timestamp timestamp);
   void processNewError(DataCollectionError error)
   {
      processNewError(error, Timestamp::now());
   }

   virtual void saveStateBeforeMaintenance() = 0;
   virtual void generateEventsAfterMaintenance() = 0;

   virtual void fillLastValueSummaryMessage(NXCPMessage *bsg, uint32_t baseId, const TCHAR *column = nullptr, const TCHAR *instance = nullptr) = 0;
   virtual void fillLastValueMessage(NXCPMessage *msg) = 0;
   virtual json_t *lastValueToJSON() = 0;

   shared_ptr<DCObjectInfo> createDescriptor() const;

   uint32_t getId() const { return m_id; }
	const uuid& getGuid() const { return m_guid; }
   int getDataSource() const { return m_source; }
   const TCHAR *getDataProviderName() const { return getDataProviderName(m_source); }
   int getStatus() const { return m_status; }
   SharedString getName() const { return GetAttributeWithLock(m_name, m_mutex); }
   SharedString getDescription() const { return GetAttributeWithLock(m_description, m_mutex); }
   SharedString getUserTag() const { return GetAttributeWithLock(m_userTag, m_mutex); }
	SharedString getPerfTabSettings() const { return GetAttributeWithLock(m_perfTabSettings, m_mutex); }
	int32_t getPollingScheduleType() const { return m_pollingScheduleType; }
   int32_t getEffectivePollingInterval() const { return (m_pollingScheduleType == DC_POLLING_SCHEDULE_CUSTOM) ? std::max(m_pollingInterval, 1) : m_defaultPollingInterval; }
   StringList getPollingSchedules() const { return (m_schedules != nullptr) ? StringList(*m_schedules) : StringList(); }
   shared_ptr<DataCollectionOwner> getOwner() const { return m_owner.lock(); }
   uint32_t getOwnerId() const { return m_ownerId; }
   const TCHAR *getOwnerName() const;
   uint32_t getTemplateId() const { return m_templateId; }
   uint32_t getTemplateItemId() const { return m_templateItemId; }
   uint32_t getResourceId() const { return m_resourceId; }
   uint32_t getSourceNode() const { return m_sourceNode; }
   Timestamp getLastPollTime() const { return m_lastPollTime; }
   Timestamp getLastValueTimestamp() const { return m_lastValueTimestamp; }
   uint32_t getErrorCount() const { return m_errorCount; }
   DataCollectionError getLastCollectionError() const { return static_cast<DataCollectionError>(m_lastCollectionError); }
   bool isInErrorState() const { return (m_status != ITEM_STATUS_ACTIVE) || (m_errorCount > 0); }
	uint16_t getSnmpPort() const { return m_snmpPort; }
   SNMP_Version getSnmpVersion() const { return m_snmpVersion; }
   SharedString getSnmpContext() const { return GetAttributeWithLock(m_snmpContext, m_mutex); }
   SharedString getSnmpAgentName() const { return GetAttributeWithLock(m_snmpAgentName, m_mutex); }
   SharedString getSystemTag() const { return m_systemTag; }
   bool isShowOnObjectTooltip() const { return (m_flags & DCF_SHOW_ON_OBJECT_TOOLTIP) ? true : false; }
   bool isShowInObjectOverview() const { return (m_flags & DCF_SHOW_IN_OBJECT_OVERVIEW) ? true : false; }
   bool isAggregateOnCluster() const { return (m_flags & DCF_AGGREGATE_ON_CLUSTER) ? true : false; }
	bool isStatusDCO() const { return (m_flags & DCF_CALCULATE_NODE_STATUS) ? true : false; }
   bool isAggregateWithErrors() const { return (m_flags & DCF_AGGREGATE_WITH_ERRORS) ? true : false; }
   bool isStoreChangesOnly() const { return (m_flags & DCF_STORE_CHANGES_ONLY) ? true : false; }
   bool isUnsupportedAsError() const { return (m_flags & DCF_UNSUPPORTED_AS_ERROR) ? true : false; }
   bool isTemplateOverride() const { return (m_flags & DCF_TEMPLATE_OVERRIDE) ? true : false; }
   bool isAdvancedSchedule() const { return m_pollingScheduleType == DC_POLLING_SCHEDULE_ADVANCED; }
   int getAggregationFunction() const { return DCF_GET_AGGREGATION_FUNCTION(m_flags); }
   DCObjectStorageClass getStorageClass() const
   {
      return ((m_retentionType == DC_RETENTION_CUSTOM) || ((m_retentionType == DC_RETENTION_POLICY) && (m_retentionPolicyId != DEFAULT_RETENTION_POLICY_ID))) ?
               storageClassFromRetentionTime(m_retentionTime) : DCObjectStorageClass::DEFAULT;
   }
   String getCollectedDataTable() const;
   int getEffectiveRetentionTime() const { return std::max(m_retentionTime, 1); }
   int getRetentionType() const { return m_retentionType; }
   uint32_t getRetentionPolicyId() const { return m_retentionPolicyId; }
   bool isDataStorageEnabled() const { return m_retentionType != DC_RETENTION_NONE; }
   int16_t getAgentCacheMode();
   bool hasValue();
   bool hasAccess(uint32_t userId);
   uint32_t getRelatedObject() const { return m_relatedObject; }
   bool isDisabledByUser() { return (m_stateFlags & DCO_STATE_DISABLED_BY_USER) ? true : false; }
   SharedString getComments() const { return GetAttributeWithLock(m_comments, m_mutex); }
   time_t getThresholdDisableEndTime() const { return m_thresholdDisableEndTime; }

	bool matchClusterResource();
   bool isReadyForPolling(time_t currTime);
	bool isScheduledForDeletion() const { return m_scheduledForDeletion ? true : false; }
   void setLastPollTime(Timestamp lastPollTime) { m_lastPollTime = lastPollTime; }
   void setStatus(int status, bool generateEvent, bool userChange = false);
   void setBusyFlag() { m_busy = 1; }
   void clearBusyFlag();
   void setNextPollTime(time_t t) { m_nextPollTime = t; }
   void setTemplateId(uint32_t templateId, uint32_t dwItemId)
   {
      m_templateId = templateId;
      m_templateItemId = dwItemId;
      if (templateId == 0)
         m_flags &= ~DCF_TEMPLATE_OVERRIDE;   // override only makes sense while linked to template
   }
   void updateTimeIntervals() { lock(); updateTimeIntervalsInternal(); unlock(); }
   void fillSchedulingDataMessage(NXCPMessage *msg, uint32_t base) const;

   virtual void createMessage(NXCPMessage *pMsg);
   virtual void updateFromMessage(const NXCPMessage& msg);

   virtual void changeBinding(uint32_t newId, shared_ptr<DataCollectionOwner> newOwner, bool doMacroExpansion);

	virtual bool deleteAllData();
	virtual bool deleteEntry(Timestamp timestamp);

   virtual void getEventList(HashSet<uint32_t> *eventList) const = 0;
   virtual bool isUsingEvent(uint32_t eventCode) const = 0;
   virtual int getThresholdSeverity() const;
   virtual void getScriptDependencies(StringSet *dependencies) const;
   virtual json_t *toJson();
   virtual void updateFromImport(json_t *json, ImportContext *context = nullptr);

   virtual uint32_t updateFromJSON(json_t *json, bool create);

   NXSL_Value *createNXSLObject(NXSL_VM *vm) const;

   session_id_t processForcePoll();
   void requestForcePoll(session_id_t sessionId);
   bool isForcePollRequested() { return m_doForcePoll; }
	bool prepareForDeletion();

	uint16_t getInstanceDiscoveryMethod() const { return m_instanceDiscoveryMethod; }
	SharedString getInstanceDiscoveryData() const { return GetAttributeWithLock(m_instanceDiscoveryData, m_mutex); }
   int32_t getInstanceRetentionTime() const { return m_instanceRetentionTime; }
   StringObjectMap<InstanceDiscoveryData> *filterInstanceList(StringMap *instances);
   void setInstanceDiscoveryMethod(uint16_t method) { m_instanceDiscoveryMethod = method; }
   void setInstanceDiscoveryData(const TCHAR *data) { lock(); m_instanceDiscoveryData = data; unlock(); }
   void setInstanceFilter(const TCHAR *script);
   void setInstanceName(const TCHAR *instanceName) { lock(); m_instanceName = instanceName; unlock(); }
   SharedString getInstanceName() const { return GetAttributeWithLock(m_instanceName, m_mutex); }
   void expandInstance();
   time_t getInstanceGracePeriodStart() const { return m_instanceGracePeriodStart; }
   void setInstanceGracePeriodStart(time_t t) { m_instanceGracePeriodStart = t; }
   void setRelatedObject(uint32_t relatedObject) { m_relatedObject = relatedObject; }
   void setName(const TCHAR *name) { SetAttributeWithLock(m_name, SharedString(name), m_mutex); }
   void setDescription(const TCHAR *description) { SetAttributeWithLock(m_description, SharedString(description), m_mutex); }
   void setComments(const TCHAR *comments) { SetAttributeWithLock(m_comments, SharedString(comments), m_mutex); }
   void setUserTag(const TCHAR *userTag) { SetAttributeWithLock(m_userTag, SharedString(userTag), m_mutex); }
   void setSystemTag(const TCHAR *systemTag) { SetAttributeWithLock(m_systemTag, SharedString(systemTag), m_mutex); }
   void setSource(BYTE source) { m_source = source; }
   void setSnmpPort(uint16_t port) { m_snmpPort = port; }
   void setSnmpVersion(SNMP_Version version) { m_snmpVersion = version; }
   void setSourceNode(uint32_t sourceNode) { m_sourceNode = sourceNode; }
   void setPollingIntervalType(BYTE pollingScheduleType);
   void setPollingInterval(const TCHAR *interval);
   void setRetentionType(BYTE retentionType);
   void setRetentionPolicyId(uint32_t policyId);
   bool reapplyRetentionPolicy(uint32_t policyId);
   void setRetention(const TCHAR *retention);
   void setThresholdDisableEndTime(time_t thresholdDisableEndTime);
   uint32_t getFlags() const { return m_flags; }
   void setFlag(uint32_t flag) { lock(); m_flags |= flag; unlock(); }
   void clearFlag(uint32_t flag) { lock(); m_flags &= ~flag; unlock(); }
   SharedString getTransformationScriptSource() const { return GetAttributeWithLock(m_transformationScriptSource, m_mutex); }
   void setTransformationScript(const wchar_t *source) { lock(); setTransformationScriptInternal(source); unlock(); }

	static int m_defaultPollingInterval;

   static DCObjectStorageClass storageClassFromRetentionTime(int retentionTime);
   static const wchar_t *getStorageClassName(DCObjectStorageClass storageClass);
   static const wchar_t *getDataProviderName(int dataProvider);

   virtual SharedString getText() const override;
   virtual SharedString getAttribute(const TCHAR *attribute) const override;

   virtual json_t *createExportRecord() const = 0;
};

/**
 * Data collection item class
 */
class NXCORE_EXPORTABLE DCItem : public DCObject
{
   friend class DCObjectInfo;

protected:
   BYTE m_deltaCalculation;      // Delta calculation method
   BYTE m_dataType;
   BYTE m_transformedDataType;   // Data type after transformation
	int m_sampleCount;            // Number of samples required to calculate value
	ObjectArray<Threshold> *m_thresholds;
   uint32_t m_cacheSize;          // Number of items in cache
   uint32_t m_requiredCacheSize;
   ItemValue **m_ppValueCache;
   ItemValue m_prevRawValue;     // Previous raw value (used for delta calculation)
   uint64_t m_prevDeltaValue;    // Previous delta value for counter types
   Timestamp m_prevValueTimeStamp;
   bool m_cacheLoaded;
   bool m_anomalyDetected;
   AnomalySettings m_anomalySettings;  // Anomaly detection settings as configured by user
   AnomalySettings m_anomalyEffectiveSettings;  // Settings used for scoring (configured settings with LLM tuning applied)
   shared_ptr<AnomalyModel> m_anomalyModel;     // Trained model (nullptr if not trained yet)
   json_t *m_anomalyTuning;            // Settings suggested by LLM (nullptr if none)
   time_t m_anomalyProfileTimestamp;   // Time of last model training
   time_t m_anomalyBaselineStart;      // Data before this time is not used for training (0 if not set)
   AnomalyDetectorState m_anomalyState;
   AnomalyScore m_anomalyScore;        // Result of scoring last value
   time_t m_anomalyScoreTimestamp;     // Timestamp of last scored value
   time_t m_anomalyTrainingRequestTime;   // Time of last model training request made by the DCI itself
   bool m_anomalyTrainingFailed;       // Last model training failed because collected values could not be read
   bool m_anomalyHistoryInsufficient;  // Model was trained on all history that can be available and it has less days than required
   bool m_anomalyTuningPending;        // Request for LLM tuning is queued or being processed
   bool m_anomalyStateModified;        // Drift sums were changed since detector state was saved to database
   SharedString m_aiHint;              // Hint for LLM tuning of anomaly detection
	int m_multiplier;
	SharedString m_unitName;
	uint32_t m_mappingTableId;          // Mapping table for raw->display value mapping (0 = none)
	uint16_t m_snmpRawValueType;		// Actual SNMP raw value type for input transformation
	TCHAR m_predictionEngine[MAX_NPE_NAME_LEN];
   uint32_t m_allThresholdsRearmEvent; // Event to be generated when all thresholds are rearmed
   int32_t m_sampleSaveInterval;       // Save every N-th sample (1 = save all)
   int32_t m_sampleSaveCounter;        // Runtime counter for nth sample logic (not persisted)
   bool m_aggregationDisabled;         // Per-DCI aggregation opt-out
   int32_t m_hourlyRetention;          // Per-DCI hourly aggregate retention override (days), 0 = use default
   int32_t m_dailyRetention;           // Per-DCI daily aggregate retention override (days), 0 = use default
   int64_t m_aggregationWatermark;     // Earliest bucket start (ms) not yet rolled up; non-TSDB only

   DataCollectionError transform(ItemValue &value, int64_t elapsedTime);
   void checkThresholds(ItemValue &value, const shared_ptr<DCObject>& originalDci);
   uint32_t calculateRequiredCacheSize(const NetObj& owner) const;
   void updateCacheSizeInternal(bool allowLoad);
   void removeCachedValue(Timestamp timestamp);
   void clearCache();
   void clearInterfaceUtilization();

   bool hasScriptThresholds() const;
   Threshold *getThresholdById(uint32_t id) const;

   bool isNumeric() const
   {
      int dataType = getTransformedDataType();
      return (dataType != DCI_DT_STRING) && (dataType != DCI_DT_NULL);
   }
   void normalizeAnomalyDetectionFlags()
   {
      if (m_flags & DCF_ANOMALY_LLM_TUNING)
         m_flags |= DCF_DETECT_ANOMALIES;   // LLM tuning makes sense only for enabled anomaly detection
   }
   void setAnomalyProfileInternal(const shared_ptr<AnomalyModel>& model, json_t *tuning, time_t timestamp);
   void setAnomalyProfileFromJson(json_t *profile, time_t timestamp);
   void updateAnomalyEffectiveSettings();
   void onAnomalyConfigurationChange();
   void clearAnomalyScore();
   void requestAnomalyModelTraining();
   void checkForAnomaly(Timestamp timestamp, const ItemValue& value);
   void saveAnomalyDetectorState();
   uint32_t getAnomalyTrainingIssues() const;
   void addAnomalyEventParameters(EventBuilder *builder, const Threshold& threshold) const;
   json_t *createAnomalyProfileDocument() const;
   json_t *anomalyScoreToJson() const;
   json_t *anomalyDetectionToJson() const;
   void addAnomalyModelStateToJson(json_t *json) const;
   bool isAnomalyModelLearning() const { return (m_anomalyModel == nullptr) || m_anomalyModel->isLearning(m_anomalyEffectiveSettings); }

   void markLastThresholdEvent(uint32_t thresholdId, int severity, const wchar_t *message)
   {
      lock();
      Threshold *t = getThresholdById(thresholdId);
      if (t != nullptr)
         t->markLastEvent(severity, message);
      unlock();
   }

	virtual bool isCacheLoaded() override;
   virtual shared_ptr<DCObjectInfo> createDescriptorInternal() const override;
   virtual void clearRelatedObjectData() override;

   using DCObject::updateFromMessage;

   DataCollectionError processNewValue(Timestamp timestamp, const wchar_t *value, bool *updateStatus, bool allowPastDataPoints, const SampleAttributes *attributes);

public:
   DCItem(const DCItem *src, bool shadowCopy, bool copyThresholds = true);
   DCItem(DB_HANDLE hdb, DB_STATEMENT *preparedStatements, DB_RESULT hResult, int row, const shared_ptr<DataCollectionOwner>& owner, bool useStartupDelay);
   DCItem(uint32_t id, const TCHAR *name, int source, int dataType, BYTE scheduleType, const TCHAR *pollingInterval,
         BYTE retentionType, const TCHAR *retentionTime, const shared_ptr<DataCollectionOwner>& owner,
         const TCHAR *description = nullptr, const TCHAR *systemTag = nullptr, uint32_t retentionPolicyId = DEFAULT_RETENTION_POLICY_ID);
	DCItem(ConfigEntry *config, const shared_ptr<DataCollectionOwner>& owner, bool nxslV5, ImportContext *context = nullptr);
   DCItem(json_t *json, const shared_ptr<DataCollectionOwner>& owner, ImportContext *context = nullptr);
   virtual ~DCItem();

   virtual DCObject *clone() const override;

	virtual int getType() const override { return DCO_TYPE_ITEM; }

   virtual void updateFromTemplate(DCObject *dcObject) override;
   virtual void updateFromImport(ConfigEntry *config, bool nxslV5, ImportContext *context = nullptr) override;
   virtual void updateFromImport(json_t *json, ImportContext *context = nullptr) override;

   virtual bool saveToDatabase(DB_HANDLE hdb) override;
   virtual void deleteFromDatabase() override;
   virtual bool loadThresholdsFromDB(DB_HANDLE hdb, DB_STATEMENT *preparedStatements) override;
   virtual void loadCache() override;

   void updateCacheSize()
   {
      lock();
      updateCacheSizeInternal(true);
      unlock();
   }
   void reloadCache(bool forceReload);

   int getDataType() const { return m_dataType; }
   int getTransformedDataType() const { return (m_transformedDataType != DCI_DT_NULL) ? m_transformedDataType : m_dataType; }
   int getNXSLDataType() const;
   int getDeltaCalculationMethod() const { return m_deltaCalculation; }
	bool isInterpretSnmpRawValue() const { return (m_flags & DCF_RAW_VALUE_OCTET_STRING) ? true : false; }
	uint16_t getSnmpRawValueType() const { return m_snmpRawValueType; }
	bool hasActiveThreshold() const;
   virtual int getThresholdSeverity() const override;
	int getSampleCount() const { return m_sampleCount; }
	int32_t getSampleSaveInterval() const { return m_sampleSaveInterval; }
	const TCHAR *getPredictionEngine() const { return m_predictionEngine; }
	int getMultiplier() const { return m_multiplier; }
	int getUseMultiplier() const { return (m_flags & DCF_MULTIPLIERS_MASK) >> 16; }
	SharedString getUnitName() const { return GetAttributeWithLock(m_unitName, m_mutex); }
	uint32_t getMappingTableId() const { return m_mappingTableId; }
	bool isAnomalyDetectionEnabled() const { return ((m_flags & DCF_DETECT_ANOMALIES) != 0) && isNumeric(); }
	bool isAnomalyTuningEnabled() const { return (m_flags & DCF_ANOMALY_LLM_TUNING) != 0; }
	bool isAnomalyDetected() const { return m_anomalyDetected; }
	AnomalyScore getAnomalyScore() const { return GetAttributeWithLock(m_anomalyScore, m_mutex); }
	AnomalySettings getAnomalySettings() const { return GetAttributeWithLock(m_anomalySettings, m_mutex); }
	AnomalySettings getAnomalyEffectiveSettings() const { return GetAttributeWithLock(m_anomalyEffectiveSettings, m_mutex); }
	shared_ptr<AnomalyModel> getAnomalyModel() const { return GetAttributeWithLock(m_anomalyModel, m_mutex); }
	json_t *getAnomalyTuning() const;
	json_t *anomalyDetectionStateToJson() const;
	time_t getAnomalyProfileTimestamp() const { return m_anomalyProfileTimestamp; }
	time_t getAnomalyBaselineStart() const { return m_anomalyBaselineStart; }
	SharedString getAIHint() const { return GetAttributeWithLock(m_aiHint, m_mutex); }

	bool isAggregationDisabled() const { return m_aggregationDisabled; }
	int32_t getHourlyRetention() const { return m_hourlyRetention; }
	int32_t getDailyRetention() const { return m_dailyRetention; }
   int32_t getEffectiveHourlyRetention() const { return (m_hourlyRetention > 0) ? m_hourlyRetention : GetRetentionPolicyValue(m_retentionPolicyId, RetentionPolicyValue::HOURLY_AGGREGATES); }
   int32_t getEffectiveDailyRetention() const { return (m_dailyRetention > 0) ? m_dailyRetention : GetRetentionPolicyValue(m_retentionPolicyId, RetentionPolicyValue::DAILY_AGGREGATES); }
	int64_t getAggregationWatermark() const { return m_aggregationWatermark; }
	bool isAggregationEligible() const;
	bool isHourlyAggregationEligible() const;
	bool isAggregationActive(bool globalEnabled) const;
	void pushBackAggregationWatermark(int64_t timestampMs);
	bool tryAdvanceAggregationWatermark(int64_t expectedStart, int64_t newWatermark, int64_t *currentOut);
	bool setInitialAggregationWatermark(int64_t timestampMs);

	void setAnomalyProfile(const shared_ptr<AnomalyModel>& model, json_t *tuning, bool insufficientHistory);
	void setAnomalyTuning(json_t *tuning);
	void setAnomalyDetectionFlags(uint32_t flags);
	bool updateAnomalySettings(json_t *update);
	void setAnomalyTrainingFailed(bool failed) { m_anomalyTrainingFailed = failed; }
	bool startAnomalyTuningRequest();
	void endAnomalyTuningRequest() { m_anomalyTuningPending = false; }
	bool saveAnomalyProfileToDatabase();
	time_t startNewAnomalyBaseline();
	void reloadAnomalyProfile(json_t *profile, time_t timestamp, time_t baselineStart, json_t *detectorState);

	uint64_t getCacheMemoryUsage() const;

   DataCollectionError processNewValue(Timestamp timestamp, const wchar_t *value, bool *updateStatus, bool allowPastDataPoints)
   {
      return processNewValue(timestamp, value, updateStatus, allowPastDataPoints, nullptr);
   }
   bool processNewValue(Timestamp timestamp, double value, const SampleAttributes& attributes);
   void feedValueFromPeer(Timestamp timestamp, const wchar_t *rawValue, const wchar_t *transformedValue, bool storedInDb, bool anomalyDetected);

   virtual void processNewError(DataCollectionError error, Timestamp timestamp) override;
   virtual void saveStateBeforeMaintenance() override;
   virtual void generateEventsAfterMaintenance() override;

   virtual void fillLastValueSummaryMessage(NXCPMessage *bsg, uint32_t baseId,const TCHAR *column = nullptr, const TCHAR *instance = nullptr) override;
   virtual void fillLastValueMessage(NXCPMessage *msg) override;
   virtual json_t *lastValueToJSON() override;

   NXSL_Value *getValueForNXSL(NXSL_VM *vm, int function, int sampleCount);
   NXSL_Value *getRawValueForNXSL(NXSL_VM *vm);
   String getLastValue();
   ItemValue *getInternalLastValue();
   TCHAR *getAggregateValue(AggregationFunction func, time_t periodStart, time_t periodEnd);

   virtual void createMessage(NXCPMessage *msg) override;
   bool updateFromMessage(const NXCPMessage& msg, uint32_t *numMaps, uint32_t **mapIndex, uint32_t **mapId);
   void fillMessageWithThresholds(NXCPMessage *msg);
   void reloadThresholdState(DB_RESULT hResult, const std::map<uint32_t, int>& rows);

   virtual void changeBinding(uint32_t newId, shared_ptr<DataCollectionOwner> newOwner, bool doMacroExpansion) override;

	virtual bool deleteAllData() override;
   virtual bool deleteEntry(Timestamp timestamp) override;

   virtual void getEventList(HashSet<uint32_t> *eventList) const override;
   virtual bool isUsingEvent(uint32_t eventCode) const override;
   virtual void getScriptDependencies(StringSet *dependencies) const override;
   virtual json_t *toJson() override;
   virtual json_t *createExportRecord() const override;
   virtual uint32_t updateFromJSON(json_t *json, bool create) override;

	int getThresholdCount() const { return (m_thresholds != nullptr) ? m_thresholds->size() : 0; }
   Threshold *getThreshold(int index) const { return (m_thresholds != nullptr && index >= 0 && index < m_thresholds->size()) ? m_thresholds->get(index) : nullptr; }
   uint32_t getAllThresholdRearmEvent() const { return m_allThresholdsRearmEvent; }
   uint32_t postThresholdRepeatEvent(uint32_t thresholdId, uint64_t activationSequence);
   uint32_t scheduleThresholdRepeatEvents();
   void addThreshold(Threshold *pThreshold);
   bool deleteThresholdById(uint32_t thresholdId);
   void deleteAllThresholds();

	void setUnitName(const SharedString &unitName) { SetAttributeWithLock(m_unitName, unitName, m_mutex); }
	void setAllThresholdsFlag(BOOL bFlag) { if (bFlag) m_flags |= DCF_ALL_THRESHOLDS; else m_flags &= ~DCF_ALL_THRESHOLDS; }
	void setDeltaCalculation(BYTE method) { m_deltaCalculation = method; }
	void setSampleCount(int count) { m_sampleCount = count; }
	void setMultiplier(int multiplier) { m_multiplier = multiplier; }
	void setMappingTableId(uint32_t id) { m_mappingTableId = id; }
	void setDataType(BYTE dataType) { m_dataType = dataType; }

	void prepareForRecalc();
	DataCollectionError recalculateValue(ItemValue &value);

   static bool testTransformation(DataCollectionTarget *object, const shared_ptr<DCObjectInfo>& dcObjectInfo,
            const TCHAR *script, const TCHAR *value, NXSL_SecurityContext *securityContext, TCHAR *buffer, size_t bufSize);
};

/**
 * Table column definition
 */
class NXCORE_EXPORTABLE DCTableColumn
{
private:
	TCHAR m_name[MAX_COLUMN_NAME];
   TCHAR *m_displayName;
	SNMP_ObjectId m_snmpOid;
	uint16_t m_flags;

public:
	DCTableColumn(const DCTableColumn *src);
	DCTableColumn(const NXCPMessage& msg, uint32_t baseId);
	DCTableColumn(DB_RESULT hResult, int row);
   DCTableColumn(ConfigEntry *e);
   DCTableColumn(json_t *json);
	~DCTableColumn();

	const TCHAR *getName() const { return m_name; }
   void setName(const TCHAR *name) { _tcslcpy(m_name, name, MAX_COLUMN_NAME); }
   const TCHAR *getDisplayName() const { return (m_displayName != nullptr) ? m_displayName : m_name; }
   uint16_t getFlags() const { return m_flags; }
   int getDataType() const { return TCF_GET_DATA_TYPE(m_flags); }
   int getAggregationFunction() const { return TCF_GET_AGGREGATION_FUNCTION(m_flags); }
	const SNMP_ObjectId& getSnmpOid() const { return m_snmpOid; }
   bool isInstanceColumn() const { return (m_flags & TCF_INSTANCE_COLUMN) != 0; }
   bool isConvertSnmpStringToHex() const { return (m_flags & TCF_SNMP_HEX_STRING) != 0; }

   void fillMessage(NXCPMessage *msg, uint32_t baseId) const;
   json_t *toJson() const;
   json_t *createExportRecord() const;
};

/**
 * Condition for table DCI threshold
 */
class NXCORE_EXPORTABLE DCTableCondition
{
private:
   TCHAR *m_column;
   int m_operation;
   ItemValue m_value;

public:
   DCTableCondition(const TCHAR *column, int operation, const TCHAR *value);
   DCTableCondition(DCTableCondition *src);
   ~DCTableCondition();

   bool check(Table *value, int row);

   const TCHAR *getColumn() const { return m_column; }
   int getOperation() const { return m_operation; }
   const TCHAR *getValue() const { return m_value.getString(); }

   json_t *toJson() const;
   json_t *createExportRecord() const;

   bool equals(DCTableCondition *c) const;
};

/**
 * Condition group for table DCI threshold
 */
class NXCORE_EXPORTABLE DCTableConditionGroup
{
private:
   ObjectArray<DCTableCondition> *m_conditions;

public:
   DCTableConditionGroup();
   DCTableConditionGroup(const NXCPMessage& msg, uint32_t *baseId);
   DCTableConditionGroup(DCTableConditionGroup *src);
   DCTableConditionGroup(ConfigEntry *e);
   DCTableConditionGroup(json_t *json);
   ~DCTableConditionGroup();

   void addCondition(DCTableCondition *c) { m_conditions->add(c); }

   const ObjectArray<DCTableCondition> *getConditions() const { return m_conditions; }

   uint32_t fillMessage(NXCPMessage *msg, uint32_t baseId) const;
   json_t *toJson() const;
   json_t *createExportRecord() const;

   bool equals(DCTableConditionGroup *g) const;

   bool check(Table *value, int row);
};

/**
 * Threshold instance
 */
class NXCORE_EXPORTABLE DCTableThresholdInstance
{
private:
   TCHAR *m_name;
   int m_matchCount;
   int m_clearMatchCount;
   bool m_active;
   int m_row;

public:
   DCTableThresholdInstance(const TCHAR *name, int matchCount, bool active, int row);
   DCTableThresholdInstance(const DCTableThresholdInstance *src);
   ~DCTableThresholdInstance();

   const TCHAR *getName() const { return m_name; }
   int getMatchCount() const { return m_matchCount; }
   int getClearMatchCount() const { return m_clearMatchCount; }
   int getRow() const { return m_row; }
   bool isActive() const { return m_active; }
   void updateRow(int row) { m_row = row; }

   void incMatchCount() { m_matchCount++; }
   void incClearMatchCount() { m_clearMatchCount++; }
   void resetClearMatchCount() { m_clearMatchCount = 0; }
   void setActive() { m_active = true; }
};

class DCTable;

/**
 * Threshold definition for tabe DCI
 */
class NXCORE_EXPORTABLE DCTableThreshold
{
private:
   uint32_t m_id;
   ObjectArray<DCTableConditionGroup> m_groups;
   uint32_t m_activationEvent;
   uint32_t m_deactivationEvent;
   int m_sampleCount;
   int m_deactivationSampleCount;
   StringObjectMap<DCTableThresholdInstance> m_instances;
   StringObjectMap<DCTableThresholdInstance> m_instancesBeforeMaint;

   void loadConditions(DB_HANDLE hdb);
   void loadInstances(DB_HANDLE hdb);
   bool saveInstances(DB_HANDLE hdb) const;

   DCTableThresholdInstance *findInstance(const TCHAR *instance, bool originalList)
   {
      return originalList ? m_instances.get(instance) : m_instancesBeforeMaint.get(instance);
   }

   void eventGenerationCallback(const TCHAR *key, const DCTableThresholdInstance *value, DCTable *table, bool originalList);

public:
   DCTableThreshold();
   DCTableThreshold(DB_HANDLE hdb, DB_RESULT hResult, int row);
   DCTableThreshold(const NXCPMessage& msg, uint32_t *baseId);
   DCTableThreshold(const DCTableThreshold *src, bool shadowCopy);
   DCTableThreshold(ConfigEntry *e);
   DCTableThreshold(json_t *json);

   void copyState(DCTableThreshold *src);

   ThresholdCheckResult check(Table *value, int row, const TCHAR *instance);
   StringList removeMissingInstances(const StringList &instanceList);
   void saveStateBeforeMaintenance();
   void generateEventsAfterMaintenance(DCTable *table);

   bool saveToDatabase(DB_HANDLE hdb, uint32_t tableId, int seq) const;
   bool saveInstanceState() const;
   void loadInstances(DB_RESULT hResult, int first, int last);
   uint32_t fillMessage(NXCPMessage *msg, uint32_t baseId) const;

   json_t *createExportRecord() const;
   json_t *toJson() const;

   bool equals(const DCTableThreshold *t) const;

   uint32_t getId() const { return m_id; }
   void setId(uint32_t id) { m_id = id; }
   uint32_t getActivationEvent() const { return m_activationEvent; }
   uint32_t getDeactivationEvent() const { return m_deactivationEvent; }
   int getSampleCount() const { return m_sampleCount; }
   int getDeactivationSampleCount() const { return m_deactivationSampleCount; }
   StringBuffer getConditionAsText() const;

   bool isActive() const
   {
      return m_instances.findElement([] (const TCHAR *key, const void *value, void *context) { return static_cast<const DCTableThresholdInstance*>(value)->isActive(); }, nullptr);
   }

   bool isUsingEvent(uint32_t eventCode) const { return (eventCode == m_activationEvent || eventCode == m_deactivationEvent); }
};

/**
 * Tabular data collection object
 */
class NXCORE_EXPORTABLE DCTable : public DCObject
{
   friend class DCObjectInfo;

protected:
	ObjectArray<DCTableColumn> *m_columns;
   ObjectArray<DCTableThreshold> *m_thresholds;
	shared_ptr<Table> m_lastValue;

   DataCollectionError transform(const shared_ptr<Table>& value);
   void checkThresholds(Table *value);

   bool loadThresholds(DB_HANDLE hdb);
   bool saveThresholds(DB_HANDLE hdb);

public:
   DCTable(const DCTable *src, bool shadowCopy);
   DCTable(uint32_t id, const TCHAR *name, int source, BYTE scheduleType, const TCHAR *pollingInterval,
         BYTE retentionType, const TCHAR *retentionTime, const shared_ptr<DataCollectionOwner>& owner,
         const TCHAR *description = nullptr, const TCHAR *systemTag = nullptr, uint32_t retentionPolicyId = DEFAULT_RETENTION_POLICY_ID);
   DCTable(DB_HANDLE hdb, DB_STATEMENT *preparedStatements, DB_RESULT hResult, int row, const shared_ptr<DataCollectionOwner>& owner, bool useStartupDelay);
   DCTable(ConfigEntry *config, const shared_ptr<DataCollectionOwner>& owner, bool nxslV5, ImportContext *context = nullptr);
   DCTable(json_t *json, const shared_ptr<DataCollectionOwner>& owner, ImportContext *context = nullptr);
	virtual ~DCTable();

	virtual DCObject *clone() const override;

	virtual int getType() const override { return DCO_TYPE_TABLE; }

   virtual void updateFromTemplate(DCObject *dcObject) override;
   virtual void updateFromImport(ConfigEntry *config, bool nxslV5, ImportContext *context = nullptr) override;
   virtual void updateFromImport(json_t *json, ImportContext *context = nullptr) override;

   virtual bool saveToDatabase(DB_HANDLE hdb) override;
   virtual void deleteFromDatabase() override;
   virtual void loadCache() override;

   virtual void processNewError(DataCollectionError error, Timestamp timestamp) override;
   virtual void saveStateBeforeMaintenance() override;
   virtual void generateEventsAfterMaintenance() override;

   virtual void createMessage(NXCPMessage *msg) override;
   virtual void updateFromMessage(const NXCPMessage& msg) override;

	virtual bool deleteAllData() override;
   virtual bool deleteEntry(Timestamp timestamp) override;

   virtual void getEventList(HashSet<uint32_t> *eventList) const override;
   virtual bool isUsingEvent(uint32_t eventCode) const override;
   virtual json_t *toJson() override;
   virtual json_t *createExportRecord() const override;
   virtual uint32_t updateFromJSON(json_t *json, bool create) override;

   DataCollectionError processNewValue(Timestamp timestamp, const shared_ptr<Table>& value, bool *updateStatus, bool allowPastDataPoints);

   virtual void fillLastValueSummaryMessage(NXCPMessage *bsg, uint32_t baseId,const TCHAR *column = nullptr, const TCHAR *instance = nullptr) override;
   virtual void fillLastValueMessage(NXCPMessage *msg) override;
   virtual json_t *lastValueToJSON() override;

   virtual shared_ptr<DCObjectInfo> createDescriptorInternal() const override;

   int getColumnDataType(const TCHAR *name) const;
   virtual int getThresholdSeverity() const override;
   const ObjectArray<DCTableColumn>& getColumns() const { return *m_columns; }
   shared_ptr<Table> getLastValue(Timestamp *timestamp = nullptr);
   void getThresholdIdList(IntegerArray<uint32_t> *idList) const;
   void reloadThresholdState(DB_RESULT hResult, const std::map<uint32_t, std::pair<int, int>>& ranges);
   int getThresholdCount() const { return (m_thresholds != nullptr) ? m_thresholds->size() : 0; }
   DCTableThreshold *getThreshold(int index) const { return (m_thresholds != nullptr && index >= 0 && index < m_thresholds->size()) ? m_thresholds->get(index) : nullptr; }

   void mergeValues(Table *dest, Table *src, int count) const;

   void updateResultColumns(const shared_ptr<Table>& t) const;
};

/**
 * Data collection object information (for NXSL)
 */
class NXCORE_EXPORTABLE DCObjectInfo
{
   friend class DCObject;
   friend class DCItem;
   friend class DCTable;

private:
   uint32_t m_id;
   uint32_t m_ownerId;
   uint32_t m_templateId;
   uint32_t m_templateItemId;
   uint32_t m_flags;
   int m_type;
   TCHAR m_name[MAX_ITEM_NAME];
   TCHAR m_description[MAX_DB_STRING];
   TCHAR m_systemTag[MAX_DCI_TAG_LENGTH];
   TCHAR m_userTag[MAX_DCI_TAG_LENGTH];
   TCHAR m_instanceName[MAX_DB_STRING];
   TCHAR *m_instanceData;
   TCHAR *m_comments;
   SharedString m_unitName;
   int m_multiplier;
   uint32_t m_mappingTableId;
   int m_dataType;
   int m_transformedDataType;
   int m_origin;
   int m_status;
   uint32_t m_errorCount;
   int32_t m_pollingInterval;
   int32_t m_pollingScheduleType;
   StringList m_pollingSchedules;
   int32_t m_retentionTime;
   int m_retentionType;
   uint32_t m_retentionPolicyId;
   Timestamp m_lastPollTime;
   Timestamp m_lastCollectionTime;
   bool m_hasActiveThreshold;
   int m_thresholdSeverity;
   uint32_t m_relatedObject;
   time_t m_thresholdDisableEndTime;

public:
   DCObjectInfo(const DCObject& object);
   DCObjectInfo(const NXCPMessage& msg, const DCObject *object);
   ~DCObjectInfo();

   uint32_t getId() const { return m_id; }
   uint32_t getTemplateId() const { return m_templateId; }
   uint32_t getTemplateItemId() const { return m_templateItemId; }
   uint32_t getFlags() const { return m_flags; }
   int getType() const { return m_type; }
   const TCHAR *getName() const { return m_name; }
   const TCHAR *getDescription() const { return m_description; }
   const TCHAR *getSystemTag() const { return m_systemTag; }
   const TCHAR *getUserTag() const { return m_userTag; }
   const TCHAR *getInstanceName() const { return m_instanceName; }
   const TCHAR *getInstanceData() const { return m_instanceData; }
   const TCHAR *getComments() const { return m_comments; }
   int getDataType() const { return m_dataType; }
   int getTransformedDataType() const { return m_transformedDataType; }
   uint32_t getMappingTableId() const { return m_mappingTableId; }
   int getOrigin() const { return m_origin; }
   int getStatus() const { return m_status; }
   uint32_t getErrorCount() const { return m_errorCount; }
   int32_t getPollingInterval() const { return m_pollingInterval; }
   int32_t getPollingScheduleType() const { return m_pollingScheduleType; }
   const StringList& getPollingSchedules() const { return m_pollingSchedules; }
   int32_t getRetentionTime() const { return m_retentionTime; }
   int getRetentionType() const { return m_retentionType; }
   uint32_t getRetentionPolicyId() const { return m_retentionPolicyId; }
   Timestamp getLastPollTime() const { return m_lastPollTime; }
   Timestamp getLastCollectionTime() const { return m_lastCollectionTime; }
   uint32_t getOwnerId() const { return m_ownerId; }
   bool hasActiveThreshold() const { return m_hasActiveThreshold; }
   int getThresholdSeverity() const { return m_thresholdSeverity; }
   uint32_t getRelatedObject() const { return m_relatedObject; }
   time_t getThresholdDisableEndTime() const { return m_thresholdDisableEndTime; }

   String formatValue(const TCHAR *value, const StringList *parameters) const;
};

/**
 * NXSL exit codes
 */
extern uuid g_nxslExitDCError;
extern uuid g_nxslExitDCNotSupported;
extern uuid g_nxslExitDCNoSuchInstance;
extern uuid g_nxslExitDCInvalidData;

/**
 * Convert NXSL exit code GUID to data collection status code
 */
static inline DataCollectionError NXSLExitCodeToDCE(const uuid& exitCode, DataCollectionError defaultValue = DCE_SUCCESS)
{
   if (exitCode.equals(g_nxslExitDCNoSuchInstance))
      return DCE_NO_SUCH_INSTANCE;
   if (exitCode.equals(g_nxslExitDCNotSupported))
      return DCE_NOT_SUPPORTED;
   if (exitCode.equals(g_nxslExitDCError))
      return DCE_COLLECTION_ERROR;
   if (exitCode.equals(g_nxslExitDCInvalidData))
      return DCE_INVALID_DATA;
   return defaultValue;
}

/**
 * Translate DCI error code into RCC
 */
static inline uint32_t RCCFromDCIError(DataCollectionError error)
{
   switch(error)
   {
      case DCE_SUCCESS:
         return RCC_SUCCESS;
      case DCE_COMM_ERROR:
         return RCC_COMM_FAILURE;
      case DCE_NO_SUCH_INSTANCE:
         return RCC_NO_SUCH_INSTANCE;
      case DCE_NOT_SUPPORTED:
         return RCC_DCI_NOT_SUPPORTED;
      case DCE_COLLECTION_ERROR:
         return RCC_AGENT_ERROR;
      case DCE_ACCESS_DENIED:
         return RCC_ACCESS_DENIED;
      case DCE_INVALID_DATA:
         return RCC_INVALID_DATA;
      default:
         return RCC_SYSTEM_FAILURE;
   }
}

/**
 * Functions
 */
void InitDataCollector();
void GetItemData(DataCollectionTarget *dcTarget, const DCItem& dci, wchar_t *buffer, uint32_t *error);
void WriteFullParamListToMessage(NXCPMessage *msg, int origin, uint16_t flags);
void WriteFullListListToMessage(NXCPMessage *msg);
ObjectArray<AgentParameterDefinition> *GetFullAgentParameterList(int origin);
ObjectArray<AgentTableDefinition> *GetFullAgentTableList();
ObjectArray<AgentListDefinition> *GetFullAgentListList();

/**
 * Source of agent and device driver metric lists for an object
 */
enum class MetricListSource
{
   INCOMPATIBLE,  // object class does not have metric lists
   NODE,          // lists of a single node (may be unresolved)
   ALL_NODES      // merged lists of all nodes (templates and clusters)
};

MetricListSource GetMetricListSource(NetObj& object, shared_ptr<Node> *node);
json_t NXCORE_EXPORTABLE *GetAvailableMetricsAsJson(NetObj& object, int origin);
int GetDCObjectType(uint32_t nodeId, uint32_t dciId);

bool ParseModbusMetric(const TCHAR *metric, uint16_t *unitId, const TCHAR **source, int *address, const TCHAR **conversion);

void CalculateItemValueDiff(ItemValue *result, int dataType, const ItemValue &value1, const ItemValue &value2);
void CalculateItemValueAverage(ItemValue *result, int dataType, const ItemValue * const *valueList, size_t sampleCount);
void CalculateItemValueMeanDeviation(ItemValue *result, int dataType, const ItemValue * const *valueList, size_t sampleCount);
void CalculateItemValueTotal(ItemValue *result, int dataType, const ItemValue *const *valueList, size_t sampleCount);
void CalculateItemValueMin(ItemValue *result, int dataType, const ItemValue *const *valueList, size_t sampleCount);
void CalculateItemValueMax(ItemValue *result, int dataType, const ItemValue *const *valueList, size_t sampleCount);

json_t *DetectAnomalies(const DataCollectionTarget& owner, uint32_t dciId, time_t timeFrom, time_t timeTo, const std::vector<std::pair<time_t, time_t>>& labels);
AnomalyDetectionMode GetAnomalyTrainingMode(const AnomalySettings& settings, json_t *tuning);
void TrainAnomalyModelAsync(uint32_t dciId, uint32_t ownerId);
void NXCORE_EXPORTABLE RegenerateAnomalyProfileAsync(uint32_t dciId, uint32_t ownerId);
bool ReloadAnomalyProfiles();

DataCollectionError GetQueueStatistics(const wchar_t *parameter, StatisticType type, wchar_t *value);
void GetAllQueueStatistics(Table *table);

uint64_t GetDCICacheMemoryUsage();
void FindScriptMacrosInText(const wchar_t *origin, StringSet *dependencies);
void AddScriptDependencies(StringSet *dependencies, const TCHAR *name);
void AddScriptDependencies(StringSet *dependencies, const NXSL_Program *script);

/**
 * V5 collected data migration progress
 */
struct V5DataMigrationStatus
{
   int workers;            // Size of migration worker pool
   int busyWorkers;        // Workers currently executing a migration chunk (not waiting on pause or throttle)
   int remainingObjects;   // Objects with v5 tables not yet processed in current sweep
   int completedObjects;   // Objects fully migrated since server start
};

/**
 * V5 collected data migration
 */
void StartV5DataMigration();
void StopV5DataMigration();
void PauseV5DataMigration();
void ResumeV5DataMigration();
bool PauseV5DataMigrationByOperator();
bool ResumeV5DataMigrationByOperator();
bool IsV5DataMigrationPaused();
bool IsV5DataMigrationPausedByOperator();
bool IsV5DataMigrationActive();
void GetV5DataMigrationStatus(V5DataMigrationStatus *status);

/**
 * Threshold runtime state
 */
bool NXCORE_EXPORTABLE ReloadThresholdStates();

class GenericClientSession;


/**
 * Named DCI retention policy (all retention values are in days)
 */
class NXCORE_EXPORTABLE RetentionPolicy
{
private:
   uint32_t m_id;
   wchar_t m_name[64];
   wchar_t m_description[256];
   int32_t m_retentionTime;
   int32_t m_hourlyRetention;
   int32_t m_dailyRetention;

public:
   RetentionPolicy(DB_RESULT hResult, int row);
   RetentionPolicy(const NXCPMessage& msg);
   RetentionPolicy();

   uint32_t getId() const { return m_id; }
   const wchar_t *getName() const { return m_name; }
   const wchar_t *getDescription() const { return m_description; }
   int32_t getRetentionTime() const { return m_retentionTime; }
   int32_t getHourlyRetention() const { return m_hourlyRetention; }
   int32_t getDailyRetention() const { return m_dailyRetention; }

   void setId(uint32_t id) { m_id = id; }
   void setName(const wchar_t *name) { wcslcpy(m_name, name, 64); }

   void fillMessage(NXCPMessage *msg, uint32_t baseId) const;
   json_t *toJson() const;
   bool updateFromJson(json_t *json);
   bool saveToDatabase() const;
};

void LoadRetentionPolicies();
uint32_t NXCORE_EXPORTABLE ModifyRetentionPolicy(const RetentionPolicy& policy, uint32_t *policyId, GenericClientSession *session);
uint32_t NXCORE_EXPORTABLE DeleteRetentionPolicy(uint32_t id, GenericClientSession *session);
void NXCORE_EXPORTABLE FillRetentionPolicyListMessage(NXCPMessage *msg);
json_t NXCORE_EXPORTABLE *GetRetentionPoliciesAsJson();
unique_ptr<RetentionPolicy> NXCORE_EXPORTABLE FindRetentionPolicyById(uint32_t id);
uint32_t NXCORE_EXPORTABLE FindRetentionPolicyByName(const wchar_t *name);
bool ImportRetentionPolicy(json_t *config, bool overwrite, ImportContext *context);

uint32_t NXCORE_EXPORTABLE CheckSourceNodeAccess(uint32_t nodeId, uint32_t userId);
uint32_t NXCORE_EXPORTABLE CheckDataSourceAccess(uint32_t objectId, uint32_t userId);

/**
 * DCI data aggregation
 */
void CleanDCIAggregates(DB_HANDLE hdb);
void ReconcileTSDBAggregation();
void UpdateTSDBAggregateRetention();
void ReconcileNonTSDBAggregation();

/**
 * Get database-specific expression for converting v5 second-precision timestamp to milliseconds.
 * The v5 tables store timestamps as 32-bit integers; multiplying directly by 1000 overflows on
 * databases with strict 32-bit integer arithmetic (PostgreSQL, MS SQL, DB2).
 */
static inline const wchar_t *V5TimestampToMs(bool tdata)
{
   switch(g_dbSyntax)
   {
      case DB_SYNTAX_MYSQL:
         return tdata ? L"CAST(tdata_timestamp AS SIGNED)*1000" : L"CAST(idata_timestamp AS SIGNED)*1000";
      case DB_SYNTAX_ORACLE:
         return tdata ? L"tdata_timestamp*1000" : L"idata_timestamp*1000";
      default:
         return tdata ? L"CAST(tdata_timestamp AS bigint)*1000" : L"CAST(idata_timestamp AS bigint)*1000";
   }
}

/**
 * DCI cache loader queue
 */
extern SharedObjectQueue<DCObjectInfo> g_dciCacheLoaderQueue;

#endif   /* _nms_dcoll_h_ */
