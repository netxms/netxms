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
** File: nms_events.h
**
**/

#ifndef _nms_events_h_
#define _nms_events_h_

#include <nxevent.h>
#include <nxcore_schedule.h>
#include <atomic>

/**
 * Event origins
 */
enum class EventOrigin
{
   SYSTEM = 0,
   AGENT = 1,
   CLIENT = 2,
   SYSLOG = 3,
   SNMP = 4,
   NXSL = 5,
   REMOTE_SERVER = 6,
   WINDOWS_EVENT = 7,
   OPENTELEMETRY = 8
};

/**
 * Symbolic name for event origin
 */
static inline const char *EventOriginName(EventOrigin origin)
{
   static const char *names[] = { "SYSTEM", "AGENT", "CLIENT", "SYSLOG", "SNMP", "NXSL", "REMOTE_SERVER", "WINDOWS_EVENT", "OPENTELEMETRY" };
   int index = static_cast<int>(origin);
   return ((index >= 0) && (index < static_cast<int>(sizeof(names) / sizeof(names[0])))) ? names[index] : "UNKNOWN";
}

/**
 * Max downtime tag length (including terminating character)
 */
#define MAX_DOWNTIME_TAG_LENGTH  16

/**
 * Maximum value for alarm flap detection threshold in event processing rule
 */
#define MAX_ALARM_FLAP_COUNT     10000u

/**
 * Script execution contexts
 */
#define SCRIPT_CONTEXT_ACTION       _T("Action")
#define SCRIPT_CONTEXT_AGENT_CFG    _T("Agent configuration")
#define SCRIPT_CONTEXT_ALARM        _T("Alarm")
#define SCRIPT_CONTEXT_ASSET_MGMT   _T("Asset management")
#define SCRIPT_CONTEXT_AUTOBIND     _T("Autobind")
#define SCRIPT_CONTEXT_BIZSVC       _T("Business service")
#define SCRIPT_CONTEXT_CLIENT       _T("Client")
#define SCRIPT_CONTEXT_DCI          _T("DCI")
#define SCRIPT_CONTEXT_EVENT_PROC   _T("Event processing")
#define SCRIPT_CONTEXT_LDAP         _T("LDAP")
#define SCRIPT_CONTEXT_LOGIN        _T("Login")
#define SCRIPT_CONTEXT_NETMAP       _T("Network map")
#define SCRIPT_CONTEXT_OBJECT       _T("Object")
#define SCRIPT_CONTEXT_OBJECT_QUERY _T("Object query")
#define SCRIPT_CONTEXT_SNMP_TRAP    _T("SNMP Trap")
#define SCRIPT_CONTEXT_TUNNEL       _T("Tunnel")

/**
 * Event template
 */
class NXCORE_EXPORTABLE EventTemplate
{
private:
   uuid m_guid;
   uint32_t m_code;
   TCHAR m_name[MAX_EVENT_NAME];
   TCHAR *m_tags;
   int m_severity;
   uint32_t m_flags;
   TCHAR *m_messageTemplate;
   TCHAR *m_description;

public:
   EventTemplate(DB_RESULT hResult, int row);
   EventTemplate(const NXCPMessage& msg);
   EventTemplate(const json_t *json);
   ~EventTemplate();

   const uuid& getGuid() const { return m_guid; }
   uint32_t getCode() const { return m_code; }
   const TCHAR *getName() const { return m_name; }
   int getSeverity() const { return m_severity; }
   uint32_t getFlags() const { return m_flags; }
   const TCHAR *getMessageTemplate() const { return m_messageTemplate; }
   const TCHAR *getDescription() const { return m_description; }
   const TCHAR *getTags() const { return m_tags; }

   void modifyFromMessage(const NXCPMessage& msg);
   void modifyFromJson(const json_t *json);
   void fillMessage(NXCPMessage *msg, uint32_t base) const;
   bool saveToDatabase() const;

   json_t *toJson() const;
};

/**
 * Event queue binding (used for parallel event processing)
 */
struct EventQueueBinding;

/**
 * Stats for event processing thread
 */
struct EventProcessingThreadStats
{
   uint64_t processedEvents;
   uint32_t averageWaitTime;
   uint32_t maxWaitTime;
   uint32_t queueSize;
   uint32_t bindings;
};

class EventBuilder;
class EPRule;

/**
 * Single effect produced by an EPP rule while processing an event.
 * Fields not relevant to a given effect type keep their defaults and are omitted from JSON.
 */
struct EventProcessingEffect
{
   const char *type;   // ASCII literal, used only for JSON serialization
   uint32_t id;        // action / alarm / incident id; 0 = not applicable
   bool scheduled;     // delayed (scheduled task) execution
   bool failed;        // execution / script failure
   MutableString info; // expanded key/name, script error text, downtime tag, etc.

   EventProcessingEffect(const char *t)
   {
      type = t;
      id = 0;
      scheduled = false;
      failed = false;
   }

   EventProcessingEffect(const char *t, const String& i) : info(i)
   {
      type = t;
      id = 0;
      scheduled = false;
      failed = false;
   }

   EventProcessingEffect(const char *t, String&& i) : info(std::move(i))
   {
      type = t;
      id = 0;
      scheduled = false;
      failed = false;
   }

   json_t *toJson() const;
};

/**
 * Record of one EPP rule that matched an event, together with the effects it produced.
 */
struct EventRuleExecution
{
   uint32_t ruleNumber;   // 1-based rule position within its chain (rule id + 1)
   uint32_t chainId;
   uuid ruleGuid;
   wchar_t *ruleComments; // owned
   ObjectArray<EventProcessingEffect> effects;

   EventRuleExecution(const EPRule *rule);
   ~EventRuleExecution() { MemFree(ruleComments); }

   json_t *toJson() const;

