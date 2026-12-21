/*
** NetXMS - Network Management System
** Copyright (C) 2003-2023 Victor Kirhenshtein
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
** File: nms_alarm.h
**
**/

#ifndef _nms_alarm_h_
#define _nms_alarm_h_

#include <array>

/**
 * Scheduled task handler ID for alarm summary email
 */
#define ALARM_SUMMARY_EMAIL_TASK_ID _T("Alarms.SendSummaryEmail")

/**
 * Alarm class
 */
class NXCORE_EXPORTABLE Alarm
{
private:
   uint64_t m_sourceEventId;   // Originating event ID
   uint32_t m_alarmId;         // Unique alarm ID
   uint32_t m_parentAlarmId;   // Parent (root cause) alarm ID
   TCHAR *m_rcaScriptName;   // Name of root cause analysis script
   time_t m_creationTime;    // Alarm creation time in UNIX time format
   time_t m_lastChangeTime;  // Alarm's last change time in UNIX time format
   time_t m_lastStateChangeTime;
   uuid m_ruleGuid;  // GUID of EPP rule that generates this alarm
   TCHAR m_ruleDescription[MAX_DB_STRING];   // Description of EPP rule that generates this alarm
   uint32_t m_sourceObject;    // Source object ID
   int32_t m_zoneUIN;        // Zone UIN for source object
   uint32_t m_sourceEventCode; // Originating event code
   TCHAR *m_eventTags;       // Tags of originating event
   uint32_t m_dciId;           // related DCI ID
   BYTE m_currentSeverity;   // Alarm's current severity
   BYTE m_originalSeverity;  // Alarm's original severity
   BYTE m_state;             // Current state
   BYTE m_helpDeskState;     // State of alarm in helpdesk system
   uint32_t m_ackByUser;       // ID of user who was acknowledged this alarm (0 for system)
   uint32_t m_resolvedByUser;  // ID of user who was resolved this alarm (0 for system)
   uint32_t m_termByUser;      // ID of user who was terminated this alarm (0 for system)
   time_t m_ackTimeout;      // Sticky acknowledgment end time, 0 if acknowledged without timeout
   uint32_t m_repeatCount;
   uint32_t m_timeout;
   uint32_t m_timeoutEvent;
   uint32_t m_flapDetectionCount;   // Flap detection settings from EPP rule (not persisted, restored from rule on startup)
   uint32_t m_flapDetectionWindow;
   time_t m_lastFlapTransitionTime; // Time of last transition between active and resolved states while flapping
   bool m_flapping;
   bool m_terminationPending;       // Termination by key deferred because alarm is flapping
   TCHAR m_message[MAX_EVENT_MSG_LENGTH];
   TCHAR m_key[MAX_DB_STRING];
   TCHAR m_helpDeskRef[MAX_HELPDESK_REF_LEN];
   TCHAR *m_impact;
   uint32_t m_commentCount;     // Number of comments added to alarm
   IntegerArray<uint64_t> m_relatedEvents;
   IntegerArray<uint32_t> m_alarmCategoryList;
   uint32_t m_notificationCode; // notification code used when sending client notifications
   IntegerArray<uint32_t> m_subordinateAlarms;

   StringBuffer categoryListToString();
   void executeHookScript();
   void updateStateChangeLog(int prevState, uint32_t userId);
   struct AlarmDbWriteRequest *createDbWriteSnapshot(int type);

public:
   Alarm(Event *event, uint32_t parentAlarmId, const TCHAR *rcaScriptName, const uuid& ruleGuid, const TCHAR *ruleDescription,
            const TCHAR *message, const TCHAR *key, const TCHAR *impact, int severity, uint32_t timeout,
            uint32_t timeoutEvent, uint32_t ackTimeout, const IntegerArray<uint32_t>& alarmCategoryList,
            uint32_t flapDetectionCount, uint32_t flapDetectionWindow, bool flapping);
   Alarm(DB_HANDLE hdb, DB_RESULT hResult, int row);
   Alarm(const Alarm *src, bool copyEvents, uint32_t notificationCode = 0);
   ~Alarm();