   void recordAlarm(uint32_t alarmId)
   {
      auto e = new EventProcessingEffect("alarm");
      e->id = alarmId;
      effects.add(e);
   }

   void recordIncident(uint32_t incidentId)
   {
      auto e = new EventProcessingEffect("incident");
      e->id = incidentId;
      effects.add(e);
   }

   void recordRootCause(uint32_t parentAlarmId)
   {
      auto e = new EventProcessingEffect("rca-parent-alarm");
      e->id = parentAlarmId;
      effects.add(e);
   }

   void recordAction(uint32_t actionId, bool scheduled);
   void recordActionScript(bool failed, const wchar_t *errorText);
   void recordEffect(const char *type, const wchar_t *info);

   void recordEffect(const char *type, const String& info)
   {
      effects.add(new EventProcessingEffect(type, info));
   }

   void recordEffect(const char *type, String&& info)
   {
      effects.add(new EventProcessingEffect(type, std::move(info)));
   }
};

/**
 * Event
 */
class NXCORE_EXPORTABLE Event
{
   friend EventBuilder;

private:
   uint64_t m_id;
   uint64_t m_rootId;    // Root event id
   uint32_t m_code;
   int m_severity;
   uint32_t m_flags;
   EventOrigin m_origin;
   uint32_t m_sourceId;
   int32_t m_zoneUIN;
   uint32_t m_dciId;
	TCHAR m_name[MAX_EVENT_NAME];
   TCHAR *m_messageText;
   TCHAR *m_messageTemplate;
   time_t m_timestamp;
   time_t m_originTimestamp;
   StringSet m_tags;
	TCHAR *m_customMessage;
	StringList m_parameters;
	StringList m_parameterNames;
	MutableString m_lastAlarmKey;
	MutableString m_lastAlarmMessage;
	uint32_t m_lastAlarmId;
	int64_t m_queueTime;
	EventQueueBinding *m_queueBinding;
	std::function<void (Event*)> m_callback;
	bool m_recordProcessingMetadata;
	ObjectArray<EventRuleExecution> m_processingMetadata;

	void initFromTemplate(const EventTemplate *eventTemplate);
   void setSource(uint32_t sourceId);

public:
   Event();
   Event(const Event& src);
   ~Event();

   uint64_t getId() const { return m_id; }
   uint32_t getCode() const { return m_code; }
   uint32_t getSeverity() const { return m_severity; }
   uint32_t getFlags() const { return m_flags; }
   EventOrigin getOrigin() const { return m_origin; }
   uint32_t getSourceId() const { return m_sourceId; }
   int32_t getZoneUIN() const { return m_zoneUIN; }
   uint32_t getDciId() const { return m_dciId; }
	const TCHAR *getName() const { return m_name; }
   const TCHAR *getMessage() const { return m_messageText; }
   StringBuffer getTagsAsList() const;
   void getTagsAsList(StringBuffer *sb) const;
   time_t getTimestamp() const { return m_timestamp; }
   time_t getOriginTimestamp() const { return m_originTimestamp; }
   const wchar_t *getLastAlarmKey() const { return m_lastAlarmKey.cstr(); }
   const wchar_t *getLastAlarmMessage() const { return m_lastAlarmMessage.cstr(); }
   uint32_t getLastAlarmId() const { return m_lastAlarmId; }
   const StringList *getParameterList() const { return &m_parameters; }
   const StringList *getParameterNames() const { return &m_parameterNames; }

   void setLogWriteFlag(bool flag) { if (flag) m_flags |= EF_LOG; else m_flags &= ~EF_LOG; }
   void setSeverity(int severity) { m_severity = severity; }
   void setLastAlarmKey(const wchar_t *key) { m_lastAlarmKey = key; }
   void setLastAlarmMessage(const wchar_t *message) { m_lastAlarmMessage = message; }
   void setLastAlarmId(uint32_t id) { m_lastAlarmId = id; }

   int64_t getQueueTime() const { return m_queueTime; }
   void setQueueTime(int64_t t) { m_queueTime = t; }

   EventQueueBinding *getQueueBinding() const { return m_queueBinding; }
   void setQueueBinding(EventQueueBinding *b) { m_queueBinding = b; }

   uint64_t getRootId() const { return m_rootId; }
   void setRootId(uint64_t id) { m_rootId = id; }

   void executeCallback()
   {
      if (m_callback != nullptr)
         m_callback(this);
   }

   void prepareMessage(NXCPMessage *msg) const;

   void expandMessageText();
   StringBuffer expandText(const wchar_t *textTemplate, const Alarm *alarm = nullptr) const;
   void setMessage(const wchar_t *text) { MemFree(m_messageText); m_messageText = MemCopyStringW(text); }

   const StringSet& getTags() const { return m_tags; }
   bool hasTag(const wchar_t *tag) const { return m_tags.contains(tag); }
   void addTag(const wchar_t *tag) { if (*tag != 0) m_tags.add(tag); }
   void removeTag(const wchar_t *tag) { m_tags.remove(tag); }

   int getParametersCount() const { return m_parameters.size(); }
   const wchar_t *getParameter(int index, const wchar_t *defaultValue = nullptr) const
   {
      const wchar_t *v = m_parameters.get(index);
      return (v != nullptr) ? v : defaultValue;
   }
   const wchar_t *getParameterName(int index) const { return m_parameterNames.get(index); }
   int32_t getParameterAsInt32(int index, int32_t defaultValue = 0) const
   {
      const TCHAR *v = m_parameters.get(index);
      return (v != nullptr) ? _tcstol(v, nullptr, 0) : defaultValue;
   }
   uint32_t getParameterAsUInt32(int index, uint32_t defaultValue = 0) const
   {
      const TCHAR *v = m_parameters.get(index);
      return (v != nullptr) ? _tcstoul(v, nullptr, 0) : defaultValue;
   }
   int64_t getParameterAsInt64(int index, int64_t defaultValue = 0) const
   {
      const TCHAR *v = m_parameters.get(index);
      return (v != nullptr) ? _tcstoll(v, nullptr, 0) : defaultValue;
   }
   uint64_t getParameterAsUInt64(int index, uint64_t defaultValue = 0) const
   {
      const TCHAR *v = m_parameters.get(index);
      return (v != nullptr) ? _tcstoull(v, nullptr, 0) : defaultValue;
   }