   uint64_t getSourceEventId() const { return m_sourceEventId; }
   uint32_t getAlarmId() const { return m_alarmId; }
   uint32_t getParentAlarmId() const { return m_parentAlarmId; }
   const TCHAR *getRcaScriptName() const { return CHECK_NULL_EX(m_rcaScriptName); }
   time_t getCreationTime() const { return m_creationTime; }
   time_t getLastChangeTime() const { return m_lastChangeTime; }
   const uuid& getRuleGuid() const { return m_ruleGuid; }
   const TCHAR *getRuleDescription() const { return m_ruleDescription; }
   uint32_t getSourceObject() const { return m_sourceObject; }
   int32_t getZoneUIN() const { return m_zoneUIN; }
   uint32_t getSourceEventCode() const { return m_sourceEventCode; }
   const TCHAR *getEventTags() const { return m_eventTags; }
   uint32_t getDciId() const { return m_dciId; }
   BYTE getCurrentSeverity() const { return m_currentSeverity; }
   BYTE getOriginalSeverity() const { return m_originalSeverity; }
   BYTE getState() const { return m_state; }
   BYTE getHelpDeskState() const { return m_helpDeskState; }
   uint32_t getAckByUser() const { return m_ackByUser; }
   uint32_t getResolvedByUser() const { return m_resolvedByUser; }
   uint32_t getTermByUser() const { return m_termByUser; }
   time_t getAckTimeout() const { return m_ackTimeout; }
   uint32_t getRepeatCount() const { return m_repeatCount; }
   uint32_t getTimeout() const { return m_timeout; }
   uint32_t getTimeoutEvent() const { return m_timeoutEvent; }
   bool isFlapping() const { return m_flapping; }
   bool isTerminationPending() const { return m_terminationPending; }
   uint32_t getFlapDetectionCount() const { return m_flapDetectionCount; }
   uint32_t getFlapDetectionWindow() const { return m_flapDetectionWindow; }
   time_t getLastFlapTransitionTime() const { return m_lastFlapTransitionTime; }
   const TCHAR *getMessage() const { return m_message; }
   const TCHAR *getKey() const { return m_key; }
   const TCHAR *getHelpDeskRef() const { return m_helpDeskRef; }
   const TCHAR *getImpact() const { return CHECK_NULL_EX(m_impact); }
   uint32_t getCommentCount() const { return m_commentCount; }
   uint32_t getNotificationCode() const { return m_notificationCode; }
   uint64_t getMemoryUsage() const;

   void fillMessage(NXCPMessage *msg) const;
   json_t *toJson() const;

   String requestAIAssistantComment(uint32_t userId = 0) const;

   NXSL_Value *categoryListToNXSLArray(NXSL_VM *vm) const;
   NXSL_Value *relatedEventsToNXSLArray(NXSL_VM *vm) const;
   json_t *categoryListToJson() const;

   void createInDatabase();
   void updateInDatabase();

   void clearTimeout() { m_timeout = 0; }
   void setFlapDetectionSettings(uint32_t count, uint32_t window) { m_flapDetectionCount = count; m_flapDetectionWindow = window; }
   void deferTermination(Event *event);
   void clearFlapping();
   void postFlappingEvent(uint32_t eventCode) const;
   void onAckTimeoutExpiration() { m_ackTimeout = 0; m_state = ALARM_STATE_OUTSTANDING; }

   void addRelatedEvent(uint64_t eventId) { m_relatedEvents.add(eventId); }
   bool isEventRelated(uint64_t eventId) const { return m_relatedEvents.contains(eventId); }

   void updateFromEvent(Event *event, uint32_t parentAlarmId, const TCHAR *rcaScriptName, const uuid& ruleGuid, const TCHAR *ruleDescription, int state, int severity, uint32_t timeout,
            uint32_t timeoutEvent, uint32_t ackTimeout, const TCHAR *message, const TCHAR *impact, const IntegerArray<uint32_t>& alarmCategoryList,
            uint32_t flapDetectionCount, uint32_t flapDetectionWindow);
   void updateParentAlarm(uint32_t parentAlarmId);
   uint32_t acknowledge(GenericClientSession *session, bool sticky, uint32_t acknowledgmentActionTime);
   void resolve(uint32_t userId, Event *event, bool terminate, bool notify);
   uint32_t openHelpdeskIssue(TCHAR *hdref);
   uint32_t setHelpdeskReference(const TCHAR *hdref);
   void onHelpdeskIssueClose() { m_helpDeskState = ALARM_HELPDESK_CLOSED; }
   void unlinkFromHelpdesk() { m_helpDeskState = ALARM_HELPDESK_IGNORED; m_helpDeskRef[0] = 0; }
   uint32_t updateAlarmComment(uint32_t *commentId, const TCHAR *text, uint32_t userId, bool syncWithHelpdesk);
   uint32_t deleteComment(uint32_t commentId);

   void addSubordinateAlarm(uint32_t alarmId);
   void removeSubordinateAlarm(uint32_t alarmId);
   const IntegerArray<uint32_t>& getSubordinateAlarms() const { return m_subordinateAlarms; }
   void detachFromParent();

   bool checkCategoryAccess(uint32_t userId, uint64_t systemAccessRights) const;
   bool checkCategoryAccess(GenericClientSession *session) const;
   bool checkScriptAccess(NXSL_VM *vm, uint64_t requiredAccess) const;
   bool checkContextAccess(const NetObj& object, uint32_t userId, uint64_t systemAccessRights) const;
   bool checkContextAccess(const NetObj& object, GenericClientSession *session) const;
};