	const TCHAR *getNamedParameter(const TCHAR *name, const TCHAR *defaultValue = nullptr) const { return getParameter(m_parameterNames.indexOfIgnoreCase(name), defaultValue); }
   int32_t getNamedParameterAsInt32(const TCHAR *name, int32_t defaultValue = 0) const { return getParameterAsInt32(m_parameterNames.indexOfIgnoreCase(name), defaultValue); }
	uint32_t getNamedParameterAsUInt32(const TCHAR *name, uint32_t defaultValue = 0) const { return getParameterAsUInt32(m_parameterNames.indexOfIgnoreCase(name), defaultValue); }
   int64_t getNamedParameterAsInt64(const TCHAR *name, int64_t defaultValue = 0) const { return getParameterAsInt64(m_parameterNames.indexOfIgnoreCase(name), defaultValue); }
   uint64_t getNamedParameterAsUInt64(const TCHAR *name, uint64_t defaultValue = 0) const { return getParameterAsUInt64(m_parameterNames.indexOfIgnoreCase(name), defaultValue); }

	void addParameter(const wchar_t *name, const wchar_t *value);
	void setNamedParameter(const wchar_t *name, const wchar_t *value);
	void setParameter(int index, const wchar_t *name, const wchar_t *value);

   const wchar_t *getCustomMessage() const { return CHECK_NULL_EX(m_customMessage); }
   void setCustomMessage(const wchar_t *message) { MemFree(m_customMessage); m_customMessage = MemCopyString(message); }

   EventRuleExecution *recordRuleExecution(const EPRule *rule);

   json_t *toJson();
   static Event *createFromJson(json_t *json);
};

/**
 * Class to build event
 */
class NXCORE_EXPORTABLE EventBuilder
{
private:
   Event *m_event;
   uint32_t m_eventCode;
   NXSL_VM *m_vm;
   uint64_t *m_eventId;  // Place to store event ID (nullptr if not needed)

public:
   EventBuilder(uint32_t eventCode, uint32_t sourceId)
   {
      m_event = new Event();
      m_event->setSource(sourceId);
      m_eventCode = eventCode;
      m_vm = nullptr;
      m_eventId = nullptr;
   }

   EventBuilder(uint32_t eventCode, const NetObj& source)
   {
      m_event = new Event();
      m_event->setSource(source.getId());
      m_eventCode = eventCode;
      m_vm = nullptr;
      m_eventId = nullptr;
   }

   EventBuilder(const EventBuilder&) = delete;

   ~EventBuilder()
   {
      delete m_event;
   }

   EventBuilder& operator=(const EventBuilder&) = delete;

   EventBuilder& dci(uint32_t dciId)
   {
      m_event->m_dciId = dciId;
      return *this;
   }

   EventBuilder& vm(NXSL_VM *vm)
   {
      m_vm = vm;
      return *this;
   }

   EventBuilder& origin(EventOrigin origin)
   {
      m_event->m_origin = origin;
      return *this;
   }

   EventBuilder& originTimestamp(time_t originTimestamp)
   {
      m_event->m_originTimestamp = originTimestamp;
      return *this;
   }

   EventBuilder& tag(const TCHAR *tag)
   {
      if ((tag != nullptr) && (*tag != 0))
         m_event->m_tags.add(tag);
      return *this;
   }

   EventBuilder& tags(const StringList& tags)
   {
      m_event->m_tags.addAll(tags);
      return *this;
   }

   EventBuilder& tags(const StringSet& tags)
   {
      m_event->m_tags.addAll(tags);
      return *this;
   }

   EventBuilder& tags(const TCHAR *tags)
   {
      if ((tags != nullptr) && (*tags != 0))
         m_event->m_tags.splitAndAdd(tags, _T(","));
      return *this;
   }

   EventBuilder& param(const TCHAR *name, const TCHAR *value)
   {
      m_event->m_parameterNames.add(name);
      m_event->m_parameters.add(value);
      return *this;
   }

   EventBuilder& param(const TCHAR *name, int32_t value)
   {
      m_event->m_parameterNames.add(name);
      m_event->m_parameters.add(value);
      return *this;
   }

   EventBuilder& param(const TCHAR *name, uint32_t value)
   {
      m_event->m_parameterNames.add(name);
      m_event->m_parameters.add(value);
      return *this;
   }

   EventBuilder& param(const TCHAR *name, uint32_t value, const TCHAR *format)
   {
      TCHAR buffer[64];
      _sntprintf(buffer, 64, format, value);
      m_event->m_parameters.add(buffer);
      m_event->m_parameterNames.add(name);
      return *this;
   }

   EventBuilder& param(const TCHAR *name, int64_t value)
   {
      m_event->m_parameterNames.add(name);
      m_event->m_parameters.add(value);
      return *this;
   }

   EventBuilder& param(const TCHAR *name, uint64_t value)
   {
      m_event->m_parameterNames.add(name);
      m_event->m_parameters.add(value);
      return *this;
   }

   EventBuilder& param(const TCHAR *name, double value)
   {
      m_event->m_parameterNames.add(name);
      m_event->m_parameters.add(value);
      return *this;
   }

   EventBuilder& param(const TCHAR *name, uint64_t value, const TCHAR *format)
   {
      TCHAR buffer[64];
      _sntprintf(buffer, 64, format, value);
      m_event->m_parameters.add(buffer);
      m_event->m_parameterNames.add(name);
      return *this;
   }