/**
 * Alarm category
 */
class AlarmCategory
{
private:
   uint32_t m_id;
   TCHAR *m_name;
   TCHAR *m_description;
   IntegerArray<uint32_t> m_acl;

public:
   AlarmCategory(uint32_t id);
   AlarmCategory(DB_RESULT hResult, int row, IntegerArray<uint32_t> *aclCache);
   AlarmCategory(uint32_t id, const TCHAR *name, const TCHAR *description);
   AlarmCategory(const AlarmCategory& src);
   ~AlarmCategory();

   uint32_t getId() const { return m_id; }
   const TCHAR *getName() const { return m_name; }
   const TCHAR *getDescription() const { return m_description; }

   bool checkAccess(uint32_t userId);
   bool removeUserFromACL(uint32_t userId) { return m_acl.remove(m_acl.indexOf(userId)); }

   void fillMessage(NXCPMessage *msg, uint32_t baseId) const;
   void modifyFromMessage(const NXCPMessage& msg);
   void modifyFromJson(json_t *json);
   void updateDescription(const TCHAR *description) { MemFree(m_description); m_description = MemCopyString(description); }
   bool saveToDatabase() const;
   json_t *toJson() const;
};

/**
 * Alarm comments
 */
class AlarmComment
{
private:
   uint32_t m_id;
   time_t m_changeTime;
   uint32_t m_userId;
   TCHAR *m_text;

public:
   AlarmComment(uint32_t id, time_t changeTime, uint32_t userId, TCHAR *text);
   ~AlarmComment() { MemFree(m_text); }

   uint32_t getId() const { return m_id; }
   time_t getChangeTime() const { return m_changeTime; }
   uint32_t getUserId() const { return m_userId; }
   const TCHAR *getText() const { return m_text; }
};

/**
 * Alarm severity text from code
 */
static inline const char *AlarmSeverityTextFromCode(int code)
{
   switch(code)
   {
      case SEVERITY_CRITICAL:
         return "critical";
      case SEVERITY_MAJOR:
         return "major";
      case SEVERITY_MINOR:
         return "minor";
      case SEVERITY_NORMAL:
         return "normal";
      case SEVERITY_WARNING:
         return "warning";
      default:
         return "unknown";
   }
}

/**
 * Functions
 */
bool InitAlarmManager();
void ActivateAlarmManager();
void ShutdownAlarmManager();
void SyncAlarmFromDatabase(uint32_t alarmId);
void SyncObjectAlarmsFromDatabase(uint32_t objectId);

void SendAlarmsToClient(uint32_t requestId, ClientSession *session);

uint32_t NXCORE_EXPORTABLE GetAlarm(uint32_t alarmId, NXCPMessage *msg, GenericClientSession *session);
ObjectArray<Alarm> NXCORE_EXPORTABLE *GetAlarms(uint32_t objectId = 0, bool recursive = false);
Alarm NXCORE_EXPORTABLE *FindAlarmById(UINT32 alarmId);
uint32_t NXCORE_EXPORTABLE GetAlarmEvents(uint32_t alarmId, NXCPMessage *msg, GenericClientSession *session);
shared_ptr<NetObj> NXCORE_EXPORTABLE GetAlarmSourceObject(uint32_t alarmId, bool alreadyLocked = false, bool useDatabase = false);
shared_ptr<NetObj> NXCORE_EXPORTABLE GetAlarmSourceObject(const TCHAR *hdref);
int GetMostCriticalAlarmForObject(uint32_t objectId);
std::array<int, 5> GetAlarmStatsForObject(uint32_t objectId);
uint32_t GetAlarmCount();
uint64_t GetAlarmMemoryUsage();
Alarm NXCORE_EXPORTABLE *LoadAlarmFromDatabase(uint32_t alarmId);

uint32_t NXCORE_EXPORTABLE CreateNewAlarm(const uuid& rule, const TCHAR *rule_description, const TCHAR *message, const TCHAR *key, const TCHAR *impact,
         int severity, uint32_t timeout, uint32_t timeoutEvent, uint32_t parentAlarmId, const TCHAR *rcaScriptName, Event *event,
         uint32_t ackTimeout, const IntegerArray<uint32_t>& alarmCategoryList, bool openHelpdeskIssue, bool addAiComment,
         uint32_t flapDetectionCount, uint32_t flapDetectionWindow);