   EventBuilder& param(const TCHAR *name, const InetAddress &value)
   {
      m_event->m_parameterNames.add(name);
      m_event->m_parameters.add(value.toString());
      return *this;
   }

   EventBuilder& param(const TCHAR *name, const MacAddress &value)
   {
      m_event->m_parameterNames.add(name);
      m_event->m_parameters.add(value.toString());
      return *this;
   }

   EventBuilder& param(const TCHAR *name, const uuid &value)
   {
      m_event->m_parameterNames.add(name);
      m_event->m_parameters.add(value.toString());
      return *this;
   }

   EventBuilder& paramObjectId(const TCHAR *name, uint32_t value)
   {
      return param(name, value, OBJECT_ID_FORMAT);
   }

   EventBuilder& paramUtf8String(const TCHAR *name, const char *value)
   {
      m_event->m_parameterNames.add(name);
      m_event->m_parameters.addPreallocated(TStringFromUTF8String(value));
      return *this;
   }

   EventBuilder& params(const NXCPMessage& msg, uint32_t valuesBaseId, uint32_t namesBaseId, uint32_t countId);

   EventBuilder& params(const StringMap& map);

   EventBuilder& storeEventId(uint64_t *eventId)
   {
      m_eventId = eventId;
      return *this;
   }

   bool post(ObjectQueue<Event> *queue, std::function<void (Event*)> callback);

   bool post()
   {
      return post(nullptr, nullptr);
   }

   bool post(ObjectQueue<Event> *queue)
   {
      return post(queue, nullptr);
   }

   bool post(std::function<void (Event*)> callback)
   {
      return post(nullptr, callback);
   }

   // Format strings for integer parameters
   static const TCHAR OBJECT_ID_FORMAT[];
   static const TCHAR HEX_32BIT_FORMAT[];
   static const TCHAR HEX_64BIT_FORMAT[];
};

/**
 * Post event without parameters to system event queue with origin SYSTEM.
 *
 * @param eventCode Event code
 * @param sourceId Event source object ID
 */
static inline bool PostSystemEvent(uint32_t eventCode, uint32_t sourceId)
{
   return EventBuilder(eventCode, sourceId).post();
}

/**
 * Post event with SYSTEM origin and without parameters to given event queue.
 *
 * @param queue event queue to post events to
 * @param eventCode Event code
 * @param sourceId Event source object ID
 */
static inline bool PostSystemEventEx(ObjectQueue<Event> *queue, uint32_t eventCode, uint32_t sourceId)
{
   return EventBuilder(eventCode, sourceId).post(queue);
}

/**
 * Transient data for scheduled action execution
 */
class ActionExecutionTransientData : public ScheduledTaskTransientData
{
private:
   Event *m_event;
   Alarm *m_alarm;
   uuid m_ruleId;
   String m_ruleDescription;

public:
   ActionExecutionTransientData(const Event *e, const Alarm *a, const uuid& ruleId, const TCHAR *ruleDescription);
   virtual ~ActionExecutionTransientData();

   const Event *getEvent() const { return m_event; }
   const Alarm *getAlarm() const { return m_alarm; }
   const uuid& getRuleId() const { return m_ruleId; }
   const TCHAR *getRuleDescription() const { return m_ruleDescription; }
};

/**
 * Defines for type of persistent storage and custom attribute action
 */
 #define EPP_ACTION_SET      1
 #define EPP_ACTION_DELETE   2

/**
 * Action execution
 */
struct ActionExecutionConfiguration
{
   uint32_t actionId;
   TCHAR *timerDelay;
   TCHAR *snoozeTime;
   TCHAR *timerKey;
   TCHAR *blockingTimerKey;
   bool active;

   ActionExecutionConfiguration(uint32_t i, TCHAR *d, TCHAR *st, TCHAR *k, TCHAR *bk, bool a)
   {
      actionId = i;
      timerDelay = d;
      snoozeTime = st;
      timerKey = k;
      blockingTimerKey = bk;
      active = a;
   }

   ~ActionExecutionConfiguration()
   {
      MemFree(timerDelay);
      MemFree(snoozeTime);
      MemFree(timerKey);
      MemFree(blockingTimerKey);
   }

   bool isActive() const
   {
      return active;
   }
};

/**
 * Check if given date is last day of the month
 */
static inline bool IsLastDayOfMonth(struct tm *localTime)
{
   if (((localTime->tm_year % 4) == 0) && (localTime->tm_mon == 1))
   {
      return localTime->tm_mday == 29;  // February in leap year
   }
   const int daysInMonth[12] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
   return localTime->tm_mday == daysInMonth[localTime->tm_mon];
}

/**
 * Time frame class
 */
class TimeFrame
{
private:
   uint32_t m_timeFilter; // Time range packed as BCD: startHour startMinute endHour endMinute
   uint64_t m_dateFilter; // Date filter bit masks

   int m_startTime; // Time range start extracted from m_time
   int m_endTime;   // Time range end extracted from m_time

public:
   TimeFrame(uint32_t timeFilter, uint64_t dateFilter)
   {
      m_dateFilter = dateFilter;
      m_timeFilter = timeFilter;
      m_startTime = timeFilter / 10000;
      m_endTime = timeFilter % 10000;
   }

   bool match(struct tm *localTime, int currentTimeBCD)
   {
      return
         (m_startTime <= currentTimeBCD && currentTimeBCD <= m_endTime) && // Time is within range
         ((m_dateFilter & (_ULL(1) << localTime->tm_mday)) || ((m_dateFilter & _ULL(1)) && IsLastDayOfMonth(localTime))) && // Day of month is allowed
         (m_dateFilter & (_ULL(1) << (((localTime->tm_wday + 6) % 7) + 32))) && // Day of week is allowed (bit 32 is Monday, bit 38 is Sunday)
         (m_dateFilter & (_ULL(1) << (localTime->tm_mon + 7 + 32))); // Month is allowed
   }

   uint32_t getTimeFilter() const { return m_timeFilter; }
   uint64_t getDateFilter() const { return m_dateFilter; }
};

class EventProcessingPolicy;

/**
 * Event processing execution context - tracks the chain call stack of the event being processed
 */
struct EventProcessingContext
{
   EventProcessingPolicy *policy;
   const wchar_t *chainName;              // Name of the chain currently being processed
   IntegerArray<uint32_t> chainStack;     // IDs of chains on the active call stack (loop guard)

   bool isChainActive(uint32_t chainId) const { return chainStack.contains(chainId); }
};

/**
 * Chain call from event policy rule (target chain entered when the rule matches)
 */
class EPRuleChainCall
{
public:
   uint32_t targetChainId;
   std::atomic<int64_t> lastLoopReport;   // Time when SYS_EPP_CHAIN_LOOP was last posted for this call (in-memory only)

   EPRuleChainCall(uint32_t chainId) : targetChainId(chainId), lastLoopReport(0) { }
};

/**
 * Event policy rule
 */
class NXCORE_EXPORTABLE EPRule
{
private:
   uint32_t m_id;
   uuid m_guid;
   uint32_t m_version;              // In-memory version for optimistic concurrency (not persisted)
   uint32_t m_baseVersion;          // Version this rule had in the chain it is moved from, as known to client (0 if not known)
   bool m_modified;                 // Flag indicating rule was modified by client (for merge)
   uuid m_modifiedByGuid;           // GUID of user who last modified (from DB)
   MutableString m_modifiedByName;  // Name of user who last modified (from DB)
   time_t m_modificationTime;       // Timestamp of last modification (from DB)
   uint32_t m_flags;
   uint32_t m_chainId;              // Chain this rule belongs to (0 = main chain)
   MutableString m_chainName;       // Name of owning chain (for diagnostics)
   ObjectArray<EPRuleChainCall> m_chainCalls;  // Chains entered when rule matches, in call order
   IntegerArray<uint32_t> m_sources;
   IntegerArray<uint32_t> m_sourceExclusions;
   IntegerArray<uint32_t> m_events;
   ObjectArray<TimeFrame> m_timeFrames;
   ObjectArray<ActionExecutionConfiguration> m_actions;
   StringList m_timerCancellations;
   wchar_t *m_comments;
   wchar_t *m_filterScriptSource;
   NXSL_Program *m_filterScript;
   wchar_t *m_actionScriptSource;
   NXSL_Program *m_actionScript;

   wchar_t *m_alarmMessage;
   wchar_t *m_alarmImpact;
   int m_alarmSeverity;
   wchar_t *m_alarmKey;
   uint32_t m_alarmTimeout;
   uint32_t m_alarmTimeoutEvent;
   uint32_t m_alarmFlapCount;    // Number of alarm terminations within detection window that marks new alarm as flapping (0 = disabled)
   uint32_t m_alarmFlapWindow;   // Flap detection window in seconds
	IntegerArray<uint32_t> m_alarmCategoryList;
	wchar_t *m_rcaScriptName;    // Name of library script used for root cause analysis
	wchar_t *m_alarmCategoryScriptName;   // Name of library script that returns alarm categories for generated alarm

   // Incident creation settings (used when RF_CREATE_INCIDENT flag is set)
   uint32_t m_incidentDelay;        // Delay in seconds (0 = immediate)
   wchar_t *m_incidentTitle;        // Title template (nullptr = use alarm message)
   wchar_t *m_incidentDescription;  // Description template

   // AI incident analysis settings (used when RF_AI_ANALYZE_INCIDENT flag is set)
   int m_incidentAIAnalysisDepth;   // 0=quick, 1=standard, 2=thorough
   wchar_t *m_incidentAIPrompt;     // Custom AI analysis instructions (optional)

	wchar_t m_downtimeTag[MAX_DOWNTIME_TAG_LENGTH];

	StringMap m_pstorageSetActions;
	StringList m_pstorageDeleteActions;
   StringMap m_customAttributeSetActions;
   StringList m_customAttributeDeleteActions;

   wchar_t *m_aiInstructions;

   bool matchSource(const shared_ptr<NetObj>& object) const;
   bool matchEvent(uint32_t eventCode) const;
   bool matchSeverity(uint32_t severity) const;
   bool matchScript(Event *event) const;
   void reportChainLoop(EPRuleChainCall *call, const wchar_t *callingChainName, const wchar_t *targetChainName) const;
   bool matchTime(struct tm *localTime) const;

   uint32_t generateAlarm(Event *event, EventRuleExecution *rec) const;
   bool resolveAlarmCategories(Event *event, IntegerArray<uint32_t> *categories) const;
   void createIncidentFromAlarm(Event *event, uint32_t alarmId, EventRuleExecution *rec) const;
   bool executeActionScript(Event *event, StringBuffer *errorText) const;

   bool isFilterEmpty() const
   {
      return m_events.isEmpty() && m_sources.isEmpty() && m_sourceExclusions.isEmpty() && m_timeFrames.isEmpty() && (m_filterScript == nullptr) &&
         ((m_flags & (RF_SEVERITY_INFO | RF_SEVERITY_WARNING | RF_SEVERITY_MINOR | RF_SEVERITY_MAJOR | RF_SEVERITY_CRITICAL)) == (RF_SEVERITY_INFO | RF_SEVERITY_WARNING | RF_SEVERITY_MINOR | RF_SEVERITY_MAJOR | RF_SEVERITY_CRITICAL));
   }

   uint32_t getErrors() const;

   void checkAlarmSettings(ImportContext *context);

public:
   EPRule(uint32_t id);
   EPRule(DB_RESULT hResult, int row, const wchar_t *chainName);
   EPRule(const NXCPMessage& msg, const wchar_t *chainName);
   EPRule(const ConfigEntry& config, ImportContext *context, bool nxslV5);
   EPRule(json_t *json, ImportContext *context);
   ~EPRule();