uint32_t NXCORE_EXPORTABLE AckAlarmById(uint32_t dwAlarmId, GenericClientSession *session, bool sticky, uint32_t acknowledgmentActionTime, bool includeSubordinates);
uint32_t NXCORE_EXPORTABLE AckAlarmByHDRef(const TCHAR *hdref, GenericClientSession *session, bool sticky, uint32_t acknowledgmentActionTime);
uint32_t NXCORE_EXPORTABLE ResolveAlarmById(uint32_t alarmId, GenericClientSession *session, bool terminate, bool includeSubordinates);
void NXCORE_EXPORTABLE ResolveAlarmsById(const IntegerArray<uint32_t>& alarmIds, IntegerArray<uint32_t> *failIds,
         IntegerArray<uint32_t> *failCodes, GenericClientSession *session, bool terminate, bool includeSubordinates);
void NXCORE_EXPORTABLE ResolveAlarmByKey(const TCHAR *key, bool useRegexp, bool terminate, Event *event);
void NXCORE_EXPORTABLE ResolveAlarmByDCObjectId(uint32_t dciId, bool terminate);
uint32_t NXCORE_EXPORTABLE ResolveAlarmByHDRef(const TCHAR *hdref, GenericClientSession *session, bool terminate);
uint32_t NXCORE_EXPORTABLE ResolveAlarmByHDRef(const TCHAR *hdref);
uint32_t NXCORE_EXPORTABLE TerminateAlarmByHDRef(const TCHAR *hdref);

uint32_t NXCORE_EXPORTABLE AddAlarmComment(const TCHAR *hdref, const TCHAR *text, uint32_t userId);
uint32_t NXCORE_EXPORTABLE AddAlarmSystemComment(const TCHAR *hdref, const TCHAR *text);
uint32_t NXCORE_EXPORTABLE UpdateAlarmComment(uint32_t alarmId, uint32_t *noteId, const TCHAR *text, uint32_t userId, bool syncWithHelpdesk = true);
uint32_t NXCORE_EXPORTABLE DeleteAlarmCommentByID(uint32_t alarmId, uint32_t noteId);
uint32_t NXCORE_EXPORTABLE GetAlarmComments(uint32_t alarmId, NXCPMessage *msg);
ObjectArray<AlarmComment> NXCORE_EXPORTABLE *GetAlarmComments(uint32_t alarmId);
json_t NXCORE_EXPORTABLE *GetAlarmEventsAsJson(uint32_t alarmId);

bool DeleteObjectAlarms(uint32_t objectId, DB_HANDLE hdb);

uint32_t CreateHelpdeskIssue(const TCHAR *description, TCHAR *hdref);
uint32_t OpenHelpdeskIssue(uint32_t alarmId, GenericClientSession *session, TCHAR *hdref);
uint32_t AddHelpdeskIssueComment(const TCHAR *hdref, const TCHAR *text);
uint32_t GetHelpdeskIssueUrlFromAlarm(uint32_t alarmId, uint32_t userId, TCHAR *url, size_t size, GenericClientSession *session);
uint32_t GetHelpdeskIssueUrl(const TCHAR *hdref, TCHAR *url, size_t size);
uint32_t GetHelpdeskIssueState(const TCHAR *hdref, bool *open);
uint32_t NXCORE_EXPORTABLE SetHelpdeskReference(uint32_t alarmId, const TCHAR *hdref);
uint32_t NXCORE_EXPORTABLE CloseHelpdeskIssue(uint32_t alarmId);
uint32_t UnlinkHelpdeskIssueById(uint32_t alarmId, GenericClientSession *session);
uint32_t UnlinkHelpdeskIssueByHDRef(const TCHAR *hdref, GenericClientSession *session);

/**
 * Alarm category functions
 */
void GetAlarmCategories(NXCPMessage *msg);
uint32_t UpdateAlarmCategory(const NXCPMessage& request, uint32_t *returnId);
uint32_t NXCORE_EXPORTABLE DeleteAlarmCategory(uint32_t id);
bool CheckAlarmCategoryAccess(uint32_t userId, uint32_t categoryId);
void DeleteUserFromAlarmCategories(uint32_t userId);
void LoadAlarmCategories();
AlarmCategory *GetAlarmCategory(uint32_t id);
bool IsValidAlarmCategoryId(uint32_t id);
uint32_t UpdateAlarmCategoryDescription(const TCHAR *name, const TCHAR *description);
uint32_t FindAlarmCategoryIdByName(const TCHAR *name);
uint32_t CreateAlarmCategory(const TCHAR *name, const TCHAR *description);
json_t NXCORE_EXPORTABLE *GetAlarmCategoriesAsJson();
json_t NXCORE_EXPORTABLE *GetAlarmCategoryAsJson(uint32_t id);
uint32_t NXCORE_EXPORTABLE ModifyAlarmCategoryFromJson(uint32_t id, json_t *json, uint32_t *returnId);

/**
 * Alarm summary emails
 */
void SendAlarmSummaryEmail(const shared_ptr<ScheduledTaskParameters>& parameters);
void EnableAlarmSummaryEmails();

#endif