   uint32_t getId() const { return m_id; }
   const uuid& getGuid() const { return m_guid; }
   void setId(uint32_t newId) { m_id = newId; }

   // Chain membership and chain calls
   uint32_t getChainId() const { return m_chainId; }
   const wchar_t *getChainName() const { return m_chainName.cstr(); }
   void setChainId(uint32_t chainId, const wchar_t *chainName) { m_chainId = chainId; m_chainName = chainName; }
   int getChainCallCount() const { return m_chainCalls.size(); }
   uint32_t getChainCall(int index) const { return m_chainCalls.get(index)->targetChainId; }
   void addChainCall(uint32_t chainId) { m_chainCalls.add(new EPRuleChainCall(chainId)); }
   bool removeChainCall(uint32_t chainId);
   bool isChainCalled(uint32_t chainId) const;

   // Version tracking for optimistic concurrency
   uint32_t getVersion() const { return m_version; }
   void setVersion(uint32_t version) { m_version = version; }
   void incrementVersion() { m_version++; }
   uint32_t getBaseVersion() const { return m_baseVersion; }
   bool isModified() const { return m_modified; }
   void setMergeAttributes(uint32_t version, uint32_t baseVersion, bool modified) { m_version = version; m_baseVersion = baseVersion; m_modified = modified; }
   void clearModified() { m_modified = false; }
   const uuid& getModifiedByGuid() const { return m_modifiedByGuid; }
   const String& getModifiedByName() const { return m_modifiedByName; }
   time_t getModificationTime() const { return m_modificationTime; }
   void setModificationInfo(const uuid& userGuid, const TCHAR* userName, time_t timestamp);

   bool loadFromDB(DB_HANDLE hdb);
   bool saveToDB(DB_HANDLE hdb, const uuid& modifiedByGuid, const TCHAR* modifiedByName, time_t modificationTime) const;
   bool processEvent(Event *event, EventProcessingContext *context) const;
   void fillMessage(NXCPMessage *msg) const;

   json_t *createExportRecord() const;
   json_t *toJson(bool assistantMode = false) const;

   void validateConfig() const;
   bool isActionInUse(uint32_t actionId) const;
   bool isCategoryInUse(uint32_t categoryId) const { return m_alarmCategoryList.contains(categoryId); }

   bool isUsingEvent(uint32_t eventCode) const { return m_events.contains(eventCode); }
   const wchar_t *getComments() const { return m_comments; }
   uint32_t getAlarmFlapCount() const { return m_alarmFlapCount; }
   uint32_t getAlarmFlapWindow() const { return m_alarmFlapWindow; }

   void getScriptDependencies(StringSet *dependencies) const;
};

/**
 * Event reference type enum for EventReference
 */
enum class EventReferenceType
{
   AGENT_POLICY = 0,
   DCI = 1,
   EP_RULE = 2,
   SNMP_TRAP = 3,
   CONDITION = 4,
   SYSLOG = 5,
   WIN_EVENT_LOG = 6,
   OTEL_LOG = 7
};

/**
 * Information about an object that is using the event
 */
class EventReference
{
private:
   EventReferenceType m_type;
   uint32_t m_id;
   uuid m_guid;
   String m_name;
   uint32_t m_ownerId;
   uuid m_ownerGuid;
   String m_ownerName;
   String m_description;

public:
   /**
    * Create new event reference.
    * @param type Reference type
    * @param id Object id within it's type
    * @param guid Object guid
    * @param ownerId Object owner id within it's type, if one exists (0 if not)
    * @param ownerGuid Object owner guid, if one exists (0 if not)
    * @param ownerName Object owner name
    * @param description Description
    */
   EventReference(EventReferenceType type, uint32_t id, const uuid& guid, const TCHAR *name, uint32_t ownerId, const uuid& ownerGuid, const TCHAR *ownerName, const TCHAR *description = nullptr)
      : m_guid(guid), m_name(name), m_ownerGuid(ownerGuid), m_ownerName(ownerName), m_description(description)
   {
      m_type = type;
      m_id = id;
      m_ownerId = ownerId;
   }

   /**
    * Create new event reference.
    * @param type Reference type
    * @param id Object id within it's type
    * @param guid Object guid
    * @param description Description
    */
   EventReference(EventReferenceType type, uint32_t id, const uuid& guid, const TCHAR *name, const TCHAR *description = nullptr)
      : m_guid(guid), m_name(name), m_description(description)
   {
      m_type = type;
      m_id = id;
      m_ownerId = 0;
   }

   /**
    * Create new event reference.
    * @param type Reference type
    * @param description Description
    */
   EventReference(EventReferenceType type, const TCHAR *description = nullptr) : m_description(description)
   {
      m_type = type;
      m_id = 0;
      m_ownerId = 0;
   }

   /**
    * Fill NXCPMessage.
    * @param msg message to fill
    * @param baseId base field ID
    */
   void fillMessage(NXCPMessage* msg, uint32_t baseId) const
   {
      msg->setField(baseId, static_cast<int16_t>(m_type));
      msg->setField(baseId + 1, m_id);
      msg->setField(baseId + 2, m_guid);
      msg->setField(baseId + 3, m_name);
      msg->setField(baseId + 4, m_ownerId);
      msg->setField(baseId + 5, m_ownerGuid);
      msg->setField(baseId + 6, m_ownerName);
      msg->setField(baseId + 7, m_description);
   }
};

/**
 * Event processing policy rule chain. Chain 0 is the main chain - the entry point of event
 * processing; it cannot be deleted, renamed, or given an access control list. Each chain holds
 * its own rule list and in-memory optimistic-concurrency version (not persisted).
 */
class NXCORE_EXPORTABLE EventPolicyChain
{
private:
   uint32_t m_id;
   uuid m_guid;
   wchar_t *m_name;
   wchar_t *m_description;
   uint32_t m_version;   // In-memory version for optimistic concurrency (not persisted)
   SharedObjectArray<EPRule> m_rules;
   StructArray<ACL_ELEMENT> m_acl;

public:
   EventPolicyChain(DB_RESULT hResult, int row);
   EventPolicyChain(uint32_t id, const wchar_t *name, const wchar_t *description);
   EventPolicyChain(uint32_t id, const uuid& guid, const wchar_t *name, const wchar_t *description);
   ~EventPolicyChain();

   uint32_t getId() const { return m_id; }
   bool isMain() const { return m_id == 0; }
   const uuid& getGuid() const { return m_guid; }
   const wchar_t *getName() const { return m_name; }
   const wchar_t *getDescription() const { return m_description; }
   uint32_t getVersion() const { return m_version; }
   void incrementVersion() { m_version++; }

   void setName(const wchar_t *name) { MemFree(m_name); m_name = MemCopyStringW(name); }
   void setDescription(const wchar_t *description) { MemFree(m_description); m_description = MemCopyStringW(description); }

   SharedObjectArray<EPRule>& getRules() { return m_rules; }
   const SharedObjectArray<EPRule>& getRules() const { return m_rules; }

   void addAccessElement(uint32_t userId, uint32_t accessRights);
   bool removeAccessElement(uint32_t userId);
   void replaceACL(const StructArray<ACL_ELEMENT>& acl);
   const StructArray<ACL_ELEMENT>& getACL() const { return m_acl; }
   uint32_t getUserRights(uint32_t userId) const;

   bool isRuleCallingChain(uint32_t chainId) const;
   json_t *toJson(bool includeRules, uint32_t callerCount) const;
};

/**
 * Information about a rule deleted by client (for optimistic concurrency)
 */
struct DeletedRuleInfo
{
   uuid guid;
   uint32_t version;
};

/**
 * Chain ID with its in-memory version
 */
struct EPPChainVersion
{
   uint32_t chainId;
   uint32_t version;
};

/**
 * EPP conflict information for merge results (optimistic concurrency)
 */
class NXCORE_EXPORTABLE EPPConflict
{
public:
   enum Type { EPP_CT_MODIFY = 1, EPP_CT_DELETE = 2 };

   Type m_type;
   uuid m_ruleGuid;
   shared_ptr<EPRule> m_clientRule;    // nullptr for delete conflicts where server deleted
   shared_ptr<EPRule> m_serverRule;    // nullptr for delete conflicts where client deleted

   EPPConflict(Type type, const uuid& guid, const shared_ptr<EPRule>& clientRule, const shared_ptr<EPRule>& serverRule)
      : m_type(type), m_ruleGuid(guid), m_clientRule(clientRule), m_serverRule(serverRule) {}

   void fillMessage(NXCPMessage *msg, uint32_t baseId) const;
   json_t *toJson() const;
};

/**
 * Event procesisng policy
 */
class NXCORE_EXPORTABLE EventProcessingPolicy
{
private:
   SharedHashMap<uint32_t, EventPolicyChain> m_chains;   // All chains keyed by chain_id, including the main chain (0)
   RWLock m_rwlock;

   void readLock() const { m_rwlock.readLock(); }
   void writeLock() { m_rwlock.writeLock(); }
   void unlock() const { m_rwlock.unlock(); }
   shared_ptr<EPRule> findRuleByGuid(const uuid& guid) const;
   uint32_t findMovedRuleSource(const uuid& guid, uint32_t targetChainId, uint32_t userId, bool globalRights, shared_ptr<EPRule> *sourceRule) const;
   void removeMovedRules(const SharedObjectArray<EPRule>& rules, StructArray<EPPChainVersion> *updatedChains);
   EventPolicyChain *findChainByGuid(const uuid& guid) const;
   bool processRuleList(const SharedObjectArray<EPRule>& rules, Event *event, EventProcessingContext *context);
   void forEachRule(std::function<EnumerationCallbackResult (const shared_ptr<EPRule>& rule, const EventPolicyChain& chain)> callback) const;
   uint32_t countChainCallers(uint32_t chainId) const;
   json_t *chainToJsonForUser(const EventPolicyChain& chain, bool includeRules, uint32_t userId, bool globalRights) const;
   json_t *chainsToJson(bool includeRules, uint32_t userId) const;
   bool saveChainsToDB(uint32_t chainId, const StructArray<EPPChainVersion>& otherChains, const uuid& modifiedByGuid, const wchar_t *modifiedByName) const;
   bool enumerateChainCallers(uint32_t chainId, std::function<void (const EPRule& rule, uint32_t ownerId)> callback) const;

public:
   bool loadFromDB();
   bool saveToDB(const uuid& modifiedByGuid, const TCHAR* modifiedByName) const;
   bool saveToDB() const { return saveToDB(uuid::NULL_UUID, _T("System")); }  // Convenience for imports
   void processEvent(Event *pEvent);
   shared_ptr<EPRule> findRule(const uuid& guid) const
   {
      readLock();
      shared_ptr<EPRule> rule = findRuleByGuid(guid);
      unlock();
      return rule;
   }
   EventPolicyChain *getChain(uint32_t chainId) const { return m_chains.get(chainId); }   // Caller must hold policy lock
   bool enterChain(EventPolicyChain *chain, Event *event, EventProcessingContext *context);
   uint32_t fillChainRegistry(NXCPMessage *response, uint32_t userId, bool globalRights) const;
   uint32_t fillChainLoadResponse(NXCPMessage *response, uint32_t chainId, uint32_t userId, bool globalRights) const;
   void sendChainRules(ClientSession *session, uint32_t requestId, uint32_t chainId) const;
   String getChainName(uint32_t chainId) const;
   bool chainExists(uint32_t chainId) const;
   uint32_t getUserRightsOnChain(uint32_t chainId, uint32_t userId) const;
   bool hasAnyChainAccess(uint32_t userId) const;
   uint32_t checkChainEditAccess(uint32_t chainId, uint32_t userId) const;
   uint32_t checkChainCallAccess(const SharedObjectArray<EPRule>& rules, uint32_t userId) const;

   // Optimistic concurrency support
   uint32_t saveWithMerge(uint32_t chainId, uint32_t baseVersion, const SharedObjectArray<EPRule>& uploadedRules, bool reordered,
                          uint32_t numDeletedRules, const DeletedRuleInfo *deletedRules, uint32_t userId,
                          ObjectArray<EPPConflict> *conflicts, uint32_t *newVersion, StructArray<EPPChainVersion> *updatedChains);
   uint32_t replaceAllRules(uint32_t chainId, const SharedObjectArray<EPRule>& rules, bool checkVersion, uint32_t expectedVersion,
                            uint32_t userId, uint32_t *newVersion, StructArray<EPPChainVersion> *updatedChains);
   void fillRuleVersions(NXCPMessage *msg, uint32_t chainId) const;
   json_t *getRuleVersionsAsJson(uint32_t chainId) const;

   // Chain management
   uint32_t createChain(const wchar_t *name, const wchar_t *description, const StructArray<ACL_ELEMENT>& acl, uint32_t *chainId, uuid *chainGuid);
   uint32_t modifyChain(uint32_t chainId, const wchar_t *name, const wchar_t *description, const StructArray<ACL_ELEMENT> *acl);
   uint32_t deleteChain(uint32_t chainId, StructArray<EPPChainVersion> *updatedChains);
   void dropUserAccess(uint32_t userId);
   uint32_t fillChainCallers(NXCPMessage *msg, uint32_t chainId) const;
   json_t *getChainCallersAsJson(uint32_t chainId) const;
   json_t *getChainsAsJson(uint32_t userId) const;
   json_t *getChainAsJson(uint32_t chainId, uint32_t userId, uint32_t *rcc) const;

   json_t *exportRule(const uuid& guid) const;
   json_t *exportRuleOrdering() const;
   json_t *exportChains(json_t *rulesArray) const;
   int32_t findChainIdByGuid(const uuid& guid) const;
   uint32_t importChain(const uuid& guid, const wchar_t *name, const wchar_t *description, bool overwrite);
   void importRule(EPRule *rule, bool overwrite, ObjectArray<uuid> *ruleOrdering, std::set<uint32_t> *changedChains);
   json_t *getRuleDetails(const uuid& ruleId) const;
   json_t *getRuleAsJson(const uuid& guid, uint32_t userId, uint32_t *rcc) const;
   json_t *toJson() const;
   json_t *toJson(uint32_t userId) const;

   void validateConfig() const;
   bool isActionInUse(uint32_t actionId) const;
   bool isCategoryInUse(uint32_t categoryId) const;

   void getEventReferences(uint32_t eventCode, ObjectArray<EventReference>* eventReferences) const;
   void getScriptDependencies(uint32_t count, const uuid *guids, StringSet *dependencies) const;

   void showRules(ServerConsole *console) const;
};

/**
 * Functions
 */
bool InitEventSubsystem();
void ShutdownEventSubsystem();
void ReloadEvents();
uint32_t UpdateEventTemplate(const NXCPMessage& request, NXCPMessage *response, json_t **oldValue, json_t **newValue);
uint32_t NXCORE_EXPORTABLE CreateEventTemplateFromJson(const json_t *json, json_t **newValue);
uint32_t NXCORE_EXPORTABLE ModifyEventTemplateFromJson(uint32_t eventCode, const json_t *json, json_t **oldValue, json_t **newValue);
uint32_t NXCORE_EXPORTABLE DeleteEventTemplate(uint32_t eventCode);
void GetEventConfiguration(NXCPMessage *msg);
json_t NXCORE_EXPORTABLE *GetEventTemplatesAsJson();
void CreateEventTemplateExportRecord(json_t *array, uint32_t eventCode);

void NXCORE_EXPORTABLE CorrelateEvent(Event *event);
Event *LoadEventFromDatabase(uint64_t eventId);
Event *FindEventInLoggerQueue(uint64_t eventId);
StructArray<EventProcessingThreadStats> *GetEventProcessingThreadStats();

bool NXCORE_EXPORTABLE EventNameFromCode(uint32_t eventCode, TCHAR *buffer);
uint32_t NXCORE_EXPORTABLE EventCodeFromName(const wchar_t *name, uint32_t defaultValue = 0);
shared_ptr<EventTemplate> NXCORE_EXPORTABLE FindEventTemplateByCode(uint32_t code);
shared_ptr<EventTemplate> NXCORE_EXPORTABLE FindEventTemplate(const wchar_t *name);

void NXCORE_EXPORTABLE ResendEvents(ObjectQueue<Event> *queue);

extern NXCORE_EXPORTABLE CodeLookupElement g_severityNames[];

const wchar_t NXCORE_EXPORTABLE *GetStatusAsText(int status, bool allCaps);
const wchar_t NXCORE_EXPORTABLE *GetAPStateAsText(AccessPointState state);

EventProcessingPolicy NXCORE_EXPORTABLE *GetEventProcessingPolicy();
uint32_t NXCORE_EXPORTABLE UpdateEventProcessingPolicyFromJson(json_t *request, uint32_t chainId, uint32_t userId, json_t **response);
uint32_t NXCORE_EXPORTABLE MergeEventProcessingPolicyFromJson(json_t *request, uint32_t chainId, uint32_t userId, json_t **response);

/**
 * Global variables
 */
extern ObjectQueue<Event> g_eventQueue;
extern VolatileCounter64 g_totalEventsProcessed;

#endif   /* _nms_events_h_ */
