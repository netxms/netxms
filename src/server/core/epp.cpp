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
** File: epp.cpp
**
**/

#include "nxcore.h"
#include <nms_users.h>
#include <nms_incident.h>
#include <nxcore_ps.h>
#include <nxai.h>
#include <algorithm>
#include <unordered_map>
#include <unordered_set>

#define DEBUG_TAG _T("event.policy")

/**
 * Minimal interval (in seconds) between SYS_EPP_CHAIN_LOOP events posted for the same chain call
 */
#define EPP_CHAIN_LOOP_REPORT_INTERVAL 86400

void StartDowntime(uint32_t objectId, String tag);
void EndDowntime(uint32_t objectId, String tag);

void ProcessEventWithAIAssistant(Event *event, const shared_ptr<NetObj>& object, const wchar_t *instructions);

/**
 * Default event policy rule constructor
 */
EPRule::EPRule(uint32_t id) : m_chainCalls(0, 4, Ownership::True), m_timeFrames(0, 16, Ownership::True), m_actions(0, 16, Ownership::True)
{
   m_id = id;
   m_guid = uuid::generate();
   m_version = 1;
   m_baseVersion = 0;
   m_modified = false;
   m_modificationTime = 0;
   m_flags = 0;
   m_chainId = 0;
   m_chainName = L"Main";
   m_comments = nullptr;
   m_alarmSeverity = 0;
   m_alarmKey = nullptr;
   m_alarmMessage = nullptr;
   m_alarmImpact = nullptr;
   m_rcaScriptName = nullptr;
   m_alarmCategoryScriptName = nullptr;
   m_filterScriptSource = nullptr;
   m_filterScript = nullptr;
   m_actionScriptSource = nullptr;
   m_actionScript = nullptr;
	m_alarmTimeout = 0;
	m_alarmTimeoutEvent = EVENT_ALARM_TIMEOUT;
   m_alarmFlapCount = 0;
   m_alarmFlapWindow = 0;
	m_downtimeTag[0] = 0;
	m_aiInstructions = nullptr;
   m_incidentDelay = 0;
   m_incidentTitle = nullptr;
   m_incidentDescription = nullptr;
   m_incidentAIAnalysisDepth = 0;
   m_incidentAIPrompt = nullptr;
}

/**
 * Create rule from config entry
 */
EPRule::EPRule(const ConfigEntry& config, ImportContext *context, bool nxslV5) : m_chainCalls(0, 4, Ownership::True), m_timeFrames(0, 16, Ownership::True), m_actions(0, 16, Ownership::True)
{
   m_id = 0;
   m_guid = config.getSubEntryValueAsUUID(_T("guid"));
   if (m_guid.isNull())
      m_guid = uuid::generate(); // generate random GUID if rule was imported without GUID
   m_version = 1;
   m_baseVersion = 0;
   m_modified = false;
   m_modificationTime = 0;
   m_flags = config.getSubEntryValueAsUInt(_T("flags"));
   m_chainId = 0;
   m_chainName = L"Main";

	ConfigEntry *eventsRoot = config.findEntry(_T("events"));
   if (eventsRoot != nullptr)
   {
      unique_ptr<ObjectArray<ConfigEntry>> events = eventsRoot->getSubEntries(_T("event#*"));
      for(int i = 0; i < events->size(); i++)
      {
         shared_ptr<EventTemplate> e = FindEventTemplate(events->get(i)->getSubEntryValue(_T("name"), 0, _T("<unknown>")));
         if (e != nullptr && !m_events.contains(e->getCode()))
         {
            m_events.add(e->getCode());
         }
         else
         {
            context->log(NXLOG_WARNING, _T("EPRule::EPRule()"),
               _T("Event processing policy rule import: rule \"%s\" refers to unknown event template \"%s\""),
               m_guid.toString().cstr(),
               events->get(i)->getSubEntryValue(_T("name"), 0, _T("<unknown>")));
         }
      }

      // If all event references failed to resolve the event list became empty, which at runtime means
      // "match any event". Disable such a rule instead of silently inverting it into a catch-all.
      if ((events->size() > 0) && m_events.isEmpty())
      {
         m_flags |= RF_DISABLED;
         context->log(NXLOG_WARNING, _T("EPRule::EPRule()"),
            _T("Event processing policy rule import: rule \"%s\" has no valid event references after import and was disabled to prevent it from matching all events"),
            m_guid.toString().cstr());
      }
   }

   ConfigEntry *timeFrameRoot = config.findEntry(_T("timeFrames"));
   if (timeFrameRoot != nullptr)
   {
      unique_ptr<ObjectArray<ConfigEntry>> frames = timeFrameRoot->getSubEntries(_T("timeFrame#*"));
      for(int i = 0; i < frames->size(); i++)
      {
         uint32_t time = frames->get(i)->getAttributeAsUInt(L"time");
         uint64_t date = frames->get(i)->getAttributeAsUInt64(L"date");
         m_timeFrames.add(new TimeFrame(time, date));
      }
   }

   m_comments = MemCopyString(config.getSubEntryValue(_T("comments"), 0, _T("")));
   m_alarmSeverity = config.getSubEntryValueAsInt(_T("alarmSeverity"));
	m_alarmTimeout = config.getSubEntryValueAsUInt(_T("alarmTimeout"));
	m_alarmTimeoutEvent = config.getSubEntryValueAsUInt(_T("alarmTimeoutEvent"), 0, EVENT_ALARM_TIMEOUT);
   m_alarmFlapCount = config.getSubEntryValueAsUInt(L"alarmFlapCount");
   m_alarmFlapWindow = config.getSubEntryValueAsUInt(L"alarmFlapWindow");
   checkAlarmSettings(context);
   m_alarmKey = MemCopyString(config.getSubEntryValue(_T("alarmKey")));
   m_alarmMessage = MemCopyString(config.getSubEntryValue(_T("alarmMessage")));
   m_alarmImpact = MemCopyString(config.getSubEntryValue(_T("alarmImpact")));
   m_rcaScriptName = MemCopyString(config.getSubEntryValue(L"rootCauseAnalysisScript"));
   m_alarmCategoryScriptName = MemCopyString(config.getSubEntryValue(L"alarmCategoryScript"));
   // Configurations exported by older versions use "aiAgentInstructions"
   const wchar_t *aiInstructions = config.getSubEntryValue(L"aiInstructions");
   m_aiInstructions = MemCopyString((aiInstructions != nullptr) ? aiInstructions : config.getSubEntryValue(L"aiAgentInstructions"));

   wcslcpy(m_downtimeTag, config.getSubEntryValue(L"downtimeTag", 0, L""), MAX_DOWNTIME_TAG_LENGTH);

   ConfigEntry *pStorageEntry = config.findEntry(L"pStorageActions");
   if (pStorageEntry != nullptr)
   {
      unique_ptr<ObjectArray<ConfigEntry>> tmp = pStorageEntry->getSubEntries(L"set#*");
      for(int i = 0; i < tmp->size(); i++)
      {
         m_pstorageSetActions.set(tmp->get(i)->getAttribute(L"key"), tmp->get(i)->getValue());
      }

      tmp = pStorageEntry->getSubEntries(L"delete#*");
      for(int i = 0; i < tmp->size(); i++)
      {
         m_pstorageDeleteActions.add(tmp->get(i)->getAttribute(L"key"));
      }
   }

   ConfigEntry *customAttributeEntry = config.findEntry(L"customAttributeActions");
   if (customAttributeEntry != nullptr)
   {
      unique_ptr<ObjectArray<ConfigEntry>> tmp = customAttributeEntry->getSubEntries(_T("set#*"));
      for(int i = 0; i < tmp->size(); i++)
      {
         m_customAttributeSetActions.set(tmp->get(i)->getAttribute(_T("name")), tmp->get(i)->getValue());
      }

      tmp = customAttributeEntry->getSubEntries(_T("delete#*"));
      for(int i = 0; i < tmp->size(); i++)
      {
         m_customAttributeDeleteActions.add(tmp->get(i)->getAttribute(_T("name")));
      }
   }

   ConfigEntry *alarmCategoriesEntry = config.findEntry(_T("alarmCategories"));
   if(alarmCategoriesEntry != nullptr)
   {
      unique_ptr<ObjectArray<ConfigEntry>> categories = alarmCategoriesEntry->getSubEntries(_T("category#*"));
      if (categories != nullptr)
      {
         for (int i = 0; i < categories->size(); i++)
         {
            const TCHAR *name = categories->get(i)->getAttribute(L"name");
            const TCHAR *description = categories->get(i)->getValue();

            if ((name != nullptr) && (*name != 0))
            {
               uint32_t id = UpdateAlarmCategoryDescription(name, CHECK_NULL_EX(description));
               if (id > 0)
               {
                  m_alarmCategoryList.add(id);
               }
               else
               {
                  m_alarmCategoryList.add(CreateAlarmCategory(name, CHECK_NULL_EX(description)));
               }
            }
         }
      }
   }

   if (nxslV5)
   {
      m_filterScriptSource = MemCopyString(config.getSubEntryValue(_T("script"), 0, _T("")));
   }
   else
   {
      std::string output = NXSLConvertToV5(config.getSubEntryValue(_T("script"), 0, _T("")));
      m_filterScriptSource = WideStringFromUTF8String(output.c_str());
   }
   if ((m_filterScriptSource != nullptr) && (*m_filterScriptSource != 0))
   {
      m_filterScript = CompileServerScript(m_filterScriptSource, SCRIPT_CONTEXT_EVENT_PROC, nullptr, 0, _T("EPP::Filter::%s::%u"), m_chainName.cstr(), m_id + 1);
      if (m_filterScript == nullptr)
      {
         nxlog_write(NXLOG_ERROR, _T("Failed to compile evaluation script for event processing policy rule #%u in chain \"%s\""), m_id + 1, m_chainName.cstr());
      }
   }
   else
   {
      m_filterScript = nullptr;
   }

   if (nxslV5)
   {
      m_actionScriptSource = MemCopyString(config.getSubEntryValue(_T("actionScript"), 0, _T("")));
   }
   else
   {
      std::string output = NXSLConvertToV5(config.getSubEntryValue(_T("actionScript"), 0, _T("")));
      m_actionScriptSource = WideStringFromUTF8String(output.c_str());
   }
   if ((m_actionScriptSource != nullptr) && (*m_actionScriptSource != 0))
   {
      m_actionScript = CompileServerScript(m_actionScriptSource, SCRIPT_CONTEXT_EVENT_PROC, nullptr, 0, _T("EPP::Action::%s::%u"), m_chainName.cstr(), m_id + 1);
      if (m_actionScript == nullptr)
      {
         nxlog_write(NXLOG_ERROR, _T("Failed to compile action script for event processing policy rule #%u in chain \"%s\""), m_id + 1, m_chainName.cstr());
      }
   }
   else
   {
      m_actionScript = nullptr;
   }

   ConfigEntry *actionsRoot = config.findEntry(L"actions");
   if (actionsRoot != nullptr)
   {
      unique_ptr<ObjectArray<ConfigEntry>> actions = actionsRoot->getSubEntries(L"action#*");
      for(int i = 0; i < actions->size(); i++)
      {
         uuid guid = actions->get(i)->getSubEntryValueAsUUID(_T("guid"));
         const TCHAR *timerDelay = actions->get(i)->getSubEntryValue(_T("timerDelay"));
         const TCHAR *timerKey = actions->get(i)->getSubEntryValue(_T("timerKey"));
         const TCHAR *blockingTimerKey = actions->get(i)->getSubEntryValue(_T("blockingTimerKey"));
         const TCHAR *snoozeTime = actions->get(i)->getSubEntryValue(_T("snoozeTime"));
         bool active = actions->get(i)->getSubEntryValueAsBoolean(_T("active"), 0, true);
         uint32_t actionId = 0;
         if (!guid.isNull())
         {
            actionId = FindActionByGUID(guid);
         }
         if (actionId == 0)
         {
            uint32_t id = actions->get(i)->getId();
            if (IsValidActionId(id))
               actionId = id;
         }
         if (actionId != 0)
         {
            m_actions.add(new ActionExecutionConfiguration(actionId, MemCopyString(timerDelay), MemCopyString(snoozeTime), MemCopyString(timerKey), MemCopyString(blockingTimerKey), active));
         }
         else
         {
            context->log(NXLOG_WARNING, _T("EPRule::EPRule()"),
               _T("Event processing policy rule import: rule \"%s\" references action that does not exist (GUID=%s, ID=%u)"),
               m_guid.toString().cstr(), guid.isNull() ? _T("N/A") : guid.toString().cstr(), actions->get(i)->getId());
         }
      }
   }

   ConfigEntry *timerCancellationsRoot = config.findEntry(L"timerCancellations");
   if (timerCancellationsRoot != nullptr)
   {
      ConfigEntry *keys = timerCancellationsRoot->findEntry(L"timerKey");
      if (keys != nullptr)
      {
         for(int i = 0; i < keys->getValueCount(); i++)
         {
            const TCHAR *v = keys->getValue(i);
            if ((v != nullptr) && (*v != 0))
               m_timerCancellations.add(v);
         }
      }
   }

   // Incident creation settings
   m_incidentDelay = config.getSubEntryValueAsUInt(_T("incidentDelay"));
   m_incidentTitle = MemCopyString(config.getSubEntryValue(_T("incidentTitle")));
   m_incidentDescription = MemCopyString(config.getSubEntryValue(_T("incidentDescription")));

   // AI incident analysis settings
   m_incidentAIAnalysisDepth = config.getSubEntryValueAsInt(_T("incidentAIAnalysisDepth"));
   m_incidentAIPrompt = MemCopyString(config.getSubEntryValue(_T("incidentAIPrompt")));
}

/**
 * Create rule from JSON object. Import context is optional - if not provided (e.g. when called from
 * the web API), a throwaway context is used so warnings are still written to the server log.
 */
EPRule::EPRule(json_t *json, ImportContext *context) : m_chainCalls(0, 4, Ownership::True), m_timeFrames(0, 16, Ownership::True), m_actions(0, 16, Ownership::True)
{
   ImportContext localImportContext;
   if (context == nullptr)
      context = &localImportContext;

   m_id = 0;
   m_guid = json_object_get_uuid(json, "guid");
   if (m_guid.isNull())
      m_guid = uuid::generate(); // generate random GUID if rule was imported without GUID
   m_version = 1;
   m_baseVersion = 0;
   m_modified = false;
   m_modificationTime = 0;
   m_flags = json_object_get_uint32(json, "flags");
   m_chainId = 0;   // Owning chain is set by the caller (import driver resolves it by GUID, chain save by chain being saved)
   m_chainName = L"Main";

   // Chain calls: chain IDs (API form) or chain GUIDs (export record form); calls to unknown chains are dropped
   json_t *chainCallsArray = json_object_get(json, "chainCalls");
   if (json_is_array(chainCallsArray))
   {
      EventProcessingPolicy *policy = GetEventProcessingPolicy();
      size_t chainCallIndex;
      json_t *chainCallItem;
      json_array_foreach(chainCallsArray, chainCallIndex, chainCallItem)
      {
         if (json_is_integer(chainCallItem))
         {
            uint32_t chainId = static_cast<uint32_t>(json_integer_value(chainCallItem));
            if (policy->chainExists(chainId))
               m_chainCalls.add(new EPRuleChainCall(chainId));
            else
               context->log(NXLOG_WARNING, _T("EPRule::EPRule()"), _T("Event processing rule %s calls unknown chain [%u] - the call is dropped"), m_guid.toString().cstr(), chainId);
         }
         else if (json_is_string(chainCallItem))
         {
            uuid targetGuid = uuid::parse(String(json_string_value(chainCallItem), "utf8"));
            int32_t chainId = targetGuid.isNull() ? -1 : policy->findChainIdByGuid(targetGuid);
            if (chainId >= 0)
               m_chainCalls.add(new EPRuleChainCall(static_cast<uint32_t>(chainId)));
            else
               context->log(NXLOG_WARNING, _T("EPRule::EPRule()"), _T("Event processing rule %s calls unknown chain %hs - the call is dropped"), m_guid.toString().cstr(), json_string_value(chainCallItem));
         }
      }
   }

   // Import events - JSON format uses event objects with name property
   json_t *eventsArray = json_object_get(json, "events");
   if (json_is_array(eventsArray))
   {
      size_t index;
      json_t *eventItem;
      json_array_foreach(eventsArray, index, eventItem)
      {
         if (json_is_object(eventItem))
         {
            // First try to match by name
            String eventName = json_object_get_string(eventItem, "name", nullptr);
            uint32_t eventCode = 0;

            if (!eventName.isEmpty())
            {
               eventCode = EventCodeFromName(eventName, 0);
            }

            if (eventCode != 0 && !m_events.contains(eventCode))
            {
               m_events.add(eventCode);
            }
            else
            {
               context->log(NXLOG_WARNING, _T("EPRule::EPRule()"),
                  _T("Event processing policy rule import: rule \"%s\" refers to unknown event \"%s\" (ID not provided or invalid)"),
                  m_guid.toString().cstr(), eventName.isEmpty() ? _T("(unnamed)") : eventName.cstr());
            }
         }
         else if (json_is_integer(eventItem))
         {
            uint32_t eventCode = static_cast<uint32_t>(json_integer_value(eventItem));
            if ((eventCode != 0) && !m_events.contains(eventCode))
               m_events.add(eventCode);
         }
      }

      // If all event references failed to resolve the event list became empty, which at runtime means
      // "match any event". Disable such a rule instead of silently inverting it into a catch-all.
      if ((json_array_size(eventsArray) > 0) && m_events.isEmpty())
      {
         m_flags |= RF_DISABLED;
         context->log(NXLOG_WARNING, _T("EPRule::EPRule()"),
            _T("Event processing policy rule import: rule \"%s\" has no valid event references after import and was disabled to prevent it from matching all events"),
            m_guid.toString().cstr());
      }
   }

   wchar_t referrerDescription[256];
   nx_swprintf(referrerDescription, 256, L"event processing policy rule \"%s\"", m_guid.toString().cstr());

   // Import sources
   json_t *sourcesArray = json_object_get(json, "sources");
   if (json_is_array(sourcesArray))
   {
      size_t index;
      json_t *sourceItem;
      json_array_foreach(sourcesArray, index, sourceItem)
      {
         if (json_is_object(sourceItem))
         {
            String sourceName = json_object_get_string(sourceItem, "name", L"");
            int classHint = json_object_get_int32(sourceItem, "class", -1);
            uint32_t resolved = ResolveImportedObjectReference(
                  json_object_get_uuid(sourceItem, "guid"),
                  json_object_get_boolean(sourceItem, "localManagement", false),
                  sourceName.cstr(), classHint, context, L"Source object", referrerDescription);
            if (resolved != 0)
               m_sources.add(resolved);
         }
         else if (json_is_integer(sourceItem))
         {
            uint32_t objectId = static_cast<uint32_t>(json_integer_value(sourceItem));
            if ((objectId != 0) && (FindObjectById(objectId) != nullptr))
               m_sources.add(objectId);
            else
               context->log(NXLOG_WARNING, _T("EPRule::EPRule()"),
                  _T("Event processing policy rule import: rule \"%s\" refers to non-existent source object [%u]"),
                  m_guid.toString().cstr(), objectId);
         }
      }
   }

   // Import source exclusions
   json_t *sourceExclusionsArray = json_object_get(json, "sourceExclusions");
   if (json_is_array(sourceExclusionsArray))
   {
      size_t index;
      json_t *sourceItem;
      json_array_foreach(sourceExclusionsArray, index, sourceItem)
      {
         if (json_is_object(sourceItem))
         {
            String sourceName = json_object_get_string(sourceItem, "name", L"");
            int classHint = json_object_get_int32(sourceItem, "class", -1);
            uint32_t resolved = ResolveImportedObjectReference(
                  json_object_get_uuid(sourceItem, "guid"),
                  json_object_get_boolean(sourceItem, "localManagement", false),
                  sourceName.cstr(), classHint, context, L"Source exclusion", referrerDescription);
            if (resolved != 0)
               m_sourceExclusions.add(resolved);
         }
         else if (json_is_integer(sourceItem))
         {
            uint32_t objectId = static_cast<uint32_t>(json_integer_value(sourceItem));
            if ((objectId != 0) && (FindObjectById(objectId) != nullptr))
               m_sourceExclusions.add(objectId);
            else
               context->log(NXLOG_WARNING, _T("EPRule::EPRule()"),
                  _T("Event processing policy rule import: rule \"%s\" refers to non-existent source exclusion object [%u]"),
                  m_guid.toString().cstr(), objectId);
         }
      }
   }

   // Import time frames
   json_t *timeFramesArray = json_object_get(json, "timeFrames");
   if (json_is_array(timeFramesArray))
   {
      size_t index;
      json_t *timeFrame;
      json_array_foreach(timeFramesArray, index, timeFrame)
      {
         if (json_is_object(timeFrame))
         {
            uint32_t time = json_object_get_uint32(timeFrame, "time");
            uint64_t date = json_object_get_uint64(timeFrame, "date");
            m_timeFrames.add(new TimeFrame(time, date));
         }
      }
   }

   // Import actions
   json_t *actionsArray = json_object_get(json, "actions");
   if (json_is_array(actionsArray))
   {
      size_t index;
      json_t *action;
      json_array_foreach(actionsArray, index, action)
      {
         if (json_is_object(action))
         {
            String timerDelay = json_object_get_string(action, "timerDelay", _T(""));
            String timerKey = json_object_get_string(action, "timerKey", _T(""));
            String blockingTimerKey = json_object_get_string(action, "blockingTimerKey", _T(""));
            String snoozeTime = json_object_get_string(action, "snoozeTime", _T(""));
            bool active = json_object_get_boolean(action, "active", true);

            // Try GUID-based lookup first, then fall back to ID
            uint32_t actionId = 0;
            uuid actionGuid = json_object_get_uuid(action, "guid");
            if (!actionGuid.isNull())
               actionId = FindActionByGUID(actionGuid);
            if (actionId == 0)
            {
               actionId = json_object_get_uint32(action, "id");
               if (!IsValidActionId(actionId))
                  actionId = 0;
            }

            if (actionId != 0)
            {
               m_actions.add(new ActionExecutionConfiguration(actionId,
                  timerDelay.isEmpty() ? nullptr : MemCopyString(timerDelay),
                  snoozeTime.isEmpty() ? nullptr : MemCopyString(snoozeTime),
                  timerKey.isEmpty() ? nullptr : MemCopyString(timerKey),
                  blockingTimerKey.isEmpty() ? nullptr : MemCopyString(blockingTimerKey),
                  active));
            }
            else
            {
               context->log(NXLOG_WARNING, _T("EPRule::EPRule()"),
                  _T("Event processing policy rule import: rule \"%s\" references action that does not exist (GUID=%s, ID=%u)"),
                  m_guid.toString().cstr(), actionGuid.isNull() ? _T("N/A") : actionGuid.toString().cstr(), json_object_get_uint32(action, "id"));
            }
         }
      }
   }

   // Import timer cancellations
   json_t *timerCancellationsArray = json_object_get(json, "timerCancellations");
   if (json_is_array(timerCancellationsArray))
   {
      size_t index;
      json_t *timerKey;
      json_array_foreach(timerCancellationsArray, index, timerKey)
      {
         if (json_is_string(timerKey))
         {
            const char *keyStr = json_string_value(timerKey);
            if (keyStr != nullptr && *keyStr != 0)
            {
#ifdef UNICODE
               WCHAR *key = WideStringFromUTF8String(keyStr);
               m_timerCancellations.add(key);
               MemFree(key);
#else
               m_timerCancellations.add(keyStr);
#endif
            }
         }
      }
   }

   // Import basic properties
   m_comments = MemCopyString(json_object_get_string(json, "comments", _T("")));
   m_alarmSeverity = json_object_get_int32(json, "alarmSeverity");
   m_alarmTimeout = json_object_get_uint32(json, "alarmTimeout");
   m_alarmFlapCount = json_object_get_uint32(json, "alarmFlapCount");
   m_alarmFlapWindow = json_object_get_uint32(json, "alarmFlapWindow");
   checkAlarmSettings(context);

   // Import alarm timeout event - export records use the event name, while toJson() uses the numeric event code
   json_t *alarmTimeoutEventJson = json_object_get(json, "alarmTimeoutEvent");
   if (json_is_integer(alarmTimeoutEventJson))
   {
      m_alarmTimeoutEvent = static_cast<uint32_t>(json_integer_value(alarmTimeoutEventJson));
   }
   else
   {
      String alarmTimeoutEventName = json_object_get_string(json, "alarmTimeoutEvent", _T("SYS_ALARM_TIMEOUT"));
      m_alarmTimeoutEvent = EventCodeFromName(alarmTimeoutEventName, EVENT_ALARM_TIMEOUT);
   }

   m_alarmKey = MemCopyString(json_object_get_string(json, "alarmKey", _T("")));
   m_alarmMessage = MemCopyString(json_object_get_string(json, "alarmMessage", _T("")));
   m_alarmImpact = MemCopyString(json_object_get_string(json, "alarmImpact", _T("")));

   const char *rcaScript = json_object_get_string_utf8(json, "rootCauseAnalysisScript", "");
#ifdef UNICODE
   m_rcaScriptName = WideStringFromUTF8String(rcaScript);
#else
   m_rcaScriptName = MemCopyStringA(rcaScript);
#endif

   m_alarmCategoryScriptName = MemCopyString(json_object_get_string(json, "alarmCategoryScript", _T("")));

   // Configurations exported by older versions use "aiAgentInstructions"
   json_t *aiInstructions = json_object_get(json, "aiInstructions");
   m_aiInstructions = MemCopyString(json_object_get_string(json, json_is_string(aiInstructions) ? "aiInstructions" : "aiAgentInstructions", _T("")));

   String downtimeTag = json_object_get_string(json, "downtimeTag", _T(""));
   wcslcpy(m_downtimeTag, downtimeTag, MAX_DOWNTIME_TAG_LENGTH);

   // Import alarm categories
   json_t *categoriesArray = json_object_get(json, "alarmCategories");
   if (json_is_array(categoriesArray))
   {
      size_t index;
      json_t *categoryId;
      json_array_foreach(categoriesArray, index, categoryId)
      {
         if (json_is_integer(categoryId))
         {
            m_alarmCategoryList.add(static_cast<uint32_t>(json_integer_value(categoryId)));
         }
      }
   }

   // Import persistent storage actions
   json_t *pstorageSetActionsObj = json_object_get(json, "pstorageSetActions");
   if (json_is_object(pstorageSetActionsObj))
   {
      m_pstorageSetActions.addAllFromJson(pstorageSetActionsObj);
   }

   json_t *pstorageDeleteActionsArray = json_object_get(json, "pstorageDeleteActions");
   if (json_is_array(pstorageDeleteActionsArray))
   {
      size_t index;
      json_t *deleteKey;
      json_array_foreach(pstorageDeleteActionsArray, index, deleteKey)
      {
         if (json_is_string(deleteKey))
         {
            const char *keyStr = json_string_value(deleteKey);
            if (keyStr != nullptr && *keyStr != 0)
            {
#ifdef UNICODE
               WCHAR *key = WideStringFromUTF8String(keyStr);
               m_pstorageDeleteActions.add(key);
               MemFree(key);
#else
               m_pstorageDeleteActions.add(keyStr);
#endif
            }
         }
      }
   }

   // Import custom attribute actions
   json_t *customAttributeSetActionsObj = json_object_get(json, "customAttributeSetActions");
   if (json_is_object(customAttributeSetActionsObj))
   {
      m_customAttributeSetActions.addAllFromJson(customAttributeSetActionsObj);
   }

   json_t *customAttributeDeleteActionsArray = json_object_get(json, "customAttributeDeleteActions");
   if (json_is_array(customAttributeDeleteActionsArray))
   {
      size_t index;
      json_t *deleteKey;
      json_array_foreach(customAttributeDeleteActionsArray, index, deleteKey)
      {
         if (json_is_string(deleteKey))
         {
            const char *keyStr = json_string_value(deleteKey);
            if (keyStr != nullptr && *keyStr != 0)
            {
#ifdef UNICODE
               WCHAR *key = WideStringFromUTF8String(keyStr);
               m_customAttributeDeleteActions.add(key);
               MemFree(key);
#else
               m_customAttributeDeleteActions.add(keyStr);
#endif
            }
         }
      }
   }

   // Import and compile scripts
   String filterScriptSource = json_object_get_string(json, "filterScript", _T(""));
   m_filterScriptSource = MemCopyString(filterScriptSource);
   if ((m_filterScriptSource != nullptr) && (*m_filterScriptSource != 0))
   {
      m_filterScript = CompileServerScript(m_filterScriptSource, SCRIPT_CONTEXT_EVENT_PROC, nullptr, 0, _T("EPP::Filter::%s::%u"), m_chainName.cstr(), m_id + 1);
      if (m_filterScript == nullptr)
      {
         context->log(NXLOG_ERROR, _T("EPRule::EPRule()"), _T("Failed to compile evaluation script for event processing policy rule %s"), m_guid.toString().cstr());
      }
   }
   else
   {
      m_filterScript = nullptr;
   }

   String actionScriptSource = json_object_get_string(json, "actionScript", _T(""));
   m_actionScriptSource = MemCopyString(actionScriptSource);
   if ((m_actionScriptSource != nullptr) && (*m_actionScriptSource != 0))
   {
      m_actionScript = CompileServerScript(m_actionScriptSource, SCRIPT_CONTEXT_EVENT_PROC, nullptr, 0, _T("EPP::Action::%s::%u"), m_chainName.cstr(), m_id + 1);
      if (m_actionScript == nullptr)
      {
         context->log(NXLOG_ERROR, _T("EPRule::EPRule()"), _T("Failed to compile action script for event processing policy rule %s"), m_guid.toString().cstr());
      }
   }
   else
   {
      m_actionScript = nullptr;
   }

   // Incident creation settings
   m_incidentDelay = json_object_get_uint32(json, "incidentDelay");
   String incidentTitle = json_object_get_string(json, "incidentTitle", nullptr);
   m_incidentTitle = incidentTitle.isEmpty() ? nullptr : MemCopyString(incidentTitle);
   String incidentDescription = json_object_get_string(json, "incidentDescription", nullptr);
   m_incidentDescription = incidentDescription.isEmpty() ? nullptr : MemCopyString(incidentDescription);

   // AI incident analysis settings
   m_incidentAIAnalysisDepth = json_object_get_int32(json, "incidentAIAnalysisDepth", 0);
   String incidentAIPrompt = json_object_get_string(json, "incidentAIPrompt", nullptr);
   m_incidentAIPrompt = incidentAIPrompt.isEmpty() ? nullptr : MemCopyString(incidentAIPrompt);
}

/**
 * Construct event policy rule from database record
 * Assuming the following field order:
 * chain_id,rule_id,rule_guid,flags,comments,alarm_message,alarm_severity,alarm_key,script,
 * alarm_timeout,alarm_timeout_event,rca_script_name,alarm_impact,action_script,
 * downtime_tag,ai_instructions,incident_delay,incident_title,incident_description,
 * incident_ai_depth,incident_ai_prompt,modified_by_guid,modified_by_name,modification_time,
 * alarm_category_script,alarm_flap_count,alarm_flap_window
 */
EPRule::EPRule(DB_RESULT hResult, int row, const wchar_t *chainName) : m_chainCalls(0, 4, Ownership::True), m_timeFrames(0, 16, Ownership::True), m_actions(0, 16, Ownership::True)
{
   m_chainId = DBGetFieldULong(hResult, row, 0);
   m_chainName = chainName;
   m_id = DBGetFieldULong(hResult, row, 1);
   m_guid = DBGetFieldGUID(hResult, row, 2);
   m_version = 1;
   m_baseVersion = 0;
   m_modified = false;
   m_flags = DBGetFieldULong(hResult, row, 3);
   m_comments = DBGetField(hResult, row, 4, nullptr, 0);
   m_alarmMessage = DBGetField(hResult, row, 5, nullptr, 0);
   m_alarmSeverity = DBGetFieldLong(hResult, row, 6);
   m_alarmKey = DBGetField(hResult, row, 7, nullptr, 0);
   m_filterScriptSource = DBGetField(hResult, row, 8, nullptr, 0);
   if ((m_filterScriptSource != nullptr) && (*m_filterScriptSource != 0))
   {
      m_filterScript = CompileServerScript(m_filterScriptSource, SCRIPT_CONTEXT_EVENT_PROC, nullptr, 0, _T("EPP::Filter::%s::%u"), m_chainName.cstr(), m_id + 1);
      if (m_filterScript == nullptr)
      {
         nxlog_write(NXLOG_ERROR, _T("Failed to compile evaluation script for event processing policy rule #%u in chain \"%s\""), m_id + 1, m_chainName.cstr());
      }
   }
   else
   {
      m_filterScript = nullptr;
   }
	m_alarmTimeout = DBGetFieldULong(hResult, row, 9);
	m_alarmTimeoutEvent = DBGetFieldULong(hResult, row, 10);
	m_rcaScriptName = DBGetField(hResult, row, 11, nullptr, 0);
   m_alarmImpact = DBGetField(hResult, row, 12, nullptr, 0);
   m_actionScriptSource = DBGetField(hResult, row, 13, nullptr, 0);
   if ((m_actionScriptSource != nullptr) && (*m_actionScriptSource != 0))
   {
      m_actionScript = CompileServerScript(m_actionScriptSource, SCRIPT_CONTEXT_EVENT_PROC, nullptr, 0, _T("EPP::Action::%s::%u"), m_chainName.cstr(), m_id + 1);
      if (m_actionScript == nullptr)
      {
         nxlog_write(NXLOG_ERROR, _T("Failed to compile action script for event processing policy rule #%u in chain \"%s\""), m_id + 1, m_chainName.cstr());
      }
   }
   else
   {
      m_actionScript = nullptr;
   }
   DBGetField(hResult, row, 14, m_downtimeTag, MAX_DOWNTIME_TAG_LENGTH);
   m_aiInstructions = DBGetField(hResult, row, 15, nullptr, 0);
   m_incidentDelay = DBGetFieldUInt32(hResult, row, 16);
   m_incidentTitle = DBGetField(hResult, row, 17, nullptr, 0);
   m_incidentDescription = DBGetField(hResult, row, 18, nullptr, 0);
   m_incidentAIAnalysisDepth = DBGetFieldInt32(hResult, row, 19);
   m_incidentAIPrompt = DBGetField(hResult, row, 20, nullptr, 0);
   m_modifiedByGuid = DBGetFieldGUID(hResult, row, 21);
   m_modifiedByName = DBGetFieldAsString(hResult, row, 22);
   m_modificationTime = static_cast<time_t>(DBGetFieldULong(hResult, row, 23));
   m_alarmCategoryScriptName = DBGetField(hResult, row, 24, nullptr, 0);
   m_alarmFlapCount = DBGetFieldUInt32(hResult, row, 25);
   m_alarmFlapWindow = DBGetFieldUInt32(hResult, row, 26);
   checkAlarmSettings(nullptr);
}

/**
 * Construct event policy rule from NXCP message
 */
EPRule::EPRule(const NXCPMessage& msg, const wchar_t *chainName) : m_chainCalls(0, 4, Ownership::True), m_timeFrames(0, 16, Ownership::True), m_actions(0, 16, Ownership::True)
{
   m_flags = msg.getFieldAsUInt32(VID_FLAGS);
   m_id = 0;  // ID will be assigned by server based on final rule order after merge
   m_chainId = msg.getFieldAsUInt32(VID_CHAIN_ID);
   m_chainName = chainName;
   int chainCallCount = msg.getFieldAsInt32(VID_CHAIN_CALL_COUNT);
   for(int i = 0; i < chainCallCount; i++)
      m_chainCalls.add(new EPRuleChainCall(msg.getFieldAsUInt32(VID_CHAIN_CALL_LIST_BASE + i)));
   m_guid = msg.getFieldAsGUID(VID_GUID);
   m_version = msg.getFieldAsUInt32(VID_RULE_VERSION);
   m_baseVersion = msg.getFieldAsUInt32(VID_BASE_VERSION);
   m_modified = msg.getFieldAsBoolean(VID_RULE_MODIFIED);
   m_modificationTime = msg.getFieldAsTime(VID_MODIFICATION_TIME);
   m_comments = msg.getFieldAsString(VID_COMMENTS);

   if (msg.isFieldExist(VID_RULE_ACTIONS))
   {
      IntegerArray<uint32_t> actions;
      msg.getFieldAsInt32Array(VID_RULE_ACTIONS, &actions);
      for(int i = 0; i < actions.size(); i++)
      {
         m_actions.add(new ActionExecutionConfiguration(actions.get(i), nullptr, nullptr, nullptr, nullptr, true));
      }
   }
   else
   {
      int count = msg.getFieldAsInt32(VID_NUM_ACTIONS);
      uint32_t fieldId = VID_ACTION_LIST_BASE;
      for(int i = 0; i < count; i++)
      {
         uint32_t actionId = msg.getFieldAsUInt32(fieldId++);
         wchar_t *timerDelay = msg.getFieldAsString(fieldId++);
         wchar_t *timerKey = msg.getFieldAsString(fieldId++);
         wchar_t *blockingTimerKey = msg.getFieldAsString(fieldId++);
         wchar_t *snoozeTime = msg.getFieldAsString(fieldId++);
         bool active = msg.getFieldAsBoolean(fieldId++);
         fieldId += 4;
         m_actions.add(new ActionExecutionConfiguration(actionId, timerDelay, snoozeTime, timerKey, blockingTimerKey, active));
      }
   }

   if (msg.isFieldExist(VID_TIMER_LIST))
   {
      m_timerCancellations.addAllFromMessage(msg, VID_TIMER_LIST);
   }

   msg.getFieldAsInt32Array(VID_RULE_EVENTS, &m_events);
   msg.getFieldAsInt32Array(VID_RULE_SOURCES, &m_sources);
   msg.getFieldAsInt32Array(VID_RULE_SOURCE_EXCLUSIONS, &m_sourceExclusions);

   int count = msg.getFieldAsInt32(VID_NUM_TIME_FRAMES);
   uint32_t fieldId = VID_TIME_FRAME_LIST_BASE;
   for(int i = 0; i < count; i++)
   {
      m_timeFrames.add(new TimeFrame(msg.getFieldAsUInt32(fieldId), msg.getFieldAsUInt64(fieldId + 1)));
      fieldId += 2;
   }

   m_alarmKey = msg.getFieldAsString(VID_ALARM_KEY);
   m_alarmMessage = msg.getFieldAsString(VID_ALARM_MESSAGE);
   m_alarmImpact = msg.getFieldAsString(VID_IMPACT);
   m_alarmSeverity = msg.getFieldAsUInt16(VID_ALARM_SEVERITY);
	m_alarmTimeout = msg.getFieldAsUInt32(VID_ALARM_TIMEOUT);
	m_alarmTimeoutEvent = msg.getFieldAsUInt32(VID_ALARM_TIMEOUT_EVENT);
   m_alarmFlapCount = msg.getFieldAsUInt32(VID_ALARM_FLAP_COUNT);
   m_alarmFlapWindow = msg.getFieldAsUInt32(VID_ALARM_FLAP_WINDOW);
   checkAlarmSettings(nullptr);
	m_rcaScriptName = msg.getFieldAsString(VID_RCA_SCRIPT_NAME);
	m_alarmCategoryScriptName = msg.getFieldAsString(VID_ALARM_CATEGORY_SCRIPT);

   msg.getFieldAsInt32Array(VID_ALARM_CATEGORY_ID, &m_alarmCategoryList);

   msg.getFieldAsString(VID_DOWNTIME_TAG, m_downtimeTag, MAX_DOWNTIME_TAG_LENGTH);

   m_pstorageSetActions.addAllFromMessage(msg, VID_PSTORAGE_SET_LIST_BASE, VID_NUM_SET_PSTORAGE);
   m_pstorageDeleteActions.addAllFromMessage(msg, VID_PSTORAGE_DELETE_LIST_BASE, VID_NUM_DELETE_PSTORAGE);

   m_customAttributeSetActions.addAllFromMessage(msg, VID_CUSTOM_ATTR_SET_LIST_BASE, VID_CUSTOM_ATTR_SET_COUNT);
   m_customAttributeDeleteActions.addAllFromMessage(msg, VID_CUSTOM_ATTR_DEL_LIST_BASE, VID_CUSTOM_ATTR_DEL_COUNT);

   m_filterScriptSource = msg.getFieldAsString(VID_SCRIPT);
   if ((m_filterScriptSource != nullptr) && (*m_filterScriptSource != 0))
   {
      m_filterScript = CompileServerScript(m_filterScriptSource, SCRIPT_CONTEXT_EVENT_PROC, nullptr, 0, _T("EPP::Filter::%s::%u"), m_chainName.cstr(), m_id + 1);
      if (m_filterScript == nullptr)
      {
         nxlog_write(NXLOG_ERROR, _T("Failed to compile evaluation script for event processing policy rule #%u in chain \"%s\""), m_id + 1, m_chainName.cstr());
      }
   }
   else
   {
      m_filterScript = nullptr;
   }

   m_actionScriptSource = msg.getFieldAsString(VID_ACTION_SCRIPT);
   if ((m_actionScriptSource != nullptr) && (*m_actionScriptSource != 0))
   {
      m_actionScript = CompileServerScript(m_actionScriptSource, SCRIPT_CONTEXT_EVENT_PROC, nullptr, 0, _T("EPP::Action::%s::%u"), m_chainName.cstr(), m_id + 1);
      if (m_actionScript == nullptr)
      {
         nxlog_write(NXLOG_ERROR, _T("Failed to compile action script for event processing policy rule #%u in chain \"%s\""), m_id + 1, m_chainName.cstr());
      }
   }
   else
   {
      m_actionScript = nullptr;
   }

   m_aiInstructions = msg.getFieldAsString(VID_AI_INSTRUCTIONS);

   m_incidentDelay = msg.getFieldAsUInt32(VID_INCIDENT_DELAY);
   m_incidentTitle = msg.getFieldAsString(VID_INCIDENT_TITLE);
   m_incidentDescription = msg.getFieldAsString(VID_INCIDENT_DESCRIPTION);

   m_incidentAIAnalysisDepth = msg.getFieldAsInt32(VID_INCIDENT_AI_DEPTH);
   m_incidentAIPrompt = msg.getFieldAsString(VID_INCIDENT_AI_PROMPT);
}

/**
 * Validate alarm settings: alarm severity outside of valid range is replaced with "same as event", flap detection
 * threshold is limited to MAX_ALARM_FLAP_COUNT, and flap detection is disabled when settings are inconsistent
 * (threshold set without detection window).
 * Warning goes to import context when provided, otherwise to server log.
 */
void EPRule::checkAlarmSettings(ImportContext *context)
{
   if ((m_alarmSeverity < SEVERITY_NORMAL) || (m_alarmSeverity > SEVERITY_RESOLVE))
   {
      if (context != nullptr)
         context->log(NXLOG_WARNING, L"EPRule::EPRule()", L"Event processing rule %s has invalid alarm severity %d - changed to \"same as event\"", m_guid.toString().cstr(), m_alarmSeverity);
      else
         nxlog_write_tag(NXLOG_WARNING, DEBUG_TAG, L"Event processing rule %s has invalid alarm severity %d - changed to \"same as event\"", m_guid.toString().cstr(), m_alarmSeverity);
      m_alarmSeverity = SEVERITY_FROM_EVENT;
   }

   if (m_alarmFlapCount > MAX_ALARM_FLAP_COUNT)
   {
      if (context != nullptr)
         context->log(NXLOG_WARNING, L"EPRule::EPRule()", L"Event processing rule %s has alarm flap detection threshold %u above allowed maximum - changed to %u", m_guid.toString().cstr(), m_alarmFlapCount, MAX_ALARM_FLAP_COUNT);
      else
         nxlog_write_tag(NXLOG_WARNING, DEBUG_TAG, L"Event processing rule %s has alarm flap detection threshold %u above allowed maximum - changed to %u", m_guid.toString().cstr(), m_alarmFlapCount, MAX_ALARM_FLAP_COUNT);
      m_alarmFlapCount = MAX_ALARM_FLAP_COUNT;
   }

   if ((m_alarmFlapCount == 0) || (m_alarmFlapWindow > 0))
      return;

   if (context != nullptr)
      context->log(NXLOG_WARNING, L"EPRule::EPRule()", L"Event processing rule %s has alarm flap detection threshold %u without detection window - flap detection disabled", m_guid.toString().cstr(), m_alarmFlapCount);
   else
      nxlog_write_tag(NXLOG_WARNING, DEBUG_TAG, L"Event processing rule %s has alarm flap detection threshold %u without detection window - flap detection disabled", m_guid.toString().cstr(), m_alarmFlapCount);
   m_alarmFlapCount = 0;
}

/**
 * Event policy rule destructor
 */
EPRule::~EPRule()
{
   MemFree(m_alarmMessage);
   MemFree(m_alarmImpact);
   MemFree(m_alarmKey);
   MemFree(m_rcaScriptName);
   MemFree(m_alarmCategoryScriptName);
   MemFree(m_comments);
   MemFree(m_filterScriptSource);
   delete m_filterScript;
   MemFree(m_actionScriptSource);
   delete m_actionScript;
   MemFree(m_aiInstructions);
   MemFree(m_incidentTitle);
   MemFree(m_incidentDescription);
   MemFree(m_incidentAIPrompt);
}

/**
 * Set modification info for optimistic concurrency
 */
void EPRule::setModificationInfo(const uuid& userGuid, const TCHAR* userName, time_t timestamp)
{
   m_modifiedByGuid = userGuid;
   m_modifiedByName = userName;
   m_modificationTime = timestamp;
}

/**
 * Validate rule configuration
 */
void EPRule::validateConfig() const
{
   const uint32_t ruleId = getId() + 1;

   for(int i = 0; i < m_sourceExclusions.size(); i++)
   {
      const uint32_t objectId = m_sourceExclusions.get(i);
      if (FindObjectById(objectId) == nullptr)
      {
         ReportConfigurationError(L"EPP", L"invalid-object-id", L"Invalid object ID %u in EPP rule %u", objectId, ruleId);
      }
   }

   for(int i = 0; i < m_sources.size(); i++)
   {
      const uint32_t objectId = m_sources.get(i);
      if (FindObjectById(objectId) == nullptr)
      {
         ReportConfigurationError(L"EPP", L"invalid-object-id", L"Invalid object ID %u in EPP rule %u", objectId, ruleId);
      }
   }
}

/**
 * Mapping between rule error flags and JSON field names
 */
static FlagNameMapping s_ruleErrorMapping[] =
{
   { EPP_ERROR_MISSING_SOURCE_OBJECT, "missingSourceObject" },
   { EPP_ERROR_MISSING_EVENT, "missingEvent" },
   { EPP_ERROR_MISSING_ACTION, "missingAction" },
   { EPP_ERROR_MISSING_ALARM_CATEGORY, "missingAlarmCategory" },
   { EPP_ERROR_FILTER_SCRIPT, "filterScriptCompilationError" },
   { EPP_ERROR_ACTION_SCRIPT, "actionScriptCompilationError" },
   { 0, nullptr }
};

/**
 * Get errors in rule configuration as bit mask of EPP_ERROR_* flags. Detects references to deleted
 * objects, events, actions, and alarm categories, as well as scripts that failed to compile.
 * References are only reported and never removed automatically - dropping the last source object
 * from a rule's filter would silently turn it into a "match any object" rule.
 */
uint32_t EPRule::getErrors() const
{
   uint32_t errors = 0;

   for(int i = 0; i < m_sources.size(); i++)
   {
      if (FindObjectById(m_sources.get(i)) == nullptr)
      {
         errors |= EPP_ERROR_MISSING_SOURCE_OBJECT;
         break;
      }
   }

   if ((errors & EPP_ERROR_MISSING_SOURCE_OBJECT) == 0)
   {
      for(int i = 0; i < m_sourceExclusions.size(); i++)
      {
         if (FindObjectById(m_sourceExclusions.get(i)) == nullptr)
         {
            errors |= EPP_ERROR_MISSING_SOURCE_OBJECT;
            break;
         }
      }
   }

   for(int i = 0; i < m_events.size(); i++)
   {
      if (FindEventTemplateByCode(m_events.get(i)) == nullptr)
      {
         errors |= EPP_ERROR_MISSING_EVENT;
         break;
      }
   }

   for(int i = 0; i < m_actions.size(); i++)
   {
      if (!IsValidActionId(m_actions.get(i)->actionId))
      {
         errors |= EPP_ERROR_MISSING_ACTION;
         break;
      }
   }

   for(int i = 0; i < m_alarmCategoryList.size(); i++)
   {
      if (!IsValidAlarmCategoryId(m_alarmCategoryList.get(i)))
      {
         errors |= EPP_ERROR_MISSING_ALARM_CATEGORY;
         break;
      }
   }

   if ((m_filterScriptSource != nullptr) && (*m_filterScriptSource != 0) && (m_filterScript == nullptr))
      errors |= EPP_ERROR_FILTER_SCRIPT;

   if ((m_actionScriptSource != nullptr) && (*m_actionScriptSource != 0) && (m_actionScript == nullptr))
      errors |= EPP_ERROR_ACTION_SCRIPT;

   return errors;
}

/**
 * Get script dependencies from this rule
 */
void EPRule::getScriptDependencies(StringSet *dependencies) const
{
   AddScriptDependencies(dependencies, m_filterScript);
   AddScriptDependencies(dependencies, m_actionScript);

   if ((m_rcaScriptName != nullptr) && (m_rcaScriptName[0] != 0))
      AddScriptDependencies(dependencies, m_rcaScriptName);

   if ((m_alarmCategoryScriptName != nullptr) && (m_alarmCategoryScriptName[0] != 0))
      AddScriptDependencies(dependencies, m_alarmCategoryScriptName);

   if (m_alarmMessage != nullptr)
      FindScriptMacrosInText(m_alarmMessage, dependencies);
   if (m_alarmKey != nullptr)
      FindScriptMacrosInText(m_alarmKey, dependencies);
   if (m_alarmImpact != nullptr)
      FindScriptMacrosInText(m_alarmImpact, dependencies);
   FindScriptMacrosInText(m_downtimeTag, dependencies);

   m_pstorageSetActions.forEach(
      [dependencies](const wchar_t *key, const void *value) -> EnumerationCallbackResult
      {
         FindScriptMacrosInText(key, dependencies);
         FindScriptMacrosInText(static_cast<const wchar_t*>(value), dependencies);
         return _CONTINUE;
      });
   for (int i = 0; i < m_pstorageDeleteActions.size(); i++)
      FindScriptMacrosInText(m_pstorageDeleteActions.get(i), dependencies);

   m_customAttributeSetActions.forEach(
      [dependencies](const wchar_t *key, const void *value) -> EnumerationCallbackResult
      {
         FindScriptMacrosInText(key, dependencies);
         FindScriptMacrosInText(static_cast<const wchar_t*>(value), dependencies);
         return _CONTINUE;
      });
   for (int i = 0; i < m_customAttributeDeleteActions.size(); i++)
      FindScriptMacrosInText(m_customAttributeDeleteActions.get(i), dependencies);

   for (int i = 0; i < m_actions.size(); i++)
   {
      ActionExecutionConfiguration *a = m_actions.get(i);
      if (a->timerKey != nullptr)
         FindScriptMacrosInText(a->timerKey, dependencies);
      if (a->blockingTimerKey != nullptr)
         FindScriptMacrosInText(a->blockingTimerKey, dependencies);
   }

   for (int i = 0; i < m_timerCancellations.size(); i++)
      FindScriptMacrosInText(m_timerCancellations.get(i), dependencies);
}

/**
 * Check if source object's id match to the rule
 */
bool EPRule::matchSource(const shared_ptr<NetObj>& object) const
{
   if (m_sources.isEmpty() && m_sourceExclusions.isEmpty())
      return (m_flags & RF_NEGATED_SOURCE) ? false : true;

   if (object == nullptr)
      return (m_flags & RF_NEGATED_SOURCE) ? true : false;

   uint32_t objectId = object->getId();
   bool exception = false;
   for(int i = 0; i < m_sourceExclusions.size(); i++)
   {
      uint32_t id = m_sourceExclusions.get(i);
      if (id == objectId)
      {
         exception = true;
         break;
      }

      if (object->isParent(id))
      {
         exception = true;
         break;
      }
   }
   if (exception)
   {
      return (m_flags & RF_NEGATED_SOURCE) ? true : false;
   }

   bool match = m_sources.isEmpty();
   for(int i = 0; i < m_sources.size(); i++)
   {
      uint32_t id = m_sources.get(i);
      if (id == objectId)
      {
         match = true;
         break;
      }

      if (object->isParent(id))
      {
         match = true;
         break;
      }
   }
   return (m_flags & RF_NEGATED_SOURCE) ? !match : match;
}

/**
 * Check if event's id match to the rule
 */
bool EPRule::matchEvent(uint32_t eventCode) const
{
   if (m_events.isEmpty())
      return (m_flags & RF_NEGATED_EVENTS) ? false : true;

   bool match = false;
   for(int i = 0; i < m_events.size(); i++)
   {
      if (m_events.get(i) == eventCode)
      {
         match = true;
         break;
      }
   }
   return (m_flags & RF_NEGATED_EVENTS) ? !match : match;
}

/**
 * Check if event's severity match to the rule
 */
bool EPRule::matchSeverity(uint32_t severity) const
{
   static uint32_t severityFlag[] = { RF_SEVERITY_INFO, RF_SEVERITY_WARNING, RF_SEVERITY_MINOR, RF_SEVERITY_MAJOR, RF_SEVERITY_CRITICAL };
	return (severityFlag[severity] & m_flags) != 0;
}

/**
 * Check if execution time matches the frames
 */
bool EPRule::matchTime(struct tm *localTime) const
{
   if (m_timeFrames.isEmpty())
      return (m_flags & RF_NEGATED_TIME_FRAMES) ? false : true;

   bool match = false;
   uint32_t currentTime = localTime->tm_hour * 100 + localTime->tm_min; // BCD format
   for(TimeFrame *frame : m_timeFrames)
   {
      if (frame->match(localTime, currentTime))
      {
         match = true;
         break;
      }
   }
   return (m_flags & RF_NEGATED_TIME_FRAMES) ? !match : match;
}

/**
 * Check if event match to the script
 */
bool EPRule::executeActionScript(Event *event, StringBuffer *errorText) const
{
   if (m_actionScript == nullptr)
      return true;

   shared_ptr<NetObj> object = FindObjectById(event->getSourceId());
   shared_ptr<DCObjectInfo> dciInfo;
   if ((event->getDciId() != 0) && (object != nullptr) && object->isDataCollectionTarget())
   {
      shared_ptr<DCObject> dci = static_cast<DataCollectionTarget&>(*object).getDCObjectById(event->getDciId(), 0);
      if (dci != nullptr)
         dciInfo = dci->createDescriptor();
      else
         nxlog_debug_tag(DEBUG_TAG, 6, _T("Event references DCI [%u] but it cannot be found in event source object"), event->getDciId());
   }

   ScriptVMHandle vm = CreateServerScriptVM(m_actionScript, object, dciInfo);
   if (!vm.isValid())
   {
      if (vm.failureReason() != ScriptVMFailureReason::SCRIPT_IS_EMPTY)
      {
         ReportScriptError(SCRIPT_CONTEXT_EVENT_PROC, object.get(), 0, _T("Script load failed"), _T("EPP::%s::%u"), m_chainName.cstr(), m_id + 1);
         nxlog_write_tag(NXLOG_ERROR, DEBUG_TAG, _T("Cannot create NXSL VM for action script for event processing policy rule #%u in chain \"%s\""), m_id + 1, m_chainName.cstr());
         if (errorText != nullptr)
            errorText->append(L"Script load failed");
         return false;
      }
      return true;
   }

   vm->setGlobalVariable("$event", vm->createValue(vm->createObject(&g_nxslEventClass, event, true)));

   // Pass event's parameters as arguments and
   // other information as variables
   ObjectRefArray<NXSL_Value> args(event->getParametersCount());
   for(int i = 0; i < event->getParametersCount(); i++)
      args.add(vm->createValue(event->getParameter(i)));

   // Run script
   bool success = true;
   NXSL_VariableSystem *globals = nullptr;
   if (!vm->run(args, &globals))
   {
      ReportScriptError(SCRIPT_CONTEXT_EVENT_PROC, object.get(), 0, vm->getErrorText(), _T("EPP::%s::%u"), m_chainName.cstr(), m_id + 1);
      nxlog_write_tag(NXLOG_ERROR, DEBUG_TAG, _T("Failed to execute action script for event processing policy rule #%u in chain \"%s\" (%s)"), m_id + 1, m_chainName.cstr(), vm->getErrorText());
      if (errorText != nullptr)
         errorText->append(vm->getErrorText());
      success = false;
   }
   delete globals;
   vm.destroy();
   return success;
}

/**
 * Check if event match to the script. Script that cannot be compiled, loaded or run does not match;
 * runtime errors can be handled within the script with try / catch.
 */
bool EPRule::matchScript(Event *event) const
{
   if (m_filterScript == nullptr)
      return (m_filterScriptSource == nullptr) || (*m_filterScriptSource == 0);

   shared_ptr<NetObj> object = FindObjectById(event->getSourceId());
   shared_ptr<DCObjectInfo> dciInfo;
   if ((event->getDciId() != 0) && (object != nullptr) && object->isDataCollectionTarget())
   {
      shared_ptr<DCObject> dci = static_cast<DataCollectionTarget&>(*object).getDCObjectById(event->getDciId(), 0);
      if (dci != nullptr)
         dciInfo = dci->createDescriptor();
      else
         nxlog_debug_tag(DEBUG_TAG, 6, _T("Event references DCI [%u] but it cannot be found in event source object"), event->getDciId());
   }
   ScriptVMHandle vm = CreateServerScriptVM(m_filterScript, FindObjectById(event->getSourceId()), dciInfo);
   if (!vm.isValid())
   {
      if (vm.failureReason() == ScriptVMFailureReason::SCRIPT_IS_EMPTY)
         return true;
      ReportScriptError(SCRIPT_CONTEXT_EVENT_PROC, FindObjectById(event->getSourceId()).get(), 0, _T("Script load failed"), _T("EPP::%s::%u"), m_chainName.cstr(), m_id + 1);
      nxlog_write_tag(NXLOG_ERROR, DEBUG_TAG, _T("Cannot create NXSL VM for evaluation script for event processing policy rule #%u in chain \"%s\""), m_id + 1, m_chainName.cstr());
      return false;
   }
   SetRestrictedSecurityContext(vm);

   vm->setGlobalVariable("$event", vm->createValue(vm->createObject(&g_nxslEventClass, event, true)));
   vm->setGlobalVariable("CUSTOM_MESSAGE", vm->createValue());
   vm->setGlobalVariable("EVENT_CODE", vm->createValue(event->getCode()));
   vm->setGlobalVariable("SEVERITY", vm->createValue(event->getSeverity()));
   vm->setGlobalVariable("SEVERITY_TEXT", vm->createValue(GetStatusAsText(event->getSeverity(), true)));
   vm->setGlobalVariable("OBJECT_ID", vm->createValue(event->getSourceId()));
   vm->setGlobalVariable("EVENT_TEXT", vm->createValue(event->getMessage()));

   // Pass event's parameters as arguments and
   // other information as variables
   ObjectRefArray<NXSL_Value> args(event->getParametersCount());
   for(int i = 0; i < event->getParametersCount(); i++)
      args.add(vm->createValue(event->getParameter(i)));

   // Run script
   bool result = false;
   NXSL_VariableSystem *globals = nullptr;
   if (vm->run(args, &globals))
   {
      NXSL_Value *value = vm->getResult();
      result = value->getValueAsBoolean();
      if (result)
      {
         NXSL_Variable *var = globals->find("CUSTOM_MESSAGE");
         if ((var != nullptr) && var->getValue()->isString())
         {
            // Update custom message in event
            event->setCustomMessage(CHECK_NULL_EX(var->getValue()->getValueAsCString()));
         }
      }
   }
   else
   {
      ReportScriptError(SCRIPT_CONTEXT_EVENT_PROC, FindObjectById(event->getSourceId()).get(), 0, vm->getErrorText(), _T("EPP::%s::%u"), m_chainName.cstr(), m_id + 1);
      nxlog_write_tag(NXLOG_ERROR, DEBUG_TAG, _T("Failed to execute filter script for event processing policy rule #%u in chain \"%s\" (%s)"), m_id + 1, m_chainName.cstr(), vm->getErrorText());
   }
   delete globals;
   vm.destroy();

   return result;
}

/**
 * Callback for execution set action on persistent storage
 */
static EnumerationCallbackResult ExecutePstorageSetAction(const TCHAR *key, const void *value, void *data)
{
   Event *pEvent = (Event *)data;
   String psValue = pEvent->expandText(key);
   String psKey = pEvent->expandText((TCHAR *)value);
   SetPersistentStorageValue(psValue, psKey);
   return _CONTINUE;
}

/**
 * Check if event match to rule and perform required actions if yes.
 * Method will return TRUE if event processing should stop - either this rule matched with
 * RF_STOP_PROCESSING flag set, or a rule inside a called chain did.
 */
bool EPRule::processEvent(Event *event, EventProcessingContext *context) const
{
   if (m_flags & RF_DISABLED)
      return false;

   if ((event->getRootId() != 0) && !(m_flags & RF_ACCEPT_CORRELATED))
      return false;

   // Check if rule has no filters at all
   if (isFilterEmpty())
   {
      nxlog_debug_tag(DEBUG_TAG, 6, _T("EPP rule %u in chain \"%s\" ignored because filter is empty"), m_id + 1, m_chainName.cstr());
      return false;
   }

   if (!matchSeverity(event->getSeverity()) || !matchEvent(event->getCode()))
      return false;

   shared_ptr<NetObj> object = FindObjectById(event->getSourceId());
   if (!matchSource(object))
      return false;

   time_t now = time(nullptr);
   struct tm currLocal;
#if HAVE_LOCALTIME_R
   localtime_r(&now, &currLocal);
#else
   memcpy(&currLocal, localtime(&now), sizeof(struct tm));
#endif
   if (!matchTime(&currLocal) || !matchScript(event))
      return false;

   nxlog_debug_tag(DEBUG_TAG, 6, _T("Event ") UINT64_FMT _T(" match EPP rule %u in chain \"%s\""), event->getId(), m_id + 1, m_chainName.cstr());

   EventRuleExecution *rec = event->recordRuleExecution(this);   // nullptr if metadata recording is disabled

   // Generate alarm if requested
   uint32_t alarmId = 0;
   if (m_flags & RF_GENERATE_ALARM)
   {
      alarmId = generateAlarm(event, rec);
      if ((rec != nullptr) && (alarmId != 0))
         rec->recordAlarm(alarmId);
   }

   // Execute actions
   if (!m_actions.isEmpty())
   {
      Alarm *alarm = FindAlarmById(alarmId);
      for(int i = 0; i < m_actions.size(); i++)
      {
         const ActionExecutionConfiguration *a = m_actions.get(i);
         if (!a->isActive())
         {
            nxlog_debug_tag(DEBUG_TAG, 6, _T("Action %u will not be executed, because id disabled"), a->actionId);
            continue;
         }
         bool execute = true;
         if (a->blockingTimerKey != nullptr && a->blockingTimerKey[0] != 0)
         {
            String key = event->expandText(a->blockingTimerKey, alarm);
            if (CountScheduledTasksByKey(key) > 0)
            {
               execute = false;
               nxlog_debug_tag(DEBUG_TAG, 6, _T("Action %u execution blocked by timer \"%s\" key"), a->actionId, (const TCHAR *)key);
            }
         }

         if (execute)
         {
            uint64_t timerDelay = ParseDuration(event->expandText(a->timerDelay, alarm).cstr(), 0);
            if (timerDelay == 0)
            {
               ExecuteAction(a->actionId, *event, alarm, m_guid, m_comments);
               if (rec != nullptr)
                  rec->recordAction(a->actionId, false);
            }
            else
            {
               wchar_t parameters[128], comments[256];
               _sntprintf(parameters, 128, L"action=%u;event=" UINT64_FMT L";alarm=%u;rule=%s", a->actionId, event->getId(),
                     (alarm != nullptr) ? alarm->getAlarmId() : 0, m_guid.toString().cstr());
               _sntprintf(comments, 256, L"Delayed action execution for event %s", event->getName());
               String key = ((a->timerKey != nullptr) && (*a->timerKey != 0)) ? event->expandText(a->timerKey, alarm) : String();
               AddOneTimeScheduledTask(L"Execute.Action", time(nullptr) + timerDelay, parameters,
                        new ActionExecutionTransientData(event, alarm, m_guid, m_comments), 0, event->getSourceId(), SYSTEM_ACCESS_FULL,
                        comments, key.isEmpty() ? nullptr : key.cstr(), true);
               if (rec != nullptr)
                  rec->recordAction(a->actionId, true);
            }

            uint64_t snoozeTime = ParseDuration(event->expandText(a->snoozeTime, alarm).cstr(), 0);
            if ((snoozeTime != 0) && (a->blockingTimerKey != nullptr) && (a->blockingTimerKey[0] != 0))
            {
               wchar_t parameters[128], comments[256];
               _sntprintf(parameters, 128, L"action=%u;event=" UINT64_FMT L";alarm=%u;rule=%s", a->actionId, event->getId(),
                     (alarm != nullptr) ? alarm->getAlarmId() : 0, m_guid.toString().cstr());
               _sntprintf(comments, 256, L"Snooze action execution for event %s", event->getName());
               String key = ((a->blockingTimerKey != nullptr) && (*a->blockingTimerKey != 0)) ? event->expandText(a->blockingTimerKey, alarm) : String();
               AddOneTimeScheduledTask(L"Dummy", time(nullptr) + snoozeTime, parameters,
                        nullptr, 0, event->getSourceId(), SYSTEM_ACCESS_FULL, comments, key.isEmpty() ? nullptr : key.cstr(), true);
            }
         }
      }
      delete alarm;
   }

   // Cancel action timers
   if (!m_timerCancellations.isEmpty())
   {
      Alarm *alarm = FindAlarmById(alarmId);
      for(int i = 0; i < m_timerCancellations.size(); i++)
      {
         String key = event->expandText(m_timerCancellations.get(i), alarm);
         if (!key.isEmpty())
         {
            if (DeleteScheduledTasksByKey(key) > 0)
            {
               nxlog_debug_tag(DEBUG_TAG, 6, _T("Delayed action execution with key \"%s\" cancelled"), key.cstr());
               if (rec != nullptr)
                  rec->recordEffect("timer-cancel", std::move(key));
            }
         }
      }
      delete alarm;
   }

   if (m_actionScript != nullptr)
   {
      StringBuffer errorText;
      bool success = executeActionScript(event, &errorText);
      if (rec != nullptr)
         rec->recordActionScript(!success, success ? nullptr : errorText.cstr());
   }

   // Update persistent storage if needed
   if (m_pstorageSetActions.size() > 0)
   {
      m_pstorageSetActions.forEach(ExecutePstorageSetAction, event);
      if (rec != nullptr)
      {
         for(KeyValuePair<const TCHAR> *entry : m_pstorageSetActions)
         {
            rec->recordEffect("pstorage-set", event->expandText(entry->key));
         }
      }
   }
   for(int i = 0; i < m_pstorageDeleteActions.size(); i++)
   {
      String key = event->expandText(m_pstorageDeleteActions.get(i));
      if (!key.isEmpty())
      {
         DeletePersistentStorageValue(key);
         if (rec != nullptr)
            rec->recordEffect("pstorage-delete", std::move(key));
      }
   }

   if (object != nullptr)
   {
      for(KeyValuePair<const TCHAR> *attribute : m_customAttributeSetActions)
      {
         String name = event->expandText(attribute->key);
         if (!name.isEmpty() && !IsInternalCustomAttribute(name))
         {
            String value = event->expandText(attribute->value);
            object->setCustomAttribute(name, value, StateChange::IGNORE);
            if (rec != nullptr)
               rec->recordEffect("custom-attribute-set", std::move(name));
         }
      }
      for(int i = 0; i < m_customAttributeDeleteActions.size(); i++)
      {
         String name = event->expandText(m_customAttributeDeleteActions.get(i));
         if (!name.isEmpty() && !IsInternalCustomAttribute(name))
         {
            object->deleteCustomAttribute(name);
            if (rec != nullptr)
               rec->recordEffect("custom-attribute-delete", std::move(name));
         }
      }
   }

   // Update downtime
   if (m_flags & RF_START_DOWNTIME)
   {
      String tag(m_downtimeTag[0] != 0 ? m_downtimeTag : _T("default"));
      nxlog_debug_tag(DEBUG_TAG, 5, _T("Requesting downtime \"%s\" start for object %s [%u]"), tag.cstr(), (object != nullptr) ? object->getName() : _T("(null)"), event->getSourceId());
      ThreadPoolExecuteSerialized(g_mainThreadPool, _T("DOWNTIME"), StartDowntime, event->getSourceId(), tag);
      if (rec != nullptr)
         rec->recordEffect("downtime-start", std::move(tag));
   }
   else if (m_flags & RF_END_DOWNTIME)
   {
      String tag(m_downtimeTag[0] != 0 ? m_downtimeTag : _T("default"));
      nxlog_debug_tag(DEBUG_TAG, 5, _T("Requesting downtime \"%s\" end for object %s [%u]"), tag.cstr(), (object != nullptr) ? object->getName() : _T("(null)"), event->getSourceId());
      ThreadPoolExecuteSerialized(g_mainThreadPool, _T("DOWNTIME"), EndDowntime, event->getSourceId(), tag);
      if (rec != nullptr)
         rec->recordEffect("downtime-end", std::move(tag));
   }

   if ((m_aiInstructions != nullptr) && (m_aiInstructions[0] != 0))
   {
      ProcessEventWithAIAssistant(event, object, m_aiInstructions);
      if (rec != nullptr)
         rec->recordEffect("ai-analysis", nullptr);
   }

   // Override event logging flag if requested
   if (m_flags & RF_SET_LOG_FLAG)
   {
      nxlog_debug_tag(DEBUG_TAG, 5, L"Force set of EF_LOG flag for event " UINT64_FMT, event->getId());
      event->setLogWriteFlag(true);
      if (rec != nullptr)
         rec->recordEffect("log-flag", L"set");
   }
   else if (m_flags & RF_CLEAR_LOG_FLAG)
   {
      nxlog_debug_tag(DEBUG_TAG, 5, L"Force clear of EF_LOG flag for event " UINT64_FMT, event->getId());
      event->setLogWriteFlag(false);
      if (rec != nullptr)
         rec->recordEffect("log-flag", L"clear");
   }

   // Enter called chains in sequence order; stop inside a sub-chain halts the entire event's processing
   for(int i = 0; i < m_chainCalls.size(); i++)
   {
      EPRuleChainCall *call = m_chainCalls.get(i);
      EventPolicyChain *chain = context->policy->getChain(call->targetChainId);
      if (chain == nullptr)
      {
         nxlog_debug_tag(DEBUG_TAG, 4, L"EPP: call to unknown chain [%u] from rule %u in chain \"%s\" ignored",
               call->targetChainId, m_id + 1, context->chainName);
         continue;
      }
      if (context->isChainActive(call->targetChainId))
      {
         nxlog_debug_tag(DEBUG_TAG, 4, L"EPP: loop detected while processing event " UINT64_FMT L" - chain \"%s\" called from rule %u in chain \"%s\" is already active, call skipped",
               event->getId(), chain->getName(), m_id + 1, context->chainName);
         if (rec != nullptr)
            rec->recordEffect("chain-call-loop", chain->getName());
         reportChainLoop(call, context->chainName, chain->getName());
         continue;
      }
      if (rec != nullptr)
         rec->recordEffect("chain-call", chain->getName());
      if (context->policy->enterChain(chain, event, context))
         return true;
   }

   return (m_flags & RF_STOP_PROCESSING) ? true : false;
}

/**
 * Remove call to given chain. Returns true if the rule had such call.
 */
bool EPRule::removeChainCall(uint32_t chainId)
{
   bool removed = false;
   for(int i = m_chainCalls.size() - 1; i >= 0; i--)
   {
      if (m_chainCalls.get(i)->targetChainId == chainId)
      {
         m_chainCalls.remove(i);
         removed = true;
      }
   }
   return removed;
}

/**
 * Check if rule calls given chain
 */
bool EPRule::isChainCalled(uint32_t chainId) const
{
   for(int i = 0; i < m_chainCalls.size(); i++)
      if (m_chainCalls.get(i)->targetChainId == chainId)
         return true;
   return false;
}

/**
 * Post SYS_EPP_CHAIN_LOOP for given chain call unless it was already reported within the report interval.
 * The report time is kept in memory only, so a loop that survives a server restart is reported again.
 */
void EPRule::reportChainLoop(EPRuleChainCall *call, const wchar_t *callingChainName, const wchar_t *targetChainName) const
{
   int64_t now = static_cast<int64_t>(time(nullptr));
   int64_t last = call->lastLoopReport.load();
   if ((now - last < EPP_CHAIN_LOOP_REPORT_INTERVAL) || !call->lastLoopReport.compare_exchange_strong(last, now))
      return;

   EventBuilder(EVENT_EPP_CHAIN_LOOP, GetServerEventSourceId())
      .param(L"callingChainName", callingChainName)
      .param(L"targetChainName", targetChainName)
      .param(L"ruleNumber", m_id + 1)
      .param(L"ruleGuid", m_guid)
      .post();
}

/**
 * Create incident from alarm (immediate or delayed)
 */
void EPRule::createIncidentFromAlarm(Event *event, uint32_t alarmId, EventRuleExecution *rec) const
{
   if (m_incidentDelay == 0)
   {
      // Immediate incident creation
      String title = (m_incidentTitle != nullptr && m_incidentTitle[0] != 0)
         ? event->expandText(m_incidentTitle)
         : String(event->getLastAlarmMessage());

      String description = (m_incidentDescription != nullptr)
         ? event->expandText(m_incidentDescription)
         : String();

      uint32_t incidentId = 0;
      uint32_t rcc = CreateIncident(event->getSourceId(), title.cstr(),
         description.isEmpty() ? nullptr : description.cstr(), alarmId, 0, &incidentId);

      if ((rcc == RCC_SUCCESS) && (incidentId != 0))
      {
         if (rec != nullptr)
            rec->recordIncident(incidentId);

         // Trigger AI analysis if enabled and incident was created successfully
         if (m_flags & RF_AI_ANALYZE_INCIDENT)
            SpawnIncidentAIAnalysis(incidentId, m_incidentAIAnalysisDepth, (m_flags & RF_AI_AUTO_ASSIGN) != 0, m_incidentAIPrompt);
      }
   }
   else
   {
      // Schedule delayed incident creation using scheduler. Task parameters are passed as JSON document
      // that has to fit into scheduled_tasks.params, so texts are trimmed until serialized form fits.
      const size_t maxDataLength = 2047;

      StringBuffer title;
      if (m_incidentTitle != nullptr && m_incidentTitle[0] != 0)
         title.append(event->expandText(m_incidentTitle));

      StringBuffer description;
      if (m_incidentDescription != nullptr)
         description.append(event->expandText(m_incidentDescription));

      StringBuffer aiPrompt;
      if (m_flags & RF_AI_ANALYZE_INCIDENT)
         aiPrompt.append(m_incidentAIPrompt);

      StringBuffer persistentData;
      while(true)
      {
         json_t *json = json_object();
         json_object_set_new(json, "alarm", json_integer(alarmId));
         json_object_set_new(json, "object", json_integer(event->getSourceId()));
         if (!title.isEmpty())
            json_object_set_new(json, "title", json_string_t(title));
         if (!description.isEmpty())
            json_object_set_new(json, "description", json_string_t(description));
         if (m_flags & RF_AI_ANALYZE_INCIDENT)
         {
            json_object_set_new(json, "aiAnalyze", json_true());
            json_object_set_new(json, "aiDepth", json_integer(m_incidentAIAnalysisDepth));
            json_object_set_new(json, "aiAssign", json_boolean((m_flags & RF_AI_AUTO_ASSIGN) != 0));
            if (!aiPrompt.isEmpty())
               json_object_set_new(json, "aiPrompt", json_string_t(aiPrompt));
         }

         char *text = json_dumps(json, JSON_COMPACT);
         json_decref(json);
         persistentData.clear();
         persistentData.appendUtf8String(text);
         MemFree(text);

         if (persistentData.length() <= maxDataLength)
            break;

         // Trim longer of description and AI prompt first, title only when both are exhausted
         StringBuffer& longest = (description.length() >= aiPrompt.length()) ? description : aiPrompt;
         (longest.isEmpty() ? title : longest).shrink(persistentData.length() - maxDataLength);
      }

      wchar_t comments[256];
      nx_swprintf(comments, 256, L"Delayed incident creation for alarm %u", alarmId);

      AddOneTimeScheduledTask(INCIDENT_CREATE_TASK_ID,
         time(nullptr) + m_incidentDelay,
         persistentData.cstr(),
         nullptr,  // No transient data needed
         0,        // userId
         event->getSourceId(),
         SYSTEM_ACCESS_FULL,
         comments,
         nullptr,  // No key needed
         true);    // System task

      if (rec != nullptr)
         rec->recordEffect("incident-scheduled", nullptr);   // delayed incident creation; id not yet known
   }
}

/**
 * Add alarm category returned by alarm category script to category list. Categories are referenced
 * by name and must be already defined on the server - unknown names are ignored.
 */
static void AddAlarmCategoryByName(NXSL_Value *value, IntegerArray<uint32_t> *categories, uint32_t ruleNumber)
{
   if (!value->isString())
   {
      nxlog_debug_tag(DEBUG_TAG, 4, L"Alarm category script in event processing policy rule #%u returned value that is not a category name", ruleNumber);
      return;
   }

   const wchar_t *name = value->getValueAsCString();
   if (*name == 0)
      return;

   uint32_t id = FindAlarmCategoryIdByName(name);
   if (id == 0)
   {
      nxlog_debug_tag(DEBUG_TAG, 4, L"Alarm category \"%s\" returned by alarm category script in event processing policy rule #%u does not exist", name, ruleNumber);
      return;
   }

   if (!categories->contains(id))
      categories->add(id);
}

/**
 * Resolve alarm categories for generated alarm by executing alarm category script configured for this rule.
 * Script is expected to return category name or array of category names. Returns true if script was
 * executed successfully and category list was populated from its result.
 */
bool EPRule::resolveAlarmCategories(Event *event, IntegerArray<uint32_t> *categories) const
{
   shared_ptr<NetObj> object = FindObjectById(event->getSourceId());
   ScriptVMHandle vm = CreateServerScriptVM(m_alarmCategoryScriptName, object);
   if (!vm.isValid())
   {
      ReportScriptError(SCRIPT_CONTEXT_EVENT_PROC, object.get(), 0, vm.failureReasonText(), m_alarmCategoryScriptName);
      nxlog_write_tag(NXLOG_ERROR, DEBUG_TAG, L"Cannot create NXSL VM for alarm category script \"%s\" in event processing policy rule #%u in chain \"%s\" (%s)",
               m_alarmCategoryScriptName, m_id + 1, m_chainName.cstr(), vm.failureReasonText());
      return false;
   }

   SetRestrictedSecurityContext(vm);
   vm->setGlobalVariable("$event", vm->createValue(vm->createObject(&g_nxslEventClass, event, true)));

   if (!vm->run())
   {
      ReportScriptError(SCRIPT_CONTEXT_EVENT_PROC, object.get(), 0, vm->getErrorText(), m_alarmCategoryScriptName);
      nxlog_write_tag(NXLOG_ERROR, DEBUG_TAG, L"Failed to execute alarm category script for event processing policy rule #%u in chain \"%s\" (%s)", m_id + 1, m_chainName.cstr(), vm->getErrorText());
      vm.destroy();
      return false;
   }

   NXSL_Value *result = vm->getResult();
   if (result->isArray())
   {
      NXSL_Array *a = result->getValueAsArray();
      for(int i = 0; i < a->size(); i++)
         AddAlarmCategoryByName(a->getByPosition(i), categories, m_id + 1);
   }
   else if (!result->isNull())
   {
      AddAlarmCategoryByName(result, categories, m_id + 1);
   }
   vm.destroy();

   nxlog_debug_tag(DEBUG_TAG, 6, L"Alarm category script in event processing policy rule #%u in chain \"%s\" selected %d categories", m_id + 1, m_chainName.cstr(), categories->size());
   return true;
}

/**
 * Generate alarm from event
 */
uint32_t EPRule::generateAlarm(Event *event, EventRuleExecution *rec) const
{
   uint32_t alarmId = 0;
   String key = event->expandText(m_alarmKey);

   // Terminate alarms with key == our ack_key
   if ((m_alarmSeverity == SEVERITY_RESOLVE) || (m_alarmSeverity == SEVERITY_TERMINATE))
   {
      if (!key.isEmpty())
      {
         ResolveAlarmByKey(key, (m_flags & RF_TERMINATE_BY_REGEXP) ? true : false, m_alarmSeverity == SEVERITY_TERMINATE, event);
         if (rec != nullptr)
            rec->recordEffect((m_alarmSeverity == SEVERITY_TERMINATE) ? "alarm-terminate" : "alarm-resolve", key);
      }
   }
   else	// Generate new alarm
   {
      uint32_t parentAlarmId = 0;
      if ((m_rcaScriptName != nullptr) && (m_rcaScriptName[0] != 0))
	   {
	      shared_ptr<NetObj> object = FindObjectById(event->getSourceId());
	      NXSL_VM *vm = CreateServerScriptVM(m_rcaScriptName, object);
	      if (vm != nullptr)
	      {
	         SetRestrictedSecurityContext(vm);
	         vm->setGlobalVariable("$event", vm->createValue(vm->createObject(&g_nxslEventClass, event, true)));
	         if (vm->run())
	         {
	            NXSL_Value *result = vm->getResult();
	            if (result->isObject(_T("Alarm")))
	            {
	               parentAlarmId = static_cast<Alarm*>(result->getValueAsObject()->getData())->getAlarmId();
	               nxlog_debug_tag(DEBUG_TAG, 5, _T("Root cause analysis script in rule %d has found parent alarm %u (%s)"),
	                        m_id + 1, parentAlarmId, static_cast<Alarm*>(result->getValueAsObject()->getData())->getMessage());
	               if (rec != nullptr)
	                  rec->recordRootCause(parentAlarmId);
	            }
	         }
	         else
	         {
	            ReportScriptError(SCRIPT_CONTEXT_EVENT_PROC, FindObjectById(event->getSourceId()).get(), 0, vm->getErrorText(), m_rcaScriptName);
	            nxlog_write(NXLOG_ERROR, _T("Failed to execute root cause analysis script for event processing policy rule #%u in chain \"%s\" (%s)"), m_id + 1, m_chainName.cstr(), vm->getErrorText());
	         }
	         delete vm;
	      }
	   }
	   String message = event->expandText(m_alarmMessage);
	   String impact = event->expandText(m_alarmImpact);

	   // Category list returned by alarm category script replaces static category list configured for the rule
	   IntegerArray<uint32_t> scriptCategories;
	   const IntegerArray<uint32_t> *alarmCategories = &m_alarmCategoryList;
	   if ((m_alarmCategoryScriptName != nullptr) && (m_alarmCategoryScriptName[0] != 0) && resolveAlarmCategories(event, &scriptCategories))
	      alarmCategories = &scriptCategories;

	   alarmId = CreateNewAlarm(m_guid, m_comments, message, key, impact,
                     (m_alarmSeverity == SEVERITY_FROM_EVENT) ? event->getSeverity() : m_alarmSeverity,
                     m_alarmTimeout, m_alarmTimeoutEvent, parentAlarmId, m_rcaScriptName, event, 0, *alarmCategories,
                     (m_flags & RF_CREATE_TICKET) != 0, (m_flags & RF_REQUEST_AI_COMMENT) != 0,
                     m_alarmFlapCount, m_alarmFlapWindow);
	   event->setLastAlarmMessage(message);
	   event->setLastAlarmId(alarmId);

      // Create incident if RF_CREATE_INCIDENT flag is set and alarm was created
      if ((m_flags & RF_CREATE_INCIDENT) && (alarmId != 0))
      {
         createIncidentFromAlarm(event, alarmId, rec);
      }
	}

   event->setLastAlarmKey(key);
	return alarmId;
}

/**
 * Load rule from database
 */
bool EPRule::loadFromDB(DB_HANDLE hdb)
{
   DB_RESULT hResult;
   TCHAR szQuery[256];
   bool bSuccess = true;

   // Load rule's sources
   _sntprintf(szQuery, 256, _T("SELECT object_id FROM policy_source_list WHERE chain_id=%d AND rule_id=%d and exclusion='0'"), m_chainId, m_id);
   hResult = DBSelect(hdb, szQuery);
   if (hResult != nullptr)
   {
      int count = DBGetNumRows(hResult);
      for(int i = 0; i < count; i++)
         m_sources.add(DBGetFieldULong(hResult, i, 0));
      DBFreeResult(hResult);
   }
   else
   {
      bSuccess = false;
   }

   // Load rule's sources exclusions
   _sntprintf(szQuery, 256, _T("SELECT object_id FROM policy_source_list WHERE chain_id=%d AND rule_id=%d and exclusion='1'"), m_chainId, m_id);
   hResult = DBSelect(hdb, szQuery);
   if (hResult != nullptr)
   {
      int count = DBGetNumRows(hResult);
      for(int i = 0; i < count; i++)
         m_sourceExclusions.add(DBGetFieldULong(hResult, i, 0));
      DBFreeResult(hResult);
   }
   else
   {
      bSuccess = false;
   }

   // Load rule's events
   _sntprintf(szQuery, 256, _T("SELECT event_code FROM policy_event_list WHERE chain_id=%d AND rule_id=%d"), m_chainId, m_id);
   hResult = DBSelect(hdb, szQuery);
   if (hResult != nullptr)
   {
      int count = DBGetNumRows(hResult);
      for(int i = 0; i < count; i++)
         m_events.add(DBGetFieldULong(hResult, i, 0));
      DBFreeResult(hResult);
   }
   else
   {
      bSuccess = false;
   }

   // Load rule's events
   _sntprintf(szQuery, 256, _T("SELECT time_filter,date_filter FROM policy_time_frame_list WHERE chain_id=%d AND rule_id=%d"), m_chainId, m_id);
   hResult = DBSelect(hdb, szQuery);
   if (hResult != nullptr)
   {
      int count = DBGetNumRows(hResult);
      for(int i = 0; i < count; i++)
      {
         m_timeFrames.add(new TimeFrame(DBGetFieldULong(hResult, i, 0), DBGetFieldUInt64(hResult, i, 1)));
      }
      DBFreeResult(hResult);
   }
   else
   {
      bSuccess = false;
   }

   // Load rule's actions
   _sntprintf(szQuery, 256, _T("SELECT action_id,timer_delay,timer_key,blocking_timer_key,snooze_time,active FROM policy_action_list WHERE chain_id=%d AND rule_id=%d"), m_chainId, m_id);
   hResult = DBSelect(hdb, szQuery);
   if (hResult != nullptr)
   {
      int count = DBGetNumRows(hResult);
      for(int i = 0; i < count; i++)
      {
         uint32_t actionId = DBGetFieldULong(hResult, i, 0);
         TCHAR *timerDelay = DBGetField(hResult, i, 1, nullptr, 0);
         TCHAR *timerKey = DBGetField(hResult, i, 2, nullptr, 0);
         TCHAR *blockingTimerKey = DBGetField(hResult, i, 3, nullptr, 0);
         TCHAR *snoozeTime = DBGetField(hResult, i, 4, nullptr, 0);
         bool active = DBGetFieldLong(hResult, i, 5) ? true : false;
         m_actions.add(new ActionExecutionConfiguration(actionId, timerDelay, snoozeTime, timerKey, blockingTimerKey, active));
      }
      DBFreeResult(hResult);
   }
   else
   {
      bSuccess = false;
   }

   // Load timer cancellations
   _sntprintf(szQuery, 256, _T("SELECT timer_key FROM policy_timer_cancellation_list WHERE chain_id=%d AND rule_id=%d"), m_chainId, m_id);
   hResult = DBSelect(hdb, szQuery);
   if (hResult != nullptr)
   {
      int count = DBGetNumRows(hResult);
      for(int i = 0; i < count; i++)
      {
         m_timerCancellations.addPreallocated(DBGetField(hResult, i, 0, nullptr, 0));
      }
      DBFreeResult(hResult);
   }
   else
   {
      bSuccess = false;
   }

   // Load pstorage actions
   _sntprintf(szQuery, 256, _T("SELECT ps_key,action,value FROM policy_pstorage_actions WHERE chain_id=%d AND rule_id=%d"), m_chainId, m_id);
   hResult = DBSelect(hdb, szQuery);
   if (hResult != nullptr)
   {
      TCHAR key[MAX_DB_STRING];
      int count = DBGetNumRows(hResult);
      for(int i = 0; i < count; i++)
      {
         DBGetField(hResult, i, 0, key, MAX_DB_STRING);
         if (DBGetFieldLong(hResult, i, 1) == EPP_ACTION_SET)
         {
            m_pstorageSetActions.setPreallocated(MemCopyString(key), DBGetField(hResult, i, 2, nullptr, 0));
         }
         if (DBGetFieldLong(hResult, i, 1) == EPP_ACTION_DELETE)
         {
            m_pstorageDeleteActions.add(key);
         }
      }
      DBFreeResult(hResult);
   }
   else
   {
      bSuccess = false;
   }

   // Load custom attributes actions
   _sntprintf(szQuery, 256, _T("SELECT attribute_name,action,value FROM policy_cattr_actions WHERE chain_id=%d AND rule_id=%d"), m_chainId, m_id);
   hResult = DBSelect(hdb, szQuery);
   if (hResult != nullptr)
   {
      TCHAR key[MAX_DB_STRING];
      int count = DBGetNumRows(hResult);
      for(int i = 0; i < count; i++)
      {
         DBGetField(hResult, i, 0, key, MAX_DB_STRING);
         if (DBGetFieldLong(hResult, i, 1) == EPP_ACTION_SET)
         {
            m_customAttributeSetActions.setPreallocated(MemCopyString(key), DBGetField(hResult, i, 2, nullptr, 0));
         }
         if (DBGetFieldLong(hResult, i, 1) == EPP_ACTION_DELETE)
         {
            m_customAttributeDeleteActions.add(key);
         }
      }
      DBFreeResult(hResult);
   }
   else
   {
      bSuccess = false;
   }

   // Load alarm categories
   _sntprintf(szQuery, 256, _T("SELECT category_id FROM alarm_category_map WHERE chain_id=%d AND rule_id=%d"), m_chainId, m_id);
   hResult = DBSelect(hdb, szQuery);
   if (hResult != nullptr)
   {
      int count = DBGetNumRows(hResult);
      for(int i = 0; i < count; i++)
      {
         m_alarmCategoryList.add(DBGetFieldULong(hResult, i, 0));
      }
      DBFreeResult(hResult);
   }
   else
   {
      bSuccess = false;
   }

   // Load chain calls (target chains entered when this rule matches), ordered by sequence
   _sntprintf(szQuery, 256, _T("SELECT target_chain_id FROM policy_chain_call_list WHERE chain_id=%d AND rule_id=%d ORDER BY sequence_number"), m_chainId, m_id);
   hResult = DBSelect(hdb, szQuery);
   if (hResult != nullptr)
   {
      int count = DBGetNumRows(hResult);
      for(int i = 0; i < count; i++)
      {
         m_chainCalls.add(new EPRuleChainCall(DBGetFieldULong(hResult, i, 0)));
      }
      DBFreeResult(hResult);
   }
   else
   {
      bSuccess = false;
   }

   return bSuccess;
}

/**
 * Callback for persistent storage set actions
 */
static EnumerationCallbackResult SaveEppActions(const TCHAR *key, const void *value, void *data)
{
   DB_STATEMENT hStmt = (DB_STATEMENT)data;
   DBBind(hStmt, 2, DB_SQLTYPE_VARCHAR, key, DB_BIND_STATIC, 127);
   DBBind(hStmt, 3, DB_SQLTYPE_VARCHAR, (TCHAR *)value, DB_BIND_STATIC);
   return DBExecute(hStmt) ? _CONTINUE : _STOP;
}

/**
 * Save rule to database
 */
bool EPRule::saveToDB(DB_HANDLE hdb, const uuid& modifiedByGuid, const TCHAR* modifiedByName, time_t modificationTime) const
{
   bool success;
	TCHAR pszQuery[1024];
   // General attributes
   DB_STATEMENT hStmt = DBPrepare(hdb, _T("INSERT INTO event_policy (rule_id,rule_guid,flags,comments,alarm_message,alarm_impact,")
                                  _T("alarm_severity,alarm_key,filter_script,alarm_timeout,alarm_timeout_event,rca_script_name,")
                                  _T("action_script,downtime_tag,ai_instructions,incident_delay,incident_title,incident_description,")
                                  _T("incident_ai_depth,incident_ai_prompt,modified_by_guid,modified_by_name,modification_time,")
                                  _T("alarm_category_script,chain_id,alarm_flap_count,alarm_flap_window) ")
                                  _T("VALUES (?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?)"));
   if (hStmt != nullptr)
   {
      DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, m_id);
      DBBind(hStmt, 2, DB_SQLTYPE_VARCHAR, m_guid);
      DBBind(hStmt, 3, DB_SQLTYPE_INTEGER, m_flags);
      DBBind(hStmt, 4, DB_SQLTYPE_TEXT,  m_comments, DB_BIND_STATIC);
      DBBind(hStmt, 5, DB_SQLTYPE_VARCHAR, m_alarmMessage, DB_BIND_STATIC, MAX_EVENT_MSG_LENGTH);
      DBBind(hStmt, 6, DB_SQLTYPE_VARCHAR, m_alarmImpact, DB_BIND_STATIC, 1000);
      DBBind(hStmt, 7, DB_SQLTYPE_INTEGER, m_alarmSeverity);
      DBBind(hStmt, 8, DB_SQLTYPE_VARCHAR, m_alarmKey, DB_BIND_STATIC, MAX_DB_STRING);
      DBBind(hStmt, 9, DB_SQLTYPE_TEXT, m_filterScriptSource, DB_BIND_STATIC);
      DBBind(hStmt, 10, DB_SQLTYPE_INTEGER, m_alarmTimeout);
      DBBind(hStmt, 11, DB_SQLTYPE_INTEGER, m_alarmTimeoutEvent);
      DBBind(hStmt, 12, DB_SQLTYPE_VARCHAR, m_rcaScriptName, DB_BIND_STATIC, MAX_DB_STRING);
      DBBind(hStmt, 13, DB_SQLTYPE_TEXT, m_actionScriptSource, DB_BIND_STATIC);
      DBBind(hStmt, 14, DB_SQLTYPE_VARCHAR, m_downtimeTag, DB_BIND_STATIC);
      DBBind(hStmt, 15, DB_SQLTYPE_TEXT, m_aiInstructions, DB_BIND_STATIC);
      DBBind(hStmt, 16, DB_SQLTYPE_INTEGER, m_incidentDelay);
      DBBind(hStmt, 17, DB_SQLTYPE_VARCHAR, m_incidentTitle, DB_BIND_STATIC, 255);
      DBBind(hStmt, 18, DB_SQLTYPE_VARCHAR, m_incidentDescription, DB_BIND_STATIC, 2000);
      DBBind(hStmt, 19, DB_SQLTYPE_INTEGER, m_incidentAIAnalysisDepth);
      DBBind(hStmt, 20, DB_SQLTYPE_VARCHAR, m_incidentAIPrompt, DB_BIND_STATIC, 2000);
      DBBind(hStmt, 21, DB_SQLTYPE_VARCHAR, modifiedByGuid);
      DBBind(hStmt, 22, DB_SQLTYPE_VARCHAR, modifiedByName, DB_BIND_STATIC, 63);
      DBBind(hStmt, 23, DB_SQLTYPE_INTEGER, static_cast<uint32_t>(modificationTime));
      DBBind(hStmt, 24, DB_SQLTYPE_VARCHAR, m_alarmCategoryScriptName, DB_BIND_STATIC, MAX_DB_STRING);
      DBBind(hStmt, 25, DB_SQLTYPE_INTEGER, m_chainId);
      DBBind(hStmt, 26, DB_SQLTYPE_INTEGER, m_alarmFlapCount);
      DBBind(hStmt, 27, DB_SQLTYPE_INTEGER, m_alarmFlapWindow);
      success = DBExecute(hStmt);
      DBFreeStatement(hStmt);
   }
   else
   {
      success = false;
   }

   // Actions
   if (success && !m_actions.isEmpty())
   {
      DB_STATEMENT hStmt = DBPrepare(hdb, _T("INSERT INTO policy_action_list (rule_id,action_id,timer_delay,timer_key,blocking_timer_key,snooze_time,active,record_id,chain_id) VALUES (?,?,?,?,?,?,?,?,?)"), m_actions.size() > 1);
      if (hStmt != nullptr)
      {
         DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, m_id);
         DBBind(hStmt, 9, DB_SQLTYPE_INTEGER, m_chainId);
         for(int i = 0; i < m_actions.size() && success; i++)
         {
            const ActionExecutionConfiguration *a = m_actions.get(i);
            DBBind(hStmt, 2, DB_SQLTYPE_INTEGER, a->actionId);
            DBBind(hStmt, 3, DB_SQLTYPE_VARCHAR, a->timerDelay, DB_BIND_STATIC, 127);
            DBBind(hStmt, 4, DB_SQLTYPE_VARCHAR, a->timerKey, DB_BIND_STATIC, 127);
            DBBind(hStmt, 5, DB_SQLTYPE_VARCHAR, a->blockingTimerKey, DB_BIND_STATIC, 127);
            DBBind(hStmt, 6, DB_SQLTYPE_VARCHAR, a->snoozeTime, DB_BIND_STATIC, 127);
            DBBind(hStmt, 7, DB_SQLTYPE_VARCHAR, a->active ? _T("1") : _T("0"), DB_BIND_STATIC);
            DBBind(hStmt, 8, DB_SQLTYPE_INTEGER, i);
            success = DBExecute(hStmt);
         }
         DBFreeStatement(hStmt);
      }
      else
      {
         success = false;
      }
   }

   // Timer cancellations
   if (success && !m_timerCancellations.isEmpty())
   {
      DB_STATEMENT hStmt = DBPrepare(hdb, _T("INSERT INTO policy_timer_cancellation_list (rule_id,timer_key,chain_id) VALUES (?,?,?)"), m_timerCancellations.size() > 1);
      if (hStmt != nullptr)
      {
         DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, m_id);
         DBBind(hStmt, 3, DB_SQLTYPE_INTEGER, m_chainId);
         for(int i = 0; i < m_timerCancellations.size() && success; i++)
         {
            DBBind(hStmt, 2, DB_SQLTYPE_VARCHAR, m_timerCancellations.get(i), DB_BIND_STATIC, 127);
            success = DBExecute(hStmt);
         }
         DBFreeStatement(hStmt);
      }
      else
      {
         success = false;
      }
   }

   // Events
   if (success && !m_events.isEmpty())
   {
      for(int i = 0; i < m_events.size() && success; i++)
      {
         _sntprintf(pszQuery, 1024, _T("INSERT INTO policy_event_list (rule_id,event_code,chain_id) VALUES (%d,%d,%d)"), m_id, m_events.get(i), m_chainId);
         success = DBQuery(hdb, pszQuery);
      }
   }

   // Time frames
   if (success && !m_timeFrames.isEmpty())
   {
      hStmt = DBPrepare(hdb, _T("INSERT INTO policy_time_frame_list (rule_id,time_frame_id,time_filter,date_filter,chain_id) VALUES (?,?,?,?,?)"), m_timeFrames.size() > 1);
      if (hStmt != nullptr)
      {
         DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, m_id);
         DBBind(hStmt, 5, DB_SQLTYPE_INTEGER, m_chainId);
         int i = 0;
         for(TimeFrame *frame : m_timeFrames)
         {
            DBBind(hStmt, 2, DB_SQLTYPE_INTEGER, i++);
            DBBind(hStmt, 3, DB_SQLTYPE_INTEGER, frame->getTimeFilter());
            DBBind(hStmt, 4, DB_SQLTYPE_BIGINT, frame->getDateFilter());
            success = DBExecute(hStmt);
         }
         DBFreeStatement(hStmt);
      }
      else
      {
         success = false;
      }
   }

   // Sources
   if (success && !m_sources.isEmpty())
   {
      for(int i = 0; i < m_sources.size() && success; i++)
      {
         _sntprintf(pszQuery, 1024, _T("INSERT INTO policy_source_list (rule_id,object_id,exclusion,chain_id) VALUES (%d,%d,'0',%d)"), m_id, m_sources.get(i), m_chainId);
         success = DBQuery(hdb, pszQuery);
      }
   }

   // Source exclusions
   if (success && !m_sourceExclusions.isEmpty())
   {
      for(int i = 0; i < m_sourceExclusions.size() && success; i++)
      {
         _sntprintf(pszQuery, 1024, _T("INSERT INTO policy_source_list (rule_id,object_id,exclusion,chain_id) VALUES (%d,%d,'1',%d)"), m_id, m_sourceExclusions.get(i), m_chainId);
         success = DBQuery(hdb, pszQuery);
      }
   }

	// Persistent storage actions
   if (success && !m_pstorageSetActions.isEmpty())
   {
      hStmt = DBPrepare(hdb, _T("INSERT INTO policy_pstorage_actions (rule_id,action,ps_key,value,chain_id) VALUES (?,'1',?,?,?)"), m_pstorageSetActions.size() > 1);
      if (hStmt != nullptr)
      {
         DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, m_id);
         DBBind(hStmt, 4, DB_SQLTYPE_INTEGER, m_chainId);
         success = _STOP != m_pstorageSetActions.forEach(SaveEppActions, hStmt);
         DBFreeStatement(hStmt);
      }
   }

   if (success && !m_pstorageDeleteActions.isEmpty())
   {
      hStmt = DBPrepare(hdb, _T("INSERT INTO policy_pstorage_actions (rule_id,action,ps_key,chain_id) VALUES (?,'2',?,?)"), m_pstorageDeleteActions.size() > 1);
      if (hStmt != nullptr)
      {
         DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, m_id);
         DBBind(hStmt, 3, DB_SQLTYPE_INTEGER, m_chainId);
         for(int i = 0; i < m_pstorageDeleteActions.size() && success; i++)
         {
            DBBind(hStmt, 2, DB_SQLTYPE_VARCHAR, m_pstorageDeleteActions.get(i), DB_BIND_STATIC, 127);
            success = DBExecute(hStmt);
         }
         DBFreeStatement(hStmt);
      }
   }

   // Custom attribute actions
   if (success && !m_customAttributeSetActions.isEmpty())
   {
      hStmt = DBPrepare(hdb, _T("INSERT INTO policy_cattr_actions (rule_id,action,attribute_name,value,chain_id) VALUES (?,'1',?,?,?)"), m_customAttributeSetActions.size() > 1);
      if (hStmt != nullptr)
      {
         DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, m_id);
         DBBind(hStmt, 4, DB_SQLTYPE_INTEGER, m_chainId);
         success = _STOP != m_customAttributeSetActions.forEach(SaveEppActions, hStmt);
         DBFreeStatement(hStmt);
      }
   }

   if (success && !m_customAttributeDeleteActions.isEmpty())
   {
      hStmt = DBPrepare(hdb, _T("INSERT INTO policy_cattr_actions (rule_id,action,attribute_name,chain_id) VALUES (?,'2',?,?)"), m_pstorageDeleteActions.size() > 1);
      if (hStmt != nullptr)
      {
         DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, m_id);
         DBBind(hStmt, 3, DB_SQLTYPE_INTEGER, m_chainId);
         for(int i = 0; i < m_customAttributeDeleteActions.size() && success; i++)
         {
            DBBind(hStmt, 2, DB_SQLTYPE_VARCHAR, m_customAttributeDeleteActions.get(i), DB_BIND_STATIC, 127);
            success = DBExecute(hStmt);
         }
         DBFreeStatement(hStmt);
      }
   }

   // Alarm categories
   if (success && !m_alarmCategoryList.isEmpty())
   {
      hStmt = DBPrepare(hdb, _T("INSERT INTO alarm_category_map (rule_id,category_id,chain_id) VALUES (?,?,?)"), m_alarmCategoryList.size() > 1);
      if (hStmt != nullptr)
      {
         DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, m_id);
         DBBind(hStmt, 3, DB_SQLTYPE_INTEGER, m_chainId);
         for(int i = 0; (i < m_alarmCategoryList.size()) && success; i++)
         {
            DBBind(hStmt, 2, DB_SQLTYPE_INTEGER, m_alarmCategoryList.get(i));
            success = DBExecute(hStmt);
         }
         DBFreeStatement(hStmt);
      }
   }

   // Chain calls (target chains entered when this rule matches); sequence_number = index
   if (success && (m_chainCalls.size() > 0))
   {
      hStmt = DBPrepare(hdb, _T("INSERT INTO policy_chain_call_list (chain_id,rule_id,target_chain_id,sequence_number) VALUES (?,?,?,?)"), m_chainCalls.size() > 1);
      if (hStmt != nullptr)
      {
         DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, m_chainId);
         DBBind(hStmt, 2, DB_SQLTYPE_INTEGER, m_id);
         for(int i = 0; (i < m_chainCalls.size()) && success; i++)
         {
            DBBind(hStmt, 3, DB_SQLTYPE_INTEGER, m_chainCalls.get(i)->targetChainId);
            DBBind(hStmt, 4, DB_SQLTYPE_INTEGER, i);
            success = DBExecute(hStmt);
         }
         DBFreeStatement(hStmt);
      }
      else
      {
         success = false;
      }
   }

   return success;
}

/**
 * Create NXCP message with rule's data
 */
void EPRule::fillMessage(NXCPMessage *msg) const
{
   msg->setField(VID_FLAGS, m_flags);
   msg->setField(VID_RULE_ID, m_id);
   msg->setField(VID_CHAIN_ID, m_chainId);
   msg->setField(VID_CHAIN_CALL_COUNT, static_cast<uint32_t>(m_chainCalls.size()));
   for(int i = 0; i < m_chainCalls.size(); i++)
      msg->setField(VID_CHAIN_CALL_LIST_BASE + i, m_chainCalls.get(i)->targetChainId);
   msg->setField(VID_GUID, m_guid);
   msg->setField(VID_RULE_ERRORS, getErrors());
   msg->setField(VID_RULE_VERSION, m_version);
   msg->setField(VID_MODIFIED_BY_GUID, m_modifiedByGuid);
   msg->setField(VID_MODIFIED_BY_NAME, m_modifiedByName);
   msg->setField(VID_MODIFICATION_TIME, static_cast<uint32_t>(m_modificationTime));
   msg->setField(VID_ALARM_SEVERITY, static_cast<int16_t>(m_alarmSeverity));
   msg->setField(VID_ALARM_KEY, m_alarmKey);
   msg->setField(VID_ALARM_MESSAGE, m_alarmMessage);
   msg->setField(VID_IMPACT, m_alarmImpact);
   msg->setField(VID_ALARM_TIMEOUT, m_alarmTimeout);
   msg->setField(VID_ALARM_TIMEOUT_EVENT, m_alarmTimeoutEvent);
   msg->setField(VID_ALARM_FLAP_COUNT, m_alarmFlapCount);
   msg->setField(VID_ALARM_FLAP_WINDOW, m_alarmFlapWindow);
   msg->setFieldFromInt32Array(VID_ALARM_CATEGORY_ID, &m_alarmCategoryList);
   msg->setField(VID_RCA_SCRIPT_NAME, m_rcaScriptName);
   msg->setField(VID_ALARM_CATEGORY_SCRIPT, m_alarmCategoryScriptName);
   msg->setField(VID_DOWNTIME_TAG, m_downtimeTag);
   msg->setField(VID_COMMENTS, CHECK_NULL_EX(m_comments));
   msg->setField(VID_AI_INSTRUCTIONS, CHECK_NULL_EX(m_aiInstructions));
   msg->setField(VID_NUM_ACTIONS, static_cast<uint32_t>(m_actions.size()));
   uint32_t fieldId = VID_ACTION_LIST_BASE;
   for(int i = 0; i < m_actions.size(); i++)
   {
      const ActionExecutionConfiguration *a = m_actions.get(i);
      msg->setField(fieldId++, a->actionId);
      msg->setField(fieldId++, a->timerDelay);
      msg->setField(fieldId++, a->timerKey);
      msg->setField(fieldId++, a->blockingTimerKey);
      msg->setField(fieldId++, a->snoozeTime);
      msg->setField(fieldId++, a->active);
      fieldId += 4;
   }
   msg->setField(VID_TIMER_LIST, m_timerCancellations);
   msg->setFieldFromInt32Array(VID_RULE_EVENTS, &m_events);
   msg->setFieldFromInt32Array(VID_RULE_SOURCES, &m_sources);
   msg->setFieldFromInt32Array(VID_RULE_SOURCE_EXCLUSIONS, &m_sourceExclusions);

   msg->setField(VID_NUM_TIME_FRAMES, static_cast<uint32_t>(m_timeFrames.size()));
   fieldId = VID_TIME_FRAME_LIST_BASE;
   for(int i = 0; i < m_timeFrames.size(); i++)
   {
      TimeFrame *timeFrame = m_timeFrames.get(i);
      msg->setField(fieldId++, timeFrame->getTimeFilter());
      msg->setField(fieldId++, timeFrame->getDateFilter());
   }
   msg->setField(VID_SCRIPT, CHECK_NULL_EX(m_filterScriptSource));
   msg->setField(VID_ACTION_SCRIPT, CHECK_NULL_EX(m_actionScriptSource));
   m_pstorageSetActions.fillMessage(msg, VID_PSTORAGE_SET_LIST_BASE, VID_NUM_SET_PSTORAGE);
   m_pstorageDeleteActions.fillMessage(msg, VID_PSTORAGE_DELETE_LIST_BASE, VID_NUM_DELETE_PSTORAGE);
   m_customAttributeSetActions.fillMessage(msg, VID_CUSTOM_ATTR_SET_LIST_BASE, VID_CUSTOM_ATTR_SET_COUNT);
   m_customAttributeDeleteActions.fillMessage(msg, VID_CUSTOM_ATTR_DEL_LIST_BASE, VID_CUSTOM_ATTR_DEL_COUNT);
   msg->setField(VID_INCIDENT_DELAY, m_incidentDelay);
   msg->setField(VID_INCIDENT_TITLE, CHECK_NULL_EX(m_incidentTitle));
   msg->setField(VID_INCIDENT_DESCRIPTION, CHECK_NULL_EX(m_incidentDescription));
   msg->setField(VID_INCIDENT_AI_DEPTH, static_cast<int32_t>(m_incidentAIAnalysisDepth));
   msg->setField(VID_INCIDENT_AI_PROMPT, CHECK_NULL_EX(m_incidentAIPrompt));
}

/**
 * Create configuration export record. Produces the same data as toJson() but with object, event,
 * and action references enriched with names and GUIDs so the record can be imported on another server.
 */
json_t *EPRule::createExportRecord() const
{
   json_t *root = toJson();
   json_object_set_new(root, "id", json_integer(m_id + 1));
   json_object_del(root, "errors");   // Errors and version reflect state of this server and are meaningless in exported configuration
   json_object_del(root, "version");

   // Replace source ID array with full object information
   json_t *sources = json_array();
   for(int i = 0; i < m_sources.size(); i++)
   {
      shared_ptr<NetObj> object = FindObjectById(m_sources.get(i));
      if (object != nullptr)
      {
         json_t *source = json_object();
         json_object_set_new(source, "id", json_integer(object->getId()));
         json_object_set_new(source, "name", json_string_w(object->getName()));
         json_object_set_new(source, "guid", object->getGuid().toJson());
         json_object_set_new(source, "class", json_integer(object->getObjectClass()));
         if (object->getObjectClass() == OBJECT_NODE)
            json_object_set_new(source, "localManagement", json_boolean(static_cast<Node&>(*object).isLocalManagement()));
         json_array_append_new(sources, source);
      }
   }
   json_object_set_new(root, "sources", sources);

   // Replace source exclusion ID array with full object information
   json_t *sourceExclusions = json_array();
   for(int i = 0; i < m_sourceExclusions.size(); i++)
   {
      shared_ptr<NetObj> object = FindObjectById(m_sourceExclusions.get(i));
      if (object != nullptr)
      {
         json_t *sourceExclusion = json_object();
         json_object_set_new(sourceExclusion, "id", json_integer(object->getId()));
         json_object_set_new(sourceExclusion, "name", json_string_w(object->getName()));
         json_object_set_new(sourceExclusion, "guid", object->getGuid().toJson());
         json_object_set_new(sourceExclusion, "class", json_integer(object->getObjectClass()));
         if (object->getObjectClass() == OBJECT_NODE)
            json_object_set_new(sourceExclusion, "localManagement", json_boolean(static_cast<Node&>(*object).isLocalManagement()));
         json_array_append_new(sourceExclusions, sourceExclusion);
      }
   }
   json_object_set_new(root, "sourceExclusions", sourceExclusions);

   // Replace event code array with name/id pairs (XML-compatible structure)
   json_t *events = json_array();
   for(int i = 0; i < m_events.size(); i++)
   {
      uint32_t eventCode = m_events.get(i);
      json_t *event = json_object();
      wchar_t eventName[MAX_EVENT_NAME];
      json_object_set_new(event, "name", EventNameFromCode(eventCode, eventName) ? json_string_t(eventName) : json_string("UNKNOWN_EVENT"));
      json_object_set_new(event, "id", json_integer(eventCode));
      json_array_append_new(events, event);
   }
   json_object_set_new(root, "events", events);

   // Replace action list with version including action GUIDs
   json_t *actions = json_array();
   for(int i = 0; i < m_actions.size(); i++)
   {
      const ActionExecutionConfiguration *d = m_actions.get(i);
      json_t *action = json_object();
      json_object_set_new(action, "id", json_integer(d->actionId));
      json_object_set_new(action, "guid", GetActionGUID(d->actionId).toJson());
      json_object_set_new(action, "timerDelay", json_string_t(d->timerDelay));
      json_object_set_new(action, "timerKey", json_string_t(d->timerKey));
      json_object_set_new(action, "blockingTimerKey", json_string_t(d->blockingTimerKey));
      json_object_set_new(action, "snoozeTime", json_string_t(d->snoozeTime));
      json_object_set_new(action, "active", json_boolean(d->active));
      json_array_append_new(actions, action);
   }
   json_object_set_new(root, "actions", actions);

   // Export alarm timeout event by name
   wchar_t alarmTimeoutEventName[MAX_EVENT_NAME];
   json_object_set_new(root, "alarmTimeoutEvent",
      EventNameFromCode(m_alarmTimeoutEvent, alarmTimeoutEventName) ? json_string_t(alarmTimeoutEventName) : json_string("UNKNOWN_EVENT"));

   return root;
}

/**
 * Serialize rule to JSON. If assistantMode is true, output is formed to be more usable by AI assistants.
 */
json_t *EPRule::toJson(bool assistantMode) const
{
   json_t *root = json_object();
   json_object_set_new(root, "guid", m_guid.toJson());
   json_object_set_new(root, "version", json_integer(m_version));
   json_object_set_new(root, "chainId", json_integer(m_chainId));
   json_t *chainCalls = json_array();
   for(int i = 0; i < m_chainCalls.size(); i++)
      json_array_append_new(chainCalls, json_integer(m_chainCalls.get(i)->targetChainId));
   json_object_set_new(root, "chainCalls", chainCalls);
   json_object_set_new(root, "sources", m_sources.toJson());
   json_object_set_new(root, "sourceExclusions", m_sourceExclusions.toJson());
   json_object_set_new(root, "events", m_events.toJson());
   json_t *timeFrames = json_array();
   for(TimeFrame *frame : m_timeFrames)
   {
      json_t *timeFrame = json_object();
      json_object_set_new(timeFrame, "time", json_integer(frame->getTimeFilter()));
      json_object_set_new(timeFrame, "date", json_integer(frame->getDateFilter()));
      json_array_append_new(timeFrames, timeFrame);
   }
   json_object_set_new(root, "timeFrames", timeFrames);
   json_t *actions = json_array();
   for(int i = 0; i < m_actions.size(); i++)
   {
      const ActionExecutionConfiguration *d = m_actions.get(i);
      json_t *action = json_object();
      json_object_set_new(action, "id", json_integer(d->actionId));
      json_object_set_new(action, "timerDelay", json_string_t(d->timerDelay));
      json_object_set_new(action, "timerKey", json_string_t(d->timerKey));
      json_object_set_new(action, "blockingTimerKey", json_string_t(d->blockingTimerKey));
      json_object_set_new(action, "snoozeTime", json_string_t(d->snoozeTime));
      json_object_set_new(action, "active", json_boolean(d->active));
      json_array_append_new(actions, action);
   }
   json_object_set_new(root, "actions", actions);
   json_t *timerCancellations = json_array();
   for(int i = 0; i < m_timerCancellations.size(); i++)
   {
      json_array_append_new(timerCancellations, json_string_t(m_timerCancellations.get(i)));
   }
   json_object_set_new(root, "timerCancellations", timerCancellations);
   json_object_set_new(root, "comments", json_string_t(m_comments));
   json_object_set_new(root, "downtimeTag", json_string_w(m_downtimeTag));
   json_object_set_new(root, "filterScript", json_string_t(m_filterScriptSource));
   json_object_set_new(root, "actionScript", json_string_t(m_actionScriptSource));
   json_object_set_new(root, "rootCauseAnalysisScript", json_string_t(m_rcaScriptName));
   json_object_set_new(root, "alarmCategories", m_alarmCategoryList.toJson());
   json_object_set_new(root, "alarmCategoryScript", json_string_t(m_alarmCategoryScriptName));
   json_object_set_new(root, "pstorageSetActions", m_pstorageSetActions.toJson());
   json_object_set_new(root, "pstorageDeleteActions", m_pstorageDeleteActions.toJson());
   json_object_set_new(root, "customAttributeSetActions", m_customAttributeSetActions.toJson());
   json_object_set_new(root, "customAttributeDeleteActions", m_customAttributeDeleteActions.toJson());
   json_object_set_new(root, "aiInstructions", json_string_t(m_aiInstructions));

   uint32_t errors = getErrors();
   json_object_set_new(root, "errors", (errors != 0) ? json_boolean_object(errors, s_ruleErrorMapping) : json_null());

   if (assistantMode)
   {
      bool generateAlarm = (m_flags & RF_GENERATE_ALARM) != 0 && m_alarmSeverity != SEVERITY_RESOLVE && m_alarmSeverity != SEVERITY_TERMINATE;
      if (generateAlarm)
      {
         json_object_set_new(root, "alarmSeverity", json_string_w((m_alarmSeverity == SEVERITY_FROM_EVENT) ? L"same as event" : GetStatusAsText(m_alarmSeverity, true)));
         json_object_set_new(root, "alarmMessage", json_string_t(m_alarmMessage));
         json_object_set_new(root, "alarmImpact", json_string_t(m_alarmImpact));
         json_object_set_new(root, "alarmTimeout", json_integer(m_alarmTimeout));
         json_object_set_new(root, "alarmTimeoutEvent", json_integer(m_alarmTimeoutEvent));
         json_object_set_new(root, "alarmFlapCount", json_integer(m_alarmFlapCount));
         json_object_set_new(root, "alarmFlapWindow", json_integer(m_alarmFlapWindow));
      }
      if ((m_flags & RF_GENERATE_ALARM) != 0)
      {
         json_object_set_new(root, "alarmKey", json_string_t(m_alarmKey));
      }

      json_t *flags = json_object();
      json_object_set_new(flags, "disabled", json_boolean((m_flags & RF_DISABLED) != 0));
      json_object_set_new(flags, "generateAlarm", json_boolean(generateAlarm));
      json_object_set_new(flags, "resolveAlarm", json_boolean((m_flags & RF_GENERATE_ALARM) != 0 && m_alarmSeverity == SEVERITY_RESOLVE));
      json_object_set_new(flags, "terminateAlarm", json_boolean((m_flags & RF_GENERATE_ALARM) != 0 && m_alarmSeverity == SEVERITY_TERMINATE));
      json_object_set_new(flags, "stopProcessing", json_boolean((m_flags & RF_STOP_PROCESSING) != 0));
      json_object_set_new(flags, "createTicket", json_boolean((m_flags & RF_CREATE_TICKET) != 0));
      json_object_set_new(flags, "terminateByRegexp", json_boolean((m_flags & RF_TERMINATE_BY_REGEXP) != 0));
      json_object_set_new(flags, "startDowntime", json_boolean((m_flags & RF_START_DOWNTIME) != 0));
      json_object_set_new(flags, "endDowntime", json_boolean((m_flags & RF_END_DOWNTIME) != 0));
      json_object_set_new(flags, "requestAIComment", json_boolean((m_flags & RF_REQUEST_AI_COMMENT) != 0));
      json_object_set_new(flags, "createIncident", json_boolean((m_flags & RF_CREATE_INCIDENT) != 0));
      json_object_set_new(flags, "aiAnalyzeIncident", json_boolean((m_flags & RF_AI_ANALYZE_INCIDENT) != 0));
      json_object_set_new(flags, "setLogFlag", json_boolean((m_flags & RF_SET_LOG_FLAG) != 0));
      json_object_set_new(flags, "clearLogFlag", json_boolean((m_flags & RF_CLEAR_LOG_FLAG) != 0));
      json_object_set_new(flags, "stopProcessing", json_boolean((m_flags & RF_STOP_PROCESSING) != 0));
      json_object_set_new(flags, "negatedEventMatch", json_boolean((m_flags & RF_NEGATED_EVENTS) != 0));
      json_object_set_new(flags, "negatedSourceMatch", json_boolean((m_flags & RF_NEGATED_SOURCE) != 0));
      json_object_set_new(root, "flags", flags);
   }
   else
   {
      json_object_set_new(root, "flags", json_integer(m_flags));
      json_object_set_new(root, "alarmSeverity", json_integer(m_alarmSeverity));
      json_object_set_new(root, "alarmMessage", json_string_t(m_alarmMessage));
      json_object_set_new(root, "alarmImpact", json_string_t(m_alarmImpact));
      json_object_set_new(root, "alarmKey", json_string_t(m_alarmKey));
      json_object_set_new(root, "alarmTimeout", json_integer(m_alarmTimeout));
      json_object_set_new(root, "alarmTimeoutEvent", json_integer(m_alarmTimeoutEvent));
      json_object_set_new(root, "alarmFlapCount", json_integer(m_alarmFlapCount));
      json_object_set_new(root, "alarmFlapWindow", json_integer(m_alarmFlapWindow));
      json_object_set_new(root, "incidentDelay", json_integer(m_incidentDelay));
      json_object_set_new(root, "incidentTitle", json_string_t(m_incidentTitle));
      json_object_set_new(root, "incidentDescription", json_string_t(m_incidentDescription));
      json_object_set_new(root, "incidentAIAnalysisDepth", json_integer(m_incidentAIAnalysisDepth));
      json_object_set_new(root, "incidentAIPrompt", json_string_t(m_incidentAIPrompt));
   }

   return root;
}

/**
 * Check if given action is in use by this rule
 */
bool EPRule::isActionInUse(UINT32 actionId) const
{
   for(int i = 0; i < m_actions.size(); i++)
      if (m_actions.get(i)->actionId == actionId)
         return true;
   return false;
}

/**
 * Construct event policy chain from chain registry database record.
 * Field order: chain_id,chain_guid,name,description
 */
EventPolicyChain::EventPolicyChain(DB_RESULT hResult, int row)
{
   m_id = DBGetFieldULong(hResult, row, 0);
   m_guid = DBGetFieldGUID(hResult, row, 1);
   m_name = DBGetField(hResult, row, 2, nullptr, 0);
   m_description = DBGetField(hResult, row, 3, nullptr, 0);
   m_version = 1;
}

/**
 * Construct new event policy chain with generated GUID
 */
EventPolicyChain::EventPolicyChain(uint32_t id, const wchar_t *name, const wchar_t *description)
{
   m_id = id;
   m_guid = uuid::generate();
   m_name = MemCopyStringW(name);
   m_description = MemCopyStringW(description);
   m_version = 1;
}

/**
 * Construct event policy chain with known GUID (import)
 */
EventPolicyChain::EventPolicyChain(uint32_t id, const uuid& guid, const wchar_t *name, const wchar_t *description)
{
   m_id = id;
   m_guid = guid;
   m_name = MemCopyStringW(name);
   m_description = MemCopyStringW(description);
   m_version = 1;
}

/**
 * Event policy chain destructor
 */
EventPolicyChain::~EventPolicyChain()
{
   MemFree(m_name);
   MemFree(m_description);
}

/**
 * Add access control list element
 */
void EventPolicyChain::addAccessElement(uint32_t userId, uint32_t accessRights)
{
   ACL_ELEMENT element;
   element.userId = userId;
   element.accessRights = accessRights;
   m_acl.add(element);
}

/**
 * Remove access control list element for given user or group. Returns true if element was found and removed.
 */
bool EventPolicyChain::removeAccessElement(uint32_t userId)
{
   for(int i = 0; i < m_acl.size(); i++)
   {
      if (m_acl.get(i)->userId == userId)
      {
         m_acl.remove(i);
         return true;
      }
   }
   return false;
}

/**
 * Replace access control list
 */
void EventPolicyChain::replaceACL(const StructArray<ACL_ELEMENT>& acl)
{
   m_acl.clear();
   for(int i = 0; i < acl.size(); i++)
      m_acl.add(acl.get(i));
}

/**
 * Get user's rights on this chain: explicit user entry wins, otherwise combined rights of user's groups
 */
uint32_t EventPolicyChain::getUserRights(uint32_t userId) const
{
   for(int i = 0; i < m_acl.size(); i++)
      if (m_acl.get(i)->userId == userId)
         return m_acl.get(i)->accessRights;

   uint32_t rights = 0;
   for(int i = 0; i < m_acl.size(); i++)
   {
      const ACL_ELEMENT *e = m_acl.get(i);
      if ((e->userId & GROUP_FLAG) && CheckUserMembership(userId, e->userId))
         rights |= e->accessRights;
   }
   return rights;
}

/**
 * Check if any rule of this chain calls given chain
 */
bool EventPolicyChain::isRuleCallingChain(uint32_t chainId) const
{
   for (auto& rule : m_rules)
      if (rule->isChainCalled(chainId))
         return true;
   return false;
}

/**
 * Serialize chain to JSON. Caller must hold policy lock.
 */
json_t *EventPolicyChain::toJson(bool includeRules, uint32_t callerCount) const
{
   json_t *root = json_object();
   json_object_set_new(root, "id", json_integer(m_id));
   json_object_set_new(root, "guid", m_guid.toJson());
   json_object_set_new(root, "name", json_string_w(m_name));
   json_object_set_new(root, "description", json_string_w(CHECK_NULL_EX(m_description)));
   json_object_set_new(root, "version", json_integer(m_version));
   json_t *acl = json_array();
   for(int i = 0; i < m_acl.size(); i++)
   {
      json_t *e = json_object();
      json_object_set_new(e, "userId", json_integer(m_acl.get(i)->userId));
      json_object_set_new(e, "accessRights", json_integer(m_acl.get(i)->accessRights));
      json_array_append_new(acl, e);
   }
   json_object_set_new(root, "accessList", acl);
   json_object_set_new(root, "ruleCount", json_integer(m_rules.size()));
   json_object_set_new(root, "callerCount", json_integer(callerCount));
   if (includeRules)
   {
      json_t *rules = json_array();
      int ruleNum = 1;
      for (auto& rule : m_rules)
      {
         json_t *r = rule->toJson();
         json_object_set_new(r, "ruleNumber", json_integer(ruleNum++));
         json_array_append_new(rules, r);
      }
      json_object_set_new(root, "rules", rules);
   }
   return root;
}


/**
 * Load event processing policy from database
 */
bool EventProcessingPolicy::loadFromDB()
{
   DB_RESULT hResult;
   bool success = false;

   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();

   // Chain registry (the main chain is row 0)
   hResult = DBSelect(hdb, L"SELECT chain_id,chain_guid,name,description FROM event_policy_chain");
   if (hResult != nullptr)
   {
      success = true;
      int count = DBGetNumRows(hResult);
      for(int i = 0; i < count; i++)
         m_chains.set(DBGetFieldULong(hResult, i, 0), new EventPolicyChain(hResult, i));
      DBFreeResult(hResult);
   }

   // Chain access control lists
   if (success)
   {
      hResult = DBSelect(hdb, L"SELECT chain_id,user_id,access_rights FROM policy_chain_acl");
      if (hResult != nullptr)
      {
         int count = DBGetNumRows(hResult);
         for(int i = 0; i < count; i++)
         {
            EventPolicyChain *chain = m_chains.get(DBGetFieldULong(hResult, i, 0));
            if (chain != nullptr)
               chain->addAccessElement(DBGetFieldULong(hResult, i, 1), DBGetFieldULong(hResult, i, 2));
         }
         DBFreeResult(hResult);
      }
      else
      {
         success = false;
      }
   }

   // Rules, routed to their chains by chain_id (first column)
   if (success)
   {
      hResult = DBSelect(hdb, L"SELECT chain_id,rule_id,rule_guid,flags,comments,alarm_message,"
                              L"alarm_severity,alarm_key,filter_script,alarm_timeout,alarm_timeout_event,"
                              L"rca_script_name,alarm_impact,action_script,downtime_tag,ai_instructions,"
                              L"incident_delay,incident_title,incident_description,"
                              L"incident_ai_depth,incident_ai_prompt,"
                              L"modified_by_guid,modified_by_name,modification_time,"
                              L"alarm_category_script,alarm_flap_count,alarm_flap_window "
                              L"FROM event_policy ORDER BY chain_id,rule_id");
      if (hResult != nullptr)
      {
         int count = DBGetNumRows(hResult);
         for(int i = 0; (i < count) && success; i++)
         {
            EventPolicyChain *chain = m_chains.get(DBGetFieldULong(hResult, i, 0));
            if (chain == nullptr)
            {
               nxlog_debug_tag(DEBUG_TAG, 3, L"EPP rule %u references unknown chain %u", DBGetFieldULong(hResult, i, 1), DBGetFieldULong(hResult, i, 0));
               continue;
            }
            auto rule = make_shared<EPRule>(hResult, i, chain->getName());
            success = rule->loadFromDB(hdb);
            if (success)
               chain->getRules().add(rule);
         }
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
 * Save event processing policy to database
 */
bool EventProcessingPolicy::saveToDB(const uuid& modifiedByGuid, const TCHAR* modifiedByName) const
{
   time_t modificationTime = time(nullptr);
	DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
   bool success = DBBegin(hdb);
   if (success)
   {
      success = DBQuery(hdb, L"DELETE FROM event_policy") &&
                DBQuery(hdb, L"DELETE FROM policy_time_frame_list") &&
                DBQuery(hdb, L"DELETE FROM policy_action_list") &&
                DBQuery(hdb, L"DELETE FROM policy_timer_cancellation_list") &&
                DBQuery(hdb, L"DELETE FROM policy_event_list") &&
                DBQuery(hdb, L"DELETE FROM policy_source_list") &&
                DBQuery(hdb, L"DELETE FROM policy_pstorage_actions") &&
                DBQuery(hdb, L"DELETE FROM policy_cattr_actions") &&
                DBQuery(hdb, L"DELETE FROM alarm_category_map") &&
                DBQuery(hdb, L"DELETE FROM policy_chain_call_list") &&
                DBQuery(hdb, L"DELETE FROM policy_chain_acl") &&
                DBQuery(hdb, L"DELETE FROM event_policy_chain");

      if (success)
      {
         readLock();

         // Every chain: registry row, ACL, and rules
         {
            success = (_STOP != m_chains.forEach(
               [hdb, &modifiedByGuid, modifiedByName, modificationTime, &success](const uint32_t& chainId, const shared_ptr<EventPolicyChain>& chain) -> EnumerationCallbackResult
               {
                  DB_STATEMENT hStmt = DBPrepare(hdb, L"INSERT INTO event_policy_chain (chain_id,chain_guid,name,description) VALUES (?,?,?,?)");
                  if (hStmt != nullptr)
                  {
                     DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, chain->getId());
                     DBBind(hStmt, 2, DB_SQLTYPE_VARCHAR, chain->getGuid());
                     DBBind(hStmt, 3, DB_SQLTYPE_VARCHAR, chain->getName(), DB_BIND_STATIC, 63);
                     DBBind(hStmt, 4, DB_SQLTYPE_VARCHAR, chain->getDescription(), DB_BIND_STATIC, 255);
                     success = DBExecute(hStmt);
                     DBFreeStatement(hStmt);
                  }
                  else
                  {
                     success = false;
                  }

                  const StructArray<ACL_ELEMENT>& acl = chain->getACL();
                  if (success && (acl.size() > 0))
                  {
                     hStmt = DBPrepare(hdb, L"INSERT INTO policy_chain_acl (chain_id,user_id,access_rights) VALUES (?,?,?)", acl.size() > 1);
                     if (hStmt != nullptr)
                     {
                        DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, chain->getId());
                        for(int i = 0; (i < acl.size()) && success; i++)
                        {
                           DBBind(hStmt, 2, DB_SQLTYPE_INTEGER, acl.get(i)->userId);
                           DBBind(hStmt, 3, DB_SQLTYPE_INTEGER, acl.get(i)->accessRights);
                           success = DBExecute(hStmt);
                        }
                        DBFreeStatement(hStmt);
                     }
                     else
                     {
                        success = false;
                     }
                  }

                  const SharedObjectArray<EPRule>& rules = chain->getRules();
                  for(int i = 0; (i < rules.size()) && success; i++)
                     success = rules.get(i)->saveToDB(hdb, modifiedByGuid, modifiedByName, modificationTime);

                  return success ? _CONTINUE : _STOP;
               }));
         }

         unlock();
      }

      if (success)
         DBCommit(hdb);
      else
         DBRollback(hdb);
   }
	DBConnectionPoolReleaseConnection(hdb);
	return success;
}

/**
 * Delete one chain's rows from all rule tables
 */
static bool DeleteChainRuleRows(DB_HANDLE hdb, uint32_t chainId)
{
   static const wchar_t *ruleTables[] =
   {
      L"event_policy", L"policy_source_list", L"policy_event_list", L"policy_time_frame_list",
      L"policy_action_list", L"policy_timer_cancellation_list", L"policy_pstorage_actions",
      L"policy_cattr_actions", L"alarm_category_map", L"policy_chain_call_list", nullptr
   };

   bool success = true;
   for(int i = 0; (ruleTables[i] != nullptr) && success; i++)
   {
      wchar_t query[128];
      nx_swprintf(query, 128, L"DELETE FROM %s WHERE chain_id=%u", ruleTables[i], chainId);
      success = DBQuery(hdb, query);
   }
   return success;
}

/**
 * Save rules of given chain and of other chains changed together with it (chains that lost rules moved to it) to database
 * in one transaction. Other chains, the chain registry, and chain ACLs are left intact. Chains are processed in order
 * of their IDs, so concurrent saves that change the same chains lock database rows in the same order.
 */
bool EventProcessingPolicy::saveChainsToDB(uint32_t chainId, const StructArray<EPPChainVersion>& otherChains, const uuid& modifiedByGuid, const wchar_t *modifiedByName) const
{
   IntegerArray<uint32_t> chainIds(otherChains.size() + 1);
   chainIds.add(chainId);
   for(int i = 0; i < otherChains.size(); i++)
      chainIds.add(otherChains.get(i)->chainId);
   chainIds.sortAscending();

   time_t modificationTime = time(nullptr);
   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
   bool success = DBBegin(hdb);
   if (success)
   {
      for(int i = 0; (i < chainIds.size()) && success; i++)
         success = DeleteChainRuleRows(hdb, chainIds.get(i));

      if (success)
      {
         readLock();
         for(int i = 0; (i < chainIds.size()) && success; i++)
         {
            EventPolicyChain *chain = m_chains.get(chainIds.get(i));   // Chain could be deleted by concurrent session
            if (chain != nullptr)
            {
               const SharedObjectArray<EPRule>& rules = chain->getRules();
               for(int j = 0; (j < rules.size()) && success; j++)
                  success = rules.get(j)->saveToDB(hdb, modifiedByGuid, modifiedByName, modificationTime);
            }
         }
         unlock();
      }

      if (success)
         DBCommit(hdb);
      else
         DBRollback(hdb);
   }
   DBConnectionPoolReleaseConnection(hdb);
   return success;
}

/**
 * Find rule with given GUID in a chain other than the one a rule with this GUID is being saved to. Such rule is being
 * moved between chains (rule GUID is unique within the policy), which requires edit access to the chain it is moved from.
 * Returns RCC_SUCCESS with *sourceRule set (empty pointer if there is no such rule) or RCC_ACCESS_DENIED.
 * Caller must hold policy lock.
 */
uint32_t EventProcessingPolicy::findMovedRuleSource(const uuid& guid, uint32_t targetChainId, uint32_t userId, bool globalRights, shared_ptr<EPRule> *sourceRule) const
{
   uint32_t rcc = RCC_SUCCESS;
   forEachRule(
      [&guid, targetChainId, userId, globalRights, sourceRule, &rcc](const shared_ptr<EPRule>& rule, const EventPolicyChain& chain) -> EnumerationCallbackResult
      {
         if ((chain.getId() == targetChainId) || !guid.equals(rule->getGuid()))
            return _CONTINUE;
         if (globalRights || (!chain.isMain() && (chain.getUserRights(userId) & EPP_CHAIN_ACCESS_EDIT)))
         {
            *sourceRule = rule;
         }
         else
         {
            nxlog_debug_tag(DEBUG_TAG, 4, L"Rule %s cannot be moved from chain \"%s\" [%u] to chain [%u]: user [%u] cannot edit the source chain",
               guid.toString().cstr(), chain.getName(), chain.getId(), targetChainId, userId);
            rcc = RCC_ACCESS_DENIED;
         }
         return _STOP;
      });
   return rcc;
}

/**
 * Remove given rules from the chains they are in (rules with the same GUIDs are being saved into another chain).
 * Each changed chain gets new version and is added to updatedChains. Caller must hold policy write lock.
 */
void EventProcessingPolicy::removeMovedRules(const SharedObjectArray<EPRule>& rules, StructArray<EPPChainVersion> *updatedChains)
{
   for(int i = 0; i < rules.size(); i++)
   {
      const EPRule *rule = rules.get(i);
      uint32_t chainId = rule->getChainId();
      EventPolicyChain *chain = m_chains.get(chainId);
      if ((chain == nullptr) || !chain->getRules().remove(rule))
         continue;

      nxlog_debug_tag(DEBUG_TAG, 4, L"Rule %s removed from chain \"%s\" [%u] (moved to another chain)", rule->getGuid().toString().cstr(), chain->getName(), chainId);
      bool known = false;
      for(int j = 0; (j < updatedChains->size()) && !known; j++)
         known = (updatedChains->get(j)->chainId == chainId);
      if (!known)
      {
         EPPChainVersion v = { chainId, 0 };
         updatedChains->add(v);
      }
   }

   for(int i = 0; i < updatedChains->size(); i++)
   {
      EPPChainVersion *v = updatedChains->get(i);
      EventPolicyChain *chain = m_chains.get(v->chainId);
      SharedObjectArray<EPRule>& chainRules = chain->getRules();
      for(int j = 0; j < chainRules.size(); j++)
         chainRules.get(j)->setId(static_cast<uint32_t>(j));
      chain->incrementVersion();
      v->version = chain->getVersion();
   }
}

/**
 * Fill NXCP message with conflict information
 */
void EPPConflict::fillMessage(NXCPMessage *msg, uint32_t baseId) const
{
   msg->setField(baseId, static_cast<uint16_t>(m_type));
   msg->setField(baseId + 1, m_ruleGuid);
   if (m_clientRule != nullptr)
   {
      msg->setField(baseId + 2, true);  // Has client rule
      // Client rule data starting at baseId + 3 (use a sub-range)
   }
   else
   {
      msg->setField(baseId + 2, false);
   }
   if (m_serverRule != nullptr)
   {
      msg->setField(baseId + 3, true);  // Has server rule
      msg->setField(baseId + 4, m_serverRule->getModifiedByGuid());
      msg->setField(baseId + 5, m_serverRule->getModifiedByName());
      msg->setField(baseId + 6, static_cast<uint32_t>(m_serverRule->getModificationTime()));
   }
   else
   {
      msg->setField(baseId + 3, false);
   }
}

/**
 * Create JSON representation of conflict. Type is "modify" or "delete"; "serverRule" describes the rule as it is on the
 * server and is null if the rule is deleted there (delete conflict caused by client changing a rule deleted on server).
 */
json_t *EPPConflict::toJson() const
{
   json_t *root = json_object();
   json_object_set_new(root, "type", json_string((m_type == EPP_CT_MODIFY) ? "modify" : "delete"));
   json_object_set_new(root, "ruleGuid", m_ruleGuid.toJson());
   if (m_serverRule != nullptr)
   {
      json_t *serverRule = json_object();
      json_object_set_new(serverRule, "chainId", json_integer(m_serverRule->getChainId()));
      json_object_set_new(serverRule, "version", json_integer(m_serverRule->getVersion()));
      json_object_set_new(serverRule, "modifiedByGuid", m_serverRule->getModifiedByGuid().toJson());
      json_object_set_new(serverRule, "modifiedByName", json_string_w(m_serverRule->getModifiedByName()));
      json_object_set_new(serverRule, "modificationTime", json_time_string(m_serverRule->getModificationTime()));
      json_object_set_new(root, "serverRule", serverRule);
   }
   else
   {
      json_object_set_new(root, "serverRule", json_null());
   }
   return root;
}

/**
 * Check that no rule GUID is present more than once in list of rules being saved into given chain (rule GUID is unique
 * within the policy).
 */
static bool HasUniqueRuleGuids(const SharedObjectArray<EPRule>& rules, uint32_t chainId)
{
   std::unordered_set<uuid, uuid_hash, uuid_equal> guids;
   for(int i = 0; i < rules.size(); i++)
   {
      const uuid& guid = rules.get(i)->getGuid();
      if (!guids.insert(guid).second)
      {
         nxlog_debug_tag(DEBUG_TAG, 4, L"Rule %s is present more than once in update of chain [%u]", guid.toString().cstr(), chainId);
         return false;
      }
   }
   return true;
}

/**
 * Save one chain of the event processing policy with optimistic concurrency merge. The chain registry is left intact.
 * Other chains are changed only when a new rule of the saved chain (version 0) has the GUID of a rule in another chain:
 * that is a rule moved between chains, so the rule is removed from the other chain within the same save. User needs
 * edit access to the other chain (RCC_ACCESS_DENIED otherwise), and if the client sent the version the rule had when it
 * was taken from the other chain, a different current version is reported as modify conflict. Chains that lost rules
 * get new versions, reported in updatedChains (can be nullptr if caller does not need them).
 *
 * An uploaded rule that is not marked as modified is not saved: the rule with the same GUID already in the chain is used
 * in its place, so content of such rule is not needed (if there is no such rule, it was deleted by another client and the
 * uploaded one is dropped).
 *
 * When changes of another client have to be merged, the order of rules on the server is kept and new rules are inserted
 * after the rules preceding them on the client. If reordered is set (client changed the order of existing rules), rules
 * known to the client are placed in client's order instead, and each rule added by another client stays after the rule
 * preceding it on the server.
 *
 * List with a rule GUID present more than once is rejected with RCC_INVALID_ARGUMENT.
 */
uint32_t EventProcessingPolicy::saveWithMerge(uint32_t chainId, uint32_t baseVersion, const SharedObjectArray<EPRule>& uploadedRules, bool reordered,
   uint32_t numDeletedRules, const DeletedRuleInfo *deletedRules, uint32_t userId, ObjectArray<EPPConflict> *conflicts, uint32_t *newVersion,
   StructArray<EPPChainVersion> *updatedChains)
{
   if (!HasUniqueRuleGuids(uploadedRules, chainId))
      return RCC_INVALID_ARGUMENT;

   uuid userGuid = GetUserGuidById(userId);
   wchar_t userName[MAX_USER_NAME];
   ResolveUserId(userId, userName, true);
   bool globalRights = (GetEffectiveSystemRights(userId) & SYSTEM_ACCESS_EPP) != 0;

   StructArray<EPPChainVersion> localUpdatedChains;
   if (updatedChains == nullptr)
      updatedChains = &localUpdatedChains;

   writeLock();

   EventPolicyChain *chain = m_chains.get(chainId);
   if (chain == nullptr)
   {
      unlock();
      nxlog_debug_tag(DEBUG_TAG, 4, L"saveWithMerge: unknown chain %u", chainId);
      return RCC_INVALID_ARGUMENT;
   }
   SharedObjectArray<EPRule>& serverRules = chain->getRules();
   uint32_t serverVersion = chain->getVersion();
   const wchar_t *chainName = chain->getName();

   nxlog_debug_tag(DEBUG_TAG, 6, L"saveWithMerge: chainId=%u, baseVersion=%u, serverVersion=%u, clientRules=%u, deletedRules=%u",
      chainId, baseVersion, serverVersion, static_cast<uint32_t>(uploadedRules.size()), numDeletedRules);

   // Build server rule map for GUID lookup
   std::unordered_map<uuid, shared_ptr<EPRule>, uuid_hash, uuid_equal> serverRuleMap;
   for (auto& rule : serverRules)
      serverRuleMap[rule->getGuid()] = rule;

   // Rules not modified by client are represented by rules already in the chain
   SharedObjectArray<EPRule> clientRules;
   for (size_t i = 0; i < uploadedRules.size(); i++)
   {
      const shared_ptr<EPRule>& rule = uploadedRules.getShared(i);
      auto serverIt = rule->isModified() ? serverRuleMap.end() : serverRuleMap.find(rule->getGuid());
      clientRules.add((serverIt != serverRuleMap.end()) ? serverIt->second : rule);
   }

   // Check client rules that are not in this chain on the server
   SharedObjectArray<EPRule> movedRules;   // Rules to remove from other chains
   bool mergeRequired = (baseVersion != serverVersion);
   for (size_t i = 0; i < clientRules.size(); i++)
   {
      const shared_ptr<EPRule>& rule = clientRules.getShared(i);
      if (serverRuleMap.find(rule->getGuid()) != serverRuleMap.end())
         continue;

      if (rule->getVersion() != 0)
      {
         // Client's copy of a rule that was deleted from this chain or moved to another chain after client
         // loaded it: merge handles it as rule deleted on server
         mergeRequired = true;
         continue;
      }

      shared_ptr<EPRule> sourceRule;
      uint32_t rcc = findMovedRuleSource(rule->getGuid(), chainId, userId, globalRights, &sourceRule);
      if (rcc != RCC_SUCCESS)
      {
         unlock();
         return rcc;
      }
      if (sourceRule == nullptr)
         continue;   // New rule

      if ((rule->getBaseVersion() != 0) && (rule->getBaseVersion() != sourceRule->getVersion()))
      {
         nxlog_debug_tag(DEBUG_TAG, 6, L"saveWithMerge: modify conflict for %s moved from chain [%u] (serverVer=%u, clientVer=%u)",
            rule->getGuid().toString().cstr(), sourceRule->getChainId(), sourceRule->getVersion(), rule->getBaseVersion());
         conflicts->add(new EPPConflict(EPPConflict::EPP_CT_MODIFY, rule->getGuid(), rule, sourceRule));
      }
      else
      {
         nxlog_debug_tag(DEBUG_TAG, 6, L"saveWithMerge: rule %s moved from chain [%u]", rule->getGuid().toString().cstr(), sourceRule->getChainId());
         movedRules.add(sourceRule);
      }
   }

   // Fast path: no concurrent changes
   if (!mergeRequired && conflicts->isEmpty())
   {
      nxlog_debug_tag(DEBUG_TAG, 6, L"saveWithMerge: fast path (no concurrent changes)");
      time_t modTime = time(nullptr);
      removeMovedRules(movedRules, updatedChains);
      serverRules.clear();
      for (size_t i = 0; i < clientRules.size(); i++)
      {
         shared_ptr<EPRule> rule = clientRules.getShared(i);
         rule->setChainId(chainId, chainName);
         rule->setId(static_cast<uint32_t>(i));
         if (rule->isModified())
         {
            rule->incrementVersion();
            rule->setModificationInfo(userGuid, userName, modTime);
            rule->clearModified();
         }
         serverRules.add(rule);
      }
      chain->incrementVersion();
      *newVersion = chain->getVersion();
      unlock();

      if (!saveChainsToDB(chainId, *updatedChains, userGuid, userName))
         return RCC_DB_FAILURE;
      NotifyClientSessions(NX_NOTIFY_EPP_RULES_CHANGED, chainId);
      for(int i = 0; i < updatedChains->size(); i++)
         NotifyClientSessions(NX_NOTIFY_EPP_RULES_CHANGED, updatedChains->get(i)->chainId);
      return RCC_SUCCESS;
   }

   // Slow path: concurrent changes - perform merge using server order as base
   nxlog_debug_tag(DEBUG_TAG, 6, _T("saveWithMerge: slow path (merge required), serverRules=%d"), static_cast<int>(serverRules.size()));

   // Build client rule map for lookup and collect new client rules with their predecessors
   std::unordered_map<uuid, shared_ptr<EPRule>, uuid_hash, uuid_equal> clientRuleMap;
   struct NewClientRuleInfo
   {
      shared_ptr<EPRule> rule;
      uuid predecessorGuid;
   };
   std::vector<NewClientRuleInfo> newClientRules;

   for (size_t i = 0; i < clientRules.size(); i++)
   {
      shared_ptr<EPRule> rule = clientRules.getShared(i);
      auto serverIt = serverRuleMap.find(rule->getGuid());

      // Check if this is truly a new rule: version = 0 AND GUID doesn't exist on server
      // (Client may have version 0 for a rule that was already saved if client didn't reload)
      if (rule->getVersion() == 0 && serverIt == serverRuleMap.end())
      {
         // Truly new rule - find predecessor for position
         uuid predecessorGuid;
         for (int j = static_cast<int>(i) - 1; j >= 0; j--)
         {
            // Predecessor must be an existing rule (either version > 0 or already on server)
            const EPRule *pr = clientRules.get(j);
            if (pr->getVersion() > 0 || serverRuleMap.find(pr->getGuid()) != serverRuleMap.end())
            {
               predecessorGuid = pr->getGuid();
               break;
            }
         }
         nxlog_debug_tag(DEBUG_TAG, 6, _T("saveWithMerge: new client rule %s (predecessor=%s)"),
            rule->getGuid().toString().cstr(), predecessorGuid.toString().cstr());
         newClientRules.push_back({rule, predecessorGuid});
      }
      else
      {
         clientRuleMap[rule->getGuid()] = rule;
      }
   }

   // Build deleted GUIDs set
   std::unordered_set<uuid, uuid_hash, uuid_equal> deletedGuids;
   for (uint32_t i = 0; i < numDeletedRules; i++)
      deletedGuids.insert(deletedRules[i].guid);

   std::vector<shared_ptr<EPRule>> mergedRules;

   // Process server rules in server order (preserves server's rule ordering)
   for (auto& serverRule : serverRules)
   {
      // Check if deleted by client
      if (deletedGuids.find(serverRule->getGuid()) != deletedGuids.end())
      {
         // Find deletion info to check version
         for (uint32_t j = 0; j < numDeletedRules; j++)
         {
            if (deletedRules[j].guid.equals(serverRule->getGuid()))
            {
               if (serverRule->getVersion() > deletedRules[j].version)
               {
                  // Server modified after client's version - conflict
                  nxlog_debug_tag(DEBUG_TAG, 6, _T("saveWithMerge: delete conflict for %s (serverVer=%u, clientVer=%u)"),
                     serverRule->getGuid().toString().cstr(), serverRule->getVersion(), deletedRules[j].version);
                  conflicts->add(new EPPConflict(EPPConflict::EPP_CT_DELETE, serverRule->getGuid(), shared_ptr<EPRule>(), serverRule));
               }
               else
               {
                  nxlog_debug_tag(DEBUG_TAG, 6, _T("saveWithMerge: rule %s deleted by client"), serverRule->getGuid().toString().cstr());
               }
               break;
            }
         }
         continue;  // Skip deleted rule
      }

      auto clientIt = clientRuleMap.find(serverRule->getGuid());

      if (clientIt == clientRuleMap.end())
      {
         // Client doesn't have this rule (new on server) - use server version
         nxlog_debug_tag(DEBUG_TAG, 6, _T("saveWithMerge: rule %s new on server, keeping server version"),
            serverRule->getGuid().toString().cstr());
         mergedRules.push_back(serverRule);
         continue;
      }

      auto& clientRule = clientIt->second;

      if (serverRule->getVersion() == clientRule->getVersion())
      {
         // Versions match - use client version (includes any client modifications)
         nxlog_debug_tag(DEBUG_TAG, 6, _T("saveWithMerge: rule %s versions match (%u), using client version (modified=%s)"),
            serverRule->getGuid().toString().cstr(), serverRule->getVersion(), BooleanToString(clientRule->isModified()));
         mergedRules.push_back(clientRule);
      }
      else
      {
         // Server changed this rule
         if (clientRule->isModified())
         {
            // Both modified - conflict
            nxlog_debug_tag(DEBUG_TAG, 6, _T("saveWithMerge: modify conflict for %s (serverVer=%u, clientVer=%u)"),
               serverRule->getGuid().toString().cstr(), serverRule->getVersion(), clientRule->getVersion());
            conflicts->add(new EPPConflict(EPPConflict::EPP_CT_MODIFY, clientRule->getGuid(), clientRule, serverRule));
         }
         else
         {
            // Only server modified - use server version
            nxlog_debug_tag(DEBUG_TAG, 6, _T("saveWithMerge: rule %s version mismatch (serverVer=%u, clientVer=%u), client not modified, using server version"),
               serverRule->getGuid().toString().cstr(), serverRule->getVersion(), clientRule->getVersion());
            mergedRules.push_back(serverRule);
         }
      }
      // Remove from clientRuleMap to track processed rules
      clientRuleMap.erase(clientIt);
   }

   // Check for client rules not in server (server deleted them)
   // Remaining entries in clientRuleMap are rules that server doesn't have
   for (auto& entry : clientRuleMap)
   {
      auto& clientRule = entry.second;
      // Client has this rule but server doesn't - server deleted it
      if (clientRule->isModified())
      {
         nxlog_debug_tag(DEBUG_TAG, 6, _T("saveWithMerge: delete conflict - client modified rule %s that server deleted"),
            clientRule->getGuid().toString().cstr());
         conflicts->add(new EPPConflict(EPPConflict::EPP_CT_DELETE, clientRule->getGuid(), clientRule, shared_ptr<EPRule>()));
      }
      else
      {
         // If client didn't modify, just drop it (server's delete takes precedence)
         nxlog_debug_tag(DEBUG_TAG, 6, _T("saveWithMerge: rule %s deleted on server, dropping client's unmodified copy"),
            clientRule->getGuid().toString().cstr());
      }
   }

   nxlog_debug_tag(DEBUG_TAG, 6, _T("saveWithMerge: after server rules processing, mergedRules=%d, newClientRules=%d"),
      static_cast<int>(mergedRules.size()), static_cast<int>(newClientRules.size()));

   // Insert new client rules at their correct positions based on predecessors
   std::unordered_map<uuid, shared_ptr<EPRule>, uuid_hash, uuid_equal> lastInsertedAfter;
   for (auto& info : newClientRules)
   {
      size_t insertPos = 0;
      auto lastIt = lastInsertedAfter.find(info.predecessorGuid);
      if (lastIt != lastInsertedAfter.end())
      {
         // Find the last rule we inserted after this predecessor
         for (size_t j = 0; j < mergedRules.size(); j++)
         {
            if (mergedRules[j] == lastIt->second)
            {
               insertPos = j + 1;
               break;
            }
         }
      }
      else if (!info.predecessorGuid.isNull())
      {
         // First insertion after this predecessor - find it in merged
         for (size_t j = 0; j < mergedRules.size(); j++)
         {
            if (mergedRules[j]->getGuid().equals(info.predecessorGuid))
            {
               insertPos = j + 1;
               break;
            }
         }
      }

      nxlog_debug_tag(DEBUG_TAG, 6, _T("saveWithMerge: inserting new rule %s at position %d"),
         info.rule->getGuid().toString().cstr(), static_cast<int>(insertPos));
      mergedRules.insert(mergedRules.begin() + insertPos, info.rule);
      lastInsertedAfter[info.predecessorGuid] = info.rule;
   }

   nxlog_debug_tag(DEBUG_TAG, 6, _T("saveWithMerge: merge complete, totalRules=%d, conflicts=%d"),
      static_cast<int>(mergedRules.size()), conflicts->size());

   if (conflicts->isEmpty())
   {
      nxlog_debug_tag(DEBUG_TAG, 6, _T("saveWithMerge: no conflicts, applying %d rules"), static_cast<int>(mergedRules.size()));

      if (reordered)
      {
         std::unordered_map<uuid, size_t, uuid_hash, uuid_equal> clientOrder;
         for (size_t i = 0; i < clientRules.size(); i++)
            clientOrder[clientRules.get(i)->getGuid()] = i;

         std::vector<shared_ptr<EPRule>> orderedRules;
         for (auto& rule : mergedRules)
            if (clientOrder.find(rule->getGuid()) != clientOrder.end())
               orderedRules.push_back(rule);
         std::stable_sort(orderedRules.begin(), orderedRules.end(),
            [&clientOrder](const shared_ptr<EPRule>& r1, const shared_ptr<EPRule>& r2) -> bool
            {
               return clientOrder[r1->getGuid()] < clientOrder[r2->getGuid()];
            });

         // Rules not known to client (added by another client) go after the rules preceding them on the server
         const EPRule *precedingRule = nullptr;
         for (auto& rule : mergedRules)
         {
            if (clientOrder.find(rule->getGuid()) == clientOrder.end())
            {
               size_t insertPos = 0;
               for (size_t j = 0; (j < orderedRules.size()) && (precedingRule != nullptr); j++)
               {
                  if (orderedRules[j].get() == precedingRule)
                  {
                     insertPos = j + 1;
                     break;
                  }
               }
               orderedRules.insert(orderedRules.begin() + insertPos, rule);
            }
            precedingRule = rule.get();
         }
         mergedRules = std::move(orderedRules);
      }

      time_t modTime = time(nullptr);
      removeMovedRules(movedRules, updatedChains);
      serverRules.clear();
      for (size_t i = 0; i < mergedRules.size(); i++)
      {
         auto& rule = mergedRules[i];
         rule->setChainId(chainId, chainName);
         rule->setId(static_cast<uint32_t>(i));
         nxlog_debug_tag(DEBUG_TAG, 6, _T("saveWithMerge: rule[%d] guid=%s version=%u modified=%s"),
            static_cast<int>(i), rule->getGuid().toString().cstr(), rule->getVersion(), BooleanToString(rule->isModified()));
         if (rule->isModified())
         {
            rule->incrementVersion();
            rule->setModificationInfo(userGuid, userName, modTime);
            rule->clearModified();
         }
         serverRules.add(rule);
      }
      chain->incrementVersion();
      *newVersion = chain->getVersion();
      unlock();

      nxlog_debug_tag(DEBUG_TAG, 6, _T("saveWithMerge: saving to database"));
      if (!saveChainsToDB(chainId, *updatedChains, userGuid, userName))
         return RCC_DB_FAILURE;
      nxlog_debug_tag(DEBUG_TAG, 6, _T("saveWithMerge: save successful, newVersion=%u"), *newVersion);
      NotifyClientSessions(NX_NOTIFY_EPP_RULES_CHANGED, chainId);
      for(int i = 0; i < updatedChains->size(); i++)
         NotifyClientSessions(NX_NOTIFY_EPP_RULES_CHANGED, updatedChains->get(i)->chainId);
      return RCC_SUCCESS;
   }
   else
   {
      *newVersion = serverVersion;
      unlock();
      return RCC_EPP_CONFLICT;
   }
}

/**
 * Replace all rules of given chain with the given list. If checkVersion is true, expectedVersion must match
 * the current chain version, otherwise RCC_EPP_CONFLICT is returned and the chain is left unchanged.
 * On success the new chain version is returned via newVersion and the chain is persisted to the database.
 * Every rule in the list counts as changed by this user: a rule that replaces a rule with the same GUID gets
 * the version of that rule incremented by one, so clients that save with merge detect the change.
 *
 * A rule in the list that is not in the chain yet but has the GUID of a rule in another chain is a rule moved
 * between chains: the rule is removed from the other chain within the same save. User needs edit access to
 * the other chain (RCC_ACCESS_DENIED otherwise). Chains that lost rules get new versions, reported in
 * updatedChains.
 *
 * List with a rule GUID present more than once is rejected with RCC_INVALID_ARGUMENT.
 */
uint32_t EventProcessingPolicy::replaceAllRules(uint32_t chainId, const SharedObjectArray<EPRule>& rules, bool checkVersion, uint32_t expectedVersion,
   uint32_t userId, uint32_t *newVersion, StructArray<EPPChainVersion> *updatedChains)
{
   if (!HasUniqueRuleGuids(rules, chainId))
      return RCC_INVALID_ARGUMENT;

   uuid userGuid = GetUserGuidById(userId);
   wchar_t userName[MAX_USER_NAME];
   ResolveUserId(userId, userName, true);
   bool globalRights = (GetEffectiveSystemRights(userId) & SYSTEM_ACCESS_EPP) != 0;

   writeLock();

   EventPolicyChain *chain = m_chains.get(chainId);
   if (chain == nullptr)
   {
      unlock();
      return RCC_INVALID_ARGUMENT;
   }
   SharedObjectArray<EPRule>& chainRules = chain->getRules();
   uint32_t currentVersion = chain->getVersion();
   const wchar_t *chainName = chain->getName();

   if (checkVersion && (expectedVersion != currentVersion))
   {
      *newVersion = currentVersion;
      unlock();
      return RCC_EPP_CONFLICT;
   }

   // Versions of rules that are in the chain now
   std::unordered_map<uuid, uint32_t, uuid_hash, uuid_equal> currentVersions;
   for (auto& rule : chainRules)
      currentVersions[rule->getGuid()] = rule->getVersion();

   // Find rules moved from other chains
   SharedObjectArray<EPRule> movedRules;   // Rules to remove from other chains
   for(size_t i = 0; i < rules.size(); i++)
   {
      const uuid& guid = rules.get(i)->getGuid();
      if (currentVersions.find(guid) != currentVersions.end())
         continue;

      shared_ptr<EPRule> sourceRule;
      uint32_t rcc = findMovedRuleSource(guid, chainId, userId, globalRights, &sourceRule);
      if (rcc != RCC_SUCCESS)
      {
         unlock();
         return rcc;
      }
      if (sourceRule != nullptr)
         movedRules.add(sourceRule);
   }
   removeMovedRules(movedRules, updatedChains);

   time_t modificationTime = time(nullptr);
   chainRules.clear();
   for(size_t i = 0; i < rules.size(); i++)
   {
      shared_ptr<EPRule> rule = rules.getShared(i);
      rule->setChainId(chainId, chainName);
      rule->setId(static_cast<uint32_t>(i));
      auto it = currentVersions.find(rule->getGuid());
      if (it != currentVersions.end())
         rule->setVersion(it->second + 1);
      rule->setModificationInfo(userGuid, userName, modificationTime);
      chainRules.add(rule);
   }
   chain->incrementVersion();
   *newVersion = chain->getVersion();
   unlock();

   if (!saveChainsToDB(chainId, *updatedChains, userGuid, userName))
      return RCC_DB_FAILURE;
   NotifyClientSessions(NX_NOTIFY_EPP_RULES_CHANGED, chainId);
   for(int i = 0; i < updatedChains->size(); i++)
      NotifyClientSessions(NX_NOTIFY_EPP_RULES_CHANGED, updatedChains->get(i)->chainId);
   return RCC_SUCCESS;
}

/**
 * Fill message with current rule GUIDs and versions of given chain (for client sync after save)
 */
void EventProcessingPolicy::fillRuleVersions(NXCPMessage *msg, uint32_t chainId) const
{
   readLock();
   EventPolicyChain *chain = m_chains.get(chainId);
   uint32_t count = 0;
   uint32_t fieldId = VID_RULE_VERSION_LIST_BASE;
   if (chain != nullptr)
   {
      for (auto& rule : chain->getRules())
      {
         msg->setField(fieldId++, rule->getGuid());
         msg->setField(fieldId++, rule->getVersion());
         count++;
      }
   }
   msg->setField(VID_RULE_VERSION_COUNT, count);
   unlock();
}

/**
 * Get current rule GUIDs and versions of given chain in chain order as JSON array (for client sync after save)
 */
json_t *EventProcessingPolicy::getRuleVersionsAsJson(uint32_t chainId) const
{
   json_t *versions = json_array();
   readLock();
   EventPolicyChain *chain = m_chains.get(chainId);
   if (chain != nullptr)
   {
      for (auto& rule : chain->getRules())
      {
         json_t *v = json_object();
         json_object_set_new(v, "guid", rule->getGuid().toJson());
         json_object_set_new(v, "version", json_integer(rule->getVersion()));
         json_array_append_new(versions, v);
      }
   }
   unlock();
   return versions;
}

/**
 * Call callback for every rule of every chain until it returns _STOP. Caller must hold policy lock.
 */
void EventProcessingPolicy::forEachRule(std::function<EnumerationCallbackResult (const shared_ptr<EPRule>& rule, const EventPolicyChain& chain)> callback) const
{
   m_chains.forEach(
      [&callback](const uint32_t& chainId, const shared_ptr<EventPolicyChain>& chain) -> EnumerationCallbackResult
      {
         for (auto& rule : chain->getRules())
            if (callback(rule, *chain) == _STOP)
               return _STOP;
         return _CONTINUE;
      });
}

/**
 * Count rules (in any chain) calling given chain. Caller must hold policy lock.
 */
uint32_t EventProcessingPolicy::countChainCallers(uint32_t chainId) const
{
   uint32_t count = 0;
   forEachRule(
      [chainId, &count](const shared_ptr<EPRule>& rule, const EventPolicyChain& chain) -> EnumerationCallbackResult
      {
         if (rule->isChainCalled(chainId))
            count++;
         return _CONTINUE;
      });
   return count;
}


/**
 * Find chain by GUID. Caller must hold policy lock.
 */
EventPolicyChain *EventProcessingPolicy::findChainByGuid(const uuid& guid) const
{
   EventPolicyChain *result = nullptr;
   m_chains.forEach(
      [&guid, &result](const uint32_t& chainId, const shared_ptr<EventPolicyChain>& chain) -> EnumerationCallbackResult
      {
         if (chain->getGuid().equals(guid))
         {
            result = chain.get();
            return _STOP;
         }
         return _CONTINUE;
      });
   return result;
}

/**
 * Process event through given rule list. Returns true if a matching rule requested stop of processing.
 */
bool EventProcessingPolicy::processRuleList(const SharedObjectArray<EPRule>& rules, Event *event, EventProcessingContext *context)
{
   for (auto& rule : rules)
   {
      if (rule->processEvent(event, context))
      {
         nxlog_debug_tag(DEBUG_TAG, 7, L"EPP: got \"stop processing\" flag for event " UINT64_FMT L" at rule %u in chain \"%s\"", event->getId(), rule->getId() + 1, context->chainName);
         return true;
      }
   }
   return false;
}

/**
 * Enter chain called from a matched rule. Returns true if a rule inside requested stop of processing
 * (halts the entire event's processing). The calling rule checks the active call stack before entering.
 */
bool EventProcessingPolicy::enterChain(EventPolicyChain *chain, Event *event, EventProcessingContext *context)
{
   nxlog_debug_tag(DEBUG_TAG, 7, L"EPP: event " UINT64_FMT L" entering chain \"%s\" (called from chain \"%s\")", event->getId(), chain->getName(), context->chainName);
   context->chainStack.add(chain->getId());
   const wchar_t *callerChainName = context->chainName;
   context->chainName = chain->getName();
   bool stop = processRuleList(chain->getRules(), event, context);
   context->chainName = callerChainName;
   context->chainStack.remove(context->chainStack.size() - 1);
   return stop;
}

/**
 * Pass event through policy, starting from the main chain
 */
void EventProcessingPolicy::processEvent(Event *pEvent)
{
	nxlog_debug_tag(DEBUG_TAG, 7, L"EPP: processing event " UINT64_FMT, pEvent->getId());
   readLock();
   EventPolicyChain *mainChain = m_chains.get(0);
   if (mainChain != nullptr)
   {
      EventProcessingContext context;
      context.policy = this;
      context.chainName = mainChain->getName();
      context.chainStack.add(0);
      processRuleList(mainChain->getRules(), pEvent, &context);
   }
   unlock();
}


/**
 * Get chain name by ID (empty string if the chain does not exist)
 */
String EventProcessingPolicy::getChainName(uint32_t chainId) const
{
   readLock();
   EventPolicyChain *chain = m_chains.get(chainId);
   String name((chain != nullptr) ? chain->getName() : L"");
   unlock();
   return name;
}

/**
 * Check if chain with given ID exists
 */
bool EventProcessingPolicy::chainExists(uint32_t chainId) const
{
   readLock();
   bool exists = (m_chains.get(chainId) != nullptr);
   unlock();
   return exists;
}



/**
 * Rights of given user on given chain, taking the global EPP right into account: a user with
 * the global right has read and edit on every chain, others have what the chain ACL grants.
 * The main chain has no ACL, so without the global right it is not accessible at all.
 */
uint32_t EventProcessingPolicy::getUserRightsOnChain(uint32_t chainId, uint32_t userId) const
{
   bool globalRights = (GetEffectiveSystemRights(userId) & SYSTEM_ACCESS_EPP) != 0;
   readLock();
   EventPolicyChain *chain = m_chains.get(chainId);
   uint32_t rights = 0;
   if (chain != nullptr)
      rights = globalRights ? (EPP_CHAIN_ACCESS_READ | EPP_CHAIN_ACCESS_EDIT) : (chain->isMain() ? 0 : chain->getUserRights(userId));
   unlock();
   return rights;
}

/**
 * Check if user can read at least one chain
 */
bool EventProcessingPolicy::hasAnyChainAccess(uint32_t userId) const
{
   if (GetEffectiveSystemRights(userId) & SYSTEM_ACCESS_EPP)
      return true;
   bool found = false;
   readLock();
   m_chains.forEach(
      [userId, &found](const uint32_t& chainId, const shared_ptr<EventPolicyChain>& chain) -> EnumerationCallbackResult
      {
         if ((chainId != 0) && (chain->getUserRights(userId) & EPP_CHAIN_ACCESS_READ))
         {
            found = true;
            return _STOP;
         }
         return _CONTINUE;
      });
   unlock();
   return found;
}

/**
 * Check if user may save rules of given chain. Returns RCC_INVALID_ARGUMENT for unknown chain,
 * RCC_ACCESS_DENIED without edit rights (the main chain requires the global EPP right).
 */
uint32_t EventProcessingPolicy::checkChainEditAccess(uint32_t chainId, uint32_t userId) const
{
   if (!chainExists(chainId))
      return RCC_INVALID_ARGUMENT;
   return (getUserRightsOnChain(chainId, userId) & EPP_CHAIN_ACCESS_EDIT) ? RCC_SUCCESS : RCC_ACCESS_DENIED;
}

/**
 * Check chain calls of rules about to be saved: every call must target an existing chain
 * (RCC_INVALID_ARGUMENT otherwise), and a user without the global EPP right may only call
 * chains they can read (RCC_ACCESS_DENIED otherwise).
 */
uint32_t EventProcessingPolicy::checkChainCallAccess(const SharedObjectArray<EPRule>& rules, uint32_t userId) const
{
   bool globalRights = (GetEffectiveSystemRights(userId) & SYSTEM_ACCESS_EPP) != 0;
   for (int i = 0; i < rules.size(); i++)
   {
      const EPRule *rule = rules.get(i);
      for (int j = 0; j < rule->getChainCallCount(); j++)
      {
         uint32_t targetId = rule->getChainCall(j);
         if (!chainExists(targetId))
         {
            nxlog_debug_tag(DEBUG_TAG, 4, L"Rule %s calls unknown chain [%u]", rule->getGuid().toString().cstr(), targetId);
            return RCC_INVALID_ARGUMENT;
         }
         if (!globalRights && !(getUserRightsOnChain(targetId, userId) & EPP_CHAIN_ACCESS_READ))
         {
            nxlog_debug_tag(DEBUG_TAG, 4, L"Rule %s calls chain [%u] which user [%u] cannot read", rule->getGuid().toString().cstr(), targetId, userId);
            return RCC_ACCESS_DENIED;
         }
      }
   }
   return RCC_SUCCESS;
}



/**
 * Fill chain registry response: every chain the user can read (stride 10 per entry: id, GUID, name,
 * description, version, effective rights, rule count, caller count) and, for callers with the global
 * EPP right, the chain access control lists. Returns RCC_ACCESS_DENIED if no chain is readable.
 */
uint32_t EventProcessingPolicy::fillChainRegistry(NXCPMessage *response, uint32_t userId, bool globalRights) const
{
   readLock();
   uint32_t chainCount = 0;
   uint32_t fieldId = VID_CHAIN_LIST_BASE;
   m_chains.forEach(
      [this, response, &chainCount, &fieldId, userId, globalRights](const uint32_t& chainId, const shared_ptr<EventPolicyChain>& chain) -> EnumerationCallbackResult
      {
         uint32_t rights = globalRights ? (EPP_CHAIN_ACCESS_READ | EPP_CHAIN_ACCESS_EDIT) : chain->getUserRights(userId);
         if (!(rights & EPP_CHAIN_ACCESS_READ))
            return _CONTINUE;
         response->setField(fieldId, chain->getId());
         response->setField(fieldId + 1, chain->getGuid());
         response->setField(fieldId + 2, chain->getName());
         response->setField(fieldId + 3, CHECK_NULL_EX(chain->getDescription()));
         response->setField(fieldId + 4, chain->getVersion());
         response->setField(fieldId + 5, rights);
         response->setField(fieldId + 6, static_cast<uint32_t>(chain->getRules().size()));
         response->setField(fieldId + 7, countChainCallers(chain->getId()));
         fieldId += 10;
         chainCount++;
         return _CONTINUE;
      });
   response->setField(VID_NUM_CHAINS, chainCount);

   // Chain ACLs (for the chain management UI) - only for callers with the global EPP right
   if (globalRights)
   {
      uint32_t aclCount = 0;
      uint32_t aclFieldId = VID_CHAIN_ACL_LIST_BASE;
      m_chains.forEach(
         [response, &aclCount, &aclFieldId](const uint32_t& chainId, const shared_ptr<EventPolicyChain>& chain) -> EnumerationCallbackResult
         {
            const StructArray<ACL_ELEMENT>& acl = chain->getACL();
            for(int i = 0; i < acl.size(); i++)
            {
               response->setField(aclFieldId++, chain->getId());
               response->setField(aclFieldId++, acl.get(i)->userId);
               response->setField(aclFieldId++, acl.get(i)->accessRights);
               aclCount++;
            }
            return _CONTINUE;
         });
      response->setField(VID_CHAIN_ACL_COUNT, aclCount);
   }
   unlock();
   return (chainCount > 0) ? RCC_SUCCESS : RCC_ACCESS_DENIED;
}

/**
 * Fill single chain load response header: the chain's version and rule count plus its registry entry
 * and ACL. The main chain is readable only with the global EPP right; other chains also with chain-level Read.
 */
uint32_t EventProcessingPolicy::fillChainLoadResponse(NXCPMessage *response, uint32_t chainId, uint32_t userId, bool globalRights) const
{
   uint32_t rcc;
   readLock();
   EventPolicyChain *chain = m_chains.get(chainId);
   if (chain == nullptr)
   {
      rcc = RCC_INVALID_ARGUMENT;
   }
   else if (globalRights || (!chain->isMain() && (chain->getUserRights(userId) & EPP_CHAIN_ACCESS_READ)))
   {
      response->setField(VID_EPP_VERSION, chain->getVersion());
      response->setField(VID_NUM_RULES, static_cast<uint32_t>(chain->getRules().size()));

      // Registry entry of this chain, in the same layout as in the registry response
      response->setField(VID_NUM_CHAINS, static_cast<uint32_t>(1));
      response->setField(VID_CHAIN_LIST_BASE, chain->getId());
      response->setField(VID_CHAIN_LIST_BASE + 1, chain->getGuid());
      response->setField(VID_CHAIN_LIST_BASE + 2, chain->getName());
      response->setField(VID_CHAIN_LIST_BASE + 3, CHECK_NULL_EX(chain->getDescription()));
      response->setField(VID_CHAIN_LIST_BASE + 4, chain->getVersion());
      response->setField(VID_CHAIN_LIST_BASE + 5, globalRights ? (EPP_CHAIN_ACCESS_READ | EPP_CHAIN_ACCESS_EDIT) : chain->getUserRights(userId));
      response->setField(VID_CHAIN_LIST_BASE + 6, static_cast<uint32_t>(chain->getRules().size()));
      response->setField(VID_CHAIN_LIST_BASE + 7, countChainCallers(chainId));
      if (globalRights)
      {
         const StructArray<ACL_ELEMENT>& acl = chain->getACL();
         uint32_t aclFieldId = VID_CHAIN_ACL_LIST_BASE;
         for(int i = 0; i < acl.size(); i++)
         {
            response->setField(aclFieldId++, chain->getId());
            response->setField(aclFieldId++, acl.get(i)->userId);
            response->setField(aclFieldId++, acl.get(i)->accessRights);
         }
         response->setField(VID_CHAIN_ACL_COUNT, static_cast<uint32_t>(acl.size()));
      }
      rcc = RCC_SUCCESS;
   }
   else
   {
      rcc = RCC_ACCESS_DENIED;
   }
   unlock();
   return rcc;
}

/**
 * Send rules of one chain to client. Must follow a successful fillChainLoadResponse for the same
 * chain so the rule stream matches the announced count.
 */
void EventProcessingPolicy::sendChainRules(ClientSession *session, uint32_t requestId, uint32_t chainId) const
{
   NXCPMessage msg(CMD_EPP_RECORD, requestId);
   readLock();
   EventPolicyChain *chain = m_chains.get(chainId);
   if (chain != nullptr)
   {
      for (auto& rule : chain->getRules())
      {
         rule->fillMessage(&msg);
         session->sendMessage(msg);
         msg.deleteAllFields();
      }
   }
   unlock();
}




/**
 * Insert chain ACL rows
 */
static bool InsertChainACL(DB_HANDLE hdb, uint32_t chainId, const StructArray<ACL_ELEMENT>& acl)
{
   if (acl.size() == 0)
      return true;

   bool success = false;
   DB_STATEMENT hStmt = DBPrepare(hdb, L"INSERT INTO policy_chain_acl (chain_id,user_id,access_rights) VALUES (?,?,?)", acl.size() > 1);
   if (hStmt != nullptr)
   {
      success = true;
      DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, chainId);
      for(int i = 0; (i < acl.size()) && success; i++)
      {
         DBBind(hStmt, 2, DB_SQLTYPE_INTEGER, acl.get(i)->userId);
         DBBind(hStmt, 3, DB_SQLTYPE_INTEGER, acl.get(i)->accessRights);
         success = DBExecute(hStmt);
      }
      DBFreeStatement(hStmt);
   }
   return success;
}

/**
 * Create new sub-chain. On success chainId and chainGuid receive the new chain's identity.
 */
uint32_t EventProcessingPolicy::createChain(const wchar_t *name, const wchar_t *description, const StructArray<ACL_ELEMENT>& acl, uint32_t *chainId, uuid *chainGuid)
{
   if ((name == nullptr) || (*name == 0))
      return RCC_INVALID_ARGUMENT;

   // Database work runs without the policy lock so event processing is not stalled;
   // two concurrent creates may allocate the same ID, the second then fails on the primary key
   writeLock();
   uint32_t id = 1;
   m_chains.forEach(
      [&id](const uint32_t& existingId, const shared_ptr<EventPolicyChain>& chain) -> EnumerationCallbackResult
      {
         if (existingId >= id)
            id = existingId + 1;
         return _CONTINUE;
      });
   unlock();

   auto chain = make_shared<EventPolicyChain>(id, name, description);
   for(int i = 0; i < acl.size(); i++)
      chain->addAccessElement(acl.get(i)->userId, acl.get(i)->accessRights);

   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
   bool success = DBBegin(hdb);
   if (success)
   {
      DB_STATEMENT hStmt = DBPrepare(hdb, L"INSERT INTO event_policy_chain (chain_id,chain_guid,name,description) VALUES (?,?,?,?)");
      if (hStmt != nullptr)
      {
         DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, id);
         DBBind(hStmt, 2, DB_SQLTYPE_VARCHAR, chain->getGuid());
         DBBind(hStmt, 3, DB_SQLTYPE_VARCHAR, chain->getName(), DB_BIND_STATIC, 63);
         DBBind(hStmt, 4, DB_SQLTYPE_VARCHAR, chain->getDescription(), DB_BIND_STATIC, 255);
         success = DBExecute(hStmt);
         DBFreeStatement(hStmt);
      }
      else
      {
         success = false;
      }

      if (success)
         success = InsertChainACL(hdb, id, chain->getACL());

      if (success)
         DBCommit(hdb);
      else
         DBRollback(hdb);
   }
   DBConnectionPoolReleaseConnection(hdb);
   if (!success)
      return RCC_DB_FAILURE;

   writeLock();
   m_chains.set(id, chain);
   unlock();
   *chainId = id;
   *chainGuid = chain->getGuid();
   nxlog_debug_tag(DEBUG_TAG, 4, L"EPP chain \"%s\" [%u] created", name, id);
   NotifyClientSessions(NX_NOTIFY_EPP_CHAIN_UPDATED, id);
   return RCC_SUCCESS;
}

/**
 * Remove deleted user or group from access control lists of all chains
 */
void EventProcessingPolicy::dropUserAccess(uint32_t userId)
{
   IntegerArray<uint32_t> updatedChains;
   writeLock();
   m_chains.forEach(
      [userId, &updatedChains](const uint32_t& chainId, const shared_ptr<EventPolicyChain>& chain) -> EnumerationCallbackResult
      {
         if (chain->removeAccessElement(userId))
         {
            nxlog_debug_tag(DEBUG_TAG, 4, L"User [%u] removed from ACL of EPP chain \"%s\" [%u]", userId, chain->getName(), chainId);
            updatedChains.add(chainId);
         }
         return _CONTINUE;
      });
   unlock();

   // In-memory lists are updated first so that concurrent policy save cannot re-insert removed element
   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
   ExecuteQueryOnObject(hdb, userId, L"DELETE FROM policy_chain_acl WHERE user_id=?");
   DBConnectionPoolReleaseConnection(hdb);

   for(int i = 0; i < updatedChains.size(); i++)
      NotifyClientSessions(NX_NOTIFY_EPP_CHAIN_UPDATED, updatedChains.get(i));
}

/**
 * Modify chain name and description and optionally replace its ACL (acl == nullptr keeps the current one)
 */
uint32_t EventProcessingPolicy::modifyChain(uint32_t chainId, const wchar_t *name, const wchar_t *description, const StructArray<ACL_ELEMENT> *acl)
{
   if ((chainId == 0) || (name == nullptr) || (*name == 0))
      return RCC_INVALID_ARGUMENT;   // Main chain has fixed name and no access control list

   readLock();
   bool exists = (m_chains.get(chainId) != nullptr);
   unlock();
   if (!exists)
      return RCC_INVALID_ARGUMENT;

   // Database work runs without the policy lock so event processing is not stalled
   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
   bool success = DBBegin(hdb);
   if (success)
   {
      DB_STATEMENT hStmt = DBPrepare(hdb, L"UPDATE event_policy_chain SET name=?,description=? WHERE chain_id=?");
      if (hStmt != nullptr)
      {
         DBBind(hStmt, 1, DB_SQLTYPE_VARCHAR, name, DB_BIND_STATIC, 63);
         DBBind(hStmt, 2, DB_SQLTYPE_VARCHAR, description, DB_BIND_STATIC, 255);
         DBBind(hStmt, 3, DB_SQLTYPE_INTEGER, chainId);
         success = DBExecute(hStmt);
         DBFreeStatement(hStmt);
      }
      else
      {
         success = false;
      }

      if (success && (acl != nullptr))
      {
         wchar_t query[128];
         nx_swprintf(query, 128, L"DELETE FROM policy_chain_acl WHERE chain_id=%u", chainId);
         success = DBQuery(hdb, query) && InsertChainACL(hdb, chainId, *acl);
      }

      if (success)
         DBCommit(hdb);
      else
         DBRollback(hdb);
   }
   DBConnectionPoolReleaseConnection(hdb);
   if (!success)
      return RCC_DB_FAILURE;

   writeLock();
   EventPolicyChain *chain = m_chains.get(chainId);   // Chain could be deleted by concurrent session
   if (chain != nullptr)
   {
      chain->setName(name);
      chain->setDescription(description);
      if (acl != nullptr)
         chain->replaceACL(*acl);
      for (auto& rule : chain->getRules())
         rule->setChainId(chainId, name);
      nxlog_debug_tag(DEBUG_TAG, 4, L"EPP chain \"%s\" [%u] modified", name, chainId);
   }
   unlock();
   NotifyClientSessions(NX_NOTIFY_EPP_CHAIN_UPDATED, chainId);
   return RCC_SUCCESS;
}

/**
 * Call callback for each rule (in any chain) calling given chain. Returns false if there is no such chain.
 */
bool EventProcessingPolicy::enumerateChainCallers(uint32_t chainId, std::function<void (const EPRule& rule, uint32_t ownerId)> callback) const
{
   readLock();
   bool found = (m_chains.get(chainId) != nullptr);
   if (found)
   {
      forEachRule(
         [chainId, &callback](const shared_ptr<EPRule>& rule, const EventPolicyChain& chain) -> EnumerationCallbackResult
         {
            if (rule->isChainCalled(chainId))
               callback(*rule, chain.getId());
            return _CONTINUE;
         });
   }
   unlock();
   return found;
}


/**
 * Fill message with rules calling given chain (for confirmation before chain deletion).
 * Stride 10 per entry: rule GUID, owning chain ID, rule number, rule comments.
 */
uint32_t EventProcessingPolicy::fillChainCallers(NXCPMessage *msg, uint32_t chainId) const
{
   uint32_t count = 0;
   uint32_t fieldId = VID_CHAIN_CALL_LIST_BASE;
   bool found = enumerateChainCallers(chainId,
      [msg, &count, &fieldId](const EPRule& rule, uint32_t ownerId)
      {
         msg->setField(fieldId, rule.getGuid());
         msg->setField(fieldId + 1, ownerId);
         msg->setField(fieldId + 2, rule.getId() + 1);
         msg->setField(fieldId + 3, CHECK_NULL_EX(rule.getComments()));
         fieldId += 10;
         count++;
      });
   if (!found)
      return RCC_INVALID_ARGUMENT;
   msg->setField(VID_CHAIN_CALL_COUNT, count);
   return RCC_SUCCESS;
}


/**
 * Get rules calling given chain as JSON array (nullptr if no such chain)
 */
json_t *EventProcessingPolicy::getChainCallersAsJson(uint32_t chainId) const
{
   json_t *callers = json_array();
   bool found = enumerateChainCallers(chainId,
      [callers](const EPRule& rule, uint32_t ownerId)
      {
         json_t *c = json_object();
         json_object_set_new(c, "ruleGuid", rule.getGuid().toJson());
         json_object_set_new(c, "chainId", json_integer(ownerId));
         json_object_set_new(c, "ruleNumber", json_integer(rule.getId() + 1));
         json_object_set_new(c, "comments", json_string_w(CHECK_NULL_EX(rule.getComments())));
         json_array_append_new(callers, c);
      });
   if (!found)
   {
      json_decref(callers);
      return nullptr;
   }
   return callers;
}


/**
 * Delete sub-chain and all its rules. Calls to the deleted chain are removed from all other rules;
 * chains whose rules lost a call get a new version, reported in updatedChains.
 */
uint32_t EventProcessingPolicy::deleteChain(uint32_t chainId, StructArray<EPPChainVersion> *updatedChains)
{
   if (chainId == 0)
      return RCC_INVALID_ARGUMENT;   // Main chain cannot be deleted

   if (!chainExists(chainId))
      return RCC_INVALID_ARGUMENT;

   // Database work runs without the policy lock so event processing is not stalled
   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
   bool success = DBBegin(hdb);
   if (success)
   {
      success = DeleteChainRuleRows(hdb, chainId);
      static const wchar_t *queries[] =
      {
         L"DELETE FROM policy_chain_acl WHERE chain_id=%u",
         L"DELETE FROM event_policy_chain WHERE chain_id=%u",
         L"DELETE FROM policy_chain_call_list WHERE target_chain_id=%u",
         nullptr
      };
      for(int i = 0; (queries[i] != nullptr) && success; i++)
      {
         wchar_t query[128];
         nx_swprintf(query, 128, queries[i], chainId);
         success = DBQuery(hdb, query);
      }

      if (success)
         DBCommit(hdb);
      else
         DBRollback(hdb);
   }
   DBConnectionPoolReleaseConnection(hdb);
   if (!success)
      return RCC_DB_FAILURE;

   writeLock();
   m_chains.remove(chainId);
   m_chains.forEach(
      [chainId, updatedChains](const uint32_t& id, const shared_ptr<EventPolicyChain>& c) -> EnumerationCallbackResult
      {
         bool changed = false;
         for (auto& rule : c->getRules())
            if (rule->removeChainCall(chainId))
               changed = true;
         if (changed)
         {
            c->incrementVersion();
            EPPChainVersion v = { id, c->getVersion() };
            updatedChains->add(v);
         }
         return _CONTINUE;
      });
   unlock();

   nxlog_debug_tag(DEBUG_TAG, 4, L"EPP chain [%u] deleted, calls removed from rules in %d chain(s)", chainId, updatedChains->size());
   NotifyClientSessions(NX_NOTIFY_EPP_CHAIN_DELETED, chainId);
   for(int i = 0; i < updatedChains->size(); i++)
      NotifyClientSessions(NX_NOTIFY_EPP_RULES_CHANGED, updatedChains->get(i)->chainId);
   return RCC_SUCCESS;
}

/**
 * Validate event policy configuration
 */
void EventProcessingPolicy::validateConfig() const
{
   readLock();
   forEachRule(
      [](const shared_ptr<EPRule>& rule, const EventPolicyChain& chain) -> EnumerationCallbackResult
      {
         rule->validateConfig();
         return _CONTINUE;
      });
   unlock();
}


/**
 * Check if given action is used in policy
 */
bool EventProcessingPolicy::isActionInUse(uint32_t actionId) const
{
   bool result = false;
   readLock();
   forEachRule(
      [actionId, &result](const shared_ptr<EPRule>& rule, const EventPolicyChain& chain) -> EnumerationCallbackResult
      {
         result = rule->isActionInUse(actionId);
         return result ? _STOP : _CONTINUE;
      });
   unlock();
   return result;
}


/**
 * Check if given category is used in policy
 */
bool EventProcessingPolicy::isCategoryInUse(uint32_t categoryId) const
{
   bool result = false;
   readLock();
   forEachRule(
      [categoryId, &result](const shared_ptr<EPRule>& rule, const EventPolicyChain& chain) -> EnumerationCallbackResult
      {
         result = rule->isCategoryInUse(categoryId);
         return result ? _STOP : _CONTINUE;
      });
   unlock();
   return result;
}


/**
 * Find rule by GUID in any chain. Caller must hold policy lock.
 */
shared_ptr<EPRule> EventProcessingPolicy::findRuleByGuid(const uuid& guid) const
{
   shared_ptr<EPRule> result;
   forEachRule(
      [&guid, &result](const shared_ptr<EPRule>& rule, const EventPolicyChain& chain) -> EnumerationCallbackResult
      {
         if (!guid.equals(rule->getGuid()))
            return _CONTINUE;
         result = rule;
         return _STOP;
      });
   return result;
}


/**
 * Get rule details as JSON
 */
json_t *EventProcessingPolicy::getRuleDetails(const uuid& ruleId) const
{
   json_t *details = nullptr;
   readLock();
   shared_ptr<EPRule> rule = findRuleByGuid(ruleId);
   if (rule != nullptr)
   {
      details = rule->toJson(true);
      json_object_set_new(details, "chainName", json_string_w(rule->getChainName()));
      json_t *calledChains = json_array();
      for(int i = 0; i < rule->getChainCallCount(); i++)
      {
         EventPolicyChain *chain = m_chains.get(rule->getChainCall(i));
         json_array_append_new(calledChains, json_string_w((chain != nullptr) ? chain->getName() : L"(unknown chain)"));
      }
      json_object_set_new(details, "calledChains", calledChains);
   }
   unlock();
   return details;
}

/**
 * Get single rule serialized to JSON (canonical form, as produced by EPRule::toJson()).
 * Returns nullptr if rule with given GUID does not exist.
 */
/**
 * Rule JSON for given user. Returns nullptr and sets *rcc to RCC_INVALID_ARGUMENT for unknown rule
 * or RCC_ACCESS_DENIED when the user cannot read the chain the rule belongs to.
 */
json_t *EventProcessingPolicy::getRuleAsJson(const uuid& guid, uint32_t userId, uint32_t *rcc) const
{
   bool globalRights = (GetEffectiveSystemRights(userId) & SYSTEM_ACCESS_EPP) != 0;
   json_t *result = nullptr;
   readLock();
   shared_ptr<EPRule> rule = findRuleByGuid(guid);
   if (rule == nullptr)
   {
      *rcc = RCC_INVALID_ARGUMENT;
   }
   else
   {
      EventPolicyChain *chain = m_chains.get(rule->getChainId());
      if (globalRights || ((chain != nullptr) && !chain->isMain() && (chain->getUserRights(userId) & EPP_CHAIN_ACCESS_READ)))
      {
         result = rule->toJson();
         *rcc = RCC_SUCCESS;
      }
      else
      {
         *rcc = RCC_ACCESS_DENIED;
      }
   }
   unlock();
   return result;
}

/**
 * Export rule to JSON. Chains are referenced by GUID in export records (the owning chain in "chain",
 * omitted for the main chain; called chains in "chainCalls") because numeric chain IDs are local to a server.
 */
json_t *EventProcessingPolicy::exportRule(const uuid& guid) const
{
   json_t *ruleJson = nullptr;
   readLock();
   forEachRule(
      [this, &guid, &ruleJson](const shared_ptr<EPRule>& rule, const EventPolicyChain& chain) -> EnumerationCallbackResult
      {
         if (!guid.equals(rule->getGuid()))
            return _CONTINUE;
         ruleJson = rule->createExportRecord();
         if (!chain.isMain())
            json_object_set_new(ruleJson, "chain", chain.getGuid().toJson());
         json_t *chainCalls = json_array();
         for(int i = 0; i < rule->getChainCallCount(); i++)
         {
            EventPolicyChain *target = m_chains.get(rule->getChainCall(i));
            if (target != nullptr)
               json_array_append_new(chainCalls, target->getGuid().toJson());
         }
         json_object_set_new(ruleJson, "chainCalls", chainCalls);
         return _STOP;
      });
   unlock();
   return ruleJson;
}


/**
 * Export rules ordering to JSON (all chains; relative order within each chain is what matters on import)
 */
json_t *EventProcessingPolicy::exportRuleOrdering() const
{
   json_t *ordering = json_array();
   readLock();
   forEachRule(
      [ordering](const shared_ptr<EPRule>& rule, const EventPolicyChain& chain) -> EnumerationCallbackResult
      {
         json_array_append_new(ordering, json_string_t(rule->getGuid().toString()));
         return _CONTINUE;
      });
   unlock();
   return ordering;
}


/**
 * Export registry entries for all chains referenced by given exported rules (as owner or call target)
 */
json_t *EventProcessingPolicy::exportChains(json_t *rulesArray) const
{
   json_t *chains = json_array();

   std::unordered_set<uuid, uuid_hash, uuid_equal> referencedChains;
   size_t index;
   json_t *rule;
   json_array_foreach(rulesArray, index, rule)
   {
      uuid chainGuid = json_object_get_uuid(rule, "chain");
      if (!chainGuid.isNull())
         referencedChains.insert(chainGuid);
      json_t *chainCalls = json_object_get(rule, "chainCalls");
      if (json_is_array(chainCalls))
      {
         size_t callIndex;
         json_t *callItem;
         json_array_foreach(chainCalls, callIndex, callItem)
         {
            if (json_is_string(callItem))
            {
               uuid targetGuid = uuid::parse(String(json_string_value(callItem), "utf8"));
               if (!targetGuid.isNull())
                  referencedChains.insert(targetGuid);
            }
         }
      }
   }

   readLock();
   for(const uuid& chainGuid : referencedChains)
   {
      EventPolicyChain *chain = findChainByGuid(chainGuid);
      if (chain != nullptr)
      {
         json_t *entry = json_object();
         json_object_set_new(entry, "guid", chain->getGuid().toJson());
         json_object_set_new(entry, "name", json_string_w(chain->getName()));
         json_object_set_new(entry, "description", json_string_w(CHECK_NULL_EX(chain->getDescription())));
         json_array_append_new(chains, entry);
      }
   }
   unlock();
   return chains;
}

/**
 * Find chain ID by GUID (-1 if no such chain)
 */
int32_t EventProcessingPolicy::findChainIdByGuid(const uuid& guid) const
{
   readLock();
   EventPolicyChain *chain = findChainByGuid(guid);
   int32_t chainId = (chain != nullptr) ? static_cast<int32_t>(chain->getId()) : -1;
   unlock();
   return chainId;
}

/**
 * Import chain: return existing chain's id if a chain with given GUID exists (updating its name and
 * description when overwrite is set), otherwise create it. Changes are persisted by the policy save
 * that concludes the import.
 */
uint32_t EventProcessingPolicy::importChain(const uuid& guid, const wchar_t *name, const wchar_t *description, bool overwrite)
{
   writeLock();
   EventPolicyChain *chain = findChainByGuid(guid);
   if (chain != nullptr)
   {
      uint32_t chainId = chain->getId();
      if (overwrite)
      {
         chain->setName(name);
         chain->setDescription(description);
         for (auto& rule : chain->getRules())
            rule->setChainId(chainId, name);
      }
      unlock();
      return chainId;
   }

   uint32_t id = 1;
   m_chains.forEach(
      [&id](const uint32_t& existingId, const shared_ptr<EventPolicyChain>& c) -> EnumerationCallbackResult
      {
         if (existingId >= id)
            id = existingId + 1;
         return _CONTINUE;
      });
   m_chains.set(id, make_shared<EventPolicyChain>(id, guid, name, description));
   nxlog_debug_tag(DEBUG_TAG, 4, L"EPP chain \"%s\" [%u] created on import", name, id);
   unlock();
   return id;
}

/**
 * Finds rule index by guid within given rule list and adds index shift if found
 */
static int FindRuleIndexByGuid(const SharedObjectArray<EPRule>& rules, const uuid& guid, int shift = 0)
{
   for (size_t i = 0; i < rules.size(); i++)
   {
      if (guid.equals(rules.get(i)->getGuid()))
         return static_cast<int>(i) + shift;
   }
   return -1;
}

/**
 * Import rule into the chain set by its chain id. An existing rule with the same GUID is left as is unless overwrite
 * is set. Rule GUID is unique within the policy, so an existing rule in another chain is treated the same way: it is
 * left where it is, or, if overwrite is set, removed from that chain (the rule is moved to the chain set in imported
 * rule). IDs of changed chains are added to changedChains.
 */
void EventProcessingPolicy::importRule(EPRule *rule, bool overwrite, ObjectArray<uuid> *ruleOrdering, std::set<uint32_t> *changedChains)
{
   writeLock();

   // Wrap in shared_ptr for ownership management
   auto rulePtr = shared_ptr<EPRule>(rule);

   EventPolicyChain *chain = m_chains.get(rule->getChainId());
   if (chain == nullptr)
   {
      nxlog_debug_tag(DEBUG_TAG, 3, L"EPP rule %s import: unknown chain %u, importing into main chain",
            rule->getGuid().toString().cstr(), rule->getChainId());
      chain = m_chains.get(0);
      rulePtr->setChainId(0, chain->getName());
   }
   SharedObjectArray<EPRule>& rules = chain->getRules();

   // Find rule with same GUID and replace it if found
   int ruleIndex = FindRuleIndexByGuid(rules, rule->getGuid());
   if (ruleIndex != -1)
   {
      if (!overwrite)
      {
         unlock();
         return;   // shared_ptr deletes the rule when it goes out of scope
      }
      rulePtr->setId(ruleIndex);
      rules.replace(ruleIndex, rulePtr);
   }
   else // insert new rule
   {
      shared_ptr<EPRule> sourceRule;
      findMovedRuleSource(rule->getGuid(), chain->getId(), 0, true, &sourceRule);
      if (sourceRule != nullptr)
      {
         if (!overwrite)
         {
            unlock();
            return;
         }
         SharedObjectArray<EPRule> movedRules;
         movedRules.add(sourceRule);
         StructArray<EPPChainVersion> updatedChains;
         removeMovedRules(movedRules, &updatedChains);
         for(int i = 0; i < updatedChains.size(); i++)
            changedChains->insert(updatedChains.get(i)->chainId);
      }

      if (ruleOrdering != nullptr)
      {
         int newRulePrevIndex = -1;
         for (int i = 0; i < ruleOrdering->size(); i++)
         {
            if (ruleOrdering->get(i)->equals(rule->getGuid()))
            {
               newRulePrevIndex = i;
               break;
            }
         }

         if (newRulePrevIndex != -1)
         {
            // Find rule before this rule
            if (newRulePrevIndex > 0)
               ruleIndex = FindRuleIndexByGuid(rules, *ruleOrdering->get(newRulePrevIndex - 1), 1);

            // If rule after this rule if before not found
            if (ruleIndex == -1 && (newRulePrevIndex + 1) < ruleOrdering->size())
               ruleIndex = FindRuleIndexByGuid(rules, *ruleOrdering->get(newRulePrevIndex + 1));

            // Check if any rule before this rule already exist if before not found
            for (int i = newRulePrevIndex - 2; ruleIndex == -1 && i >= 0; i--)
               ruleIndex = FindRuleIndexByGuid(rules, *ruleOrdering->get(i), 1);

            // Check if any rule after this rule already exist if before not found
            for (int i = newRulePrevIndex + 2; ruleIndex == -1 && i < ruleOrdering->size(); i++)
               ruleIndex = FindRuleIndexByGuid(rules, *ruleOrdering->get(i));
         }
      }

      if (ruleIndex == -1) // Add new rule at the end
      {
         rulePtr->setId(static_cast<uint32_t>(rules.size()));
         rules.add(rulePtr);
      }
      else
      {
         rulePtr->setId(ruleIndex);
         rules.insert(ruleIndex, rulePtr);
         for (size_t i = ruleIndex + 1; i < rules.size(); i++)
            rules.get(i)->setId(static_cast<uint32_t>(i));
      }
   }

   chain->incrementVersion();
   changedChains->insert(chain->getId());
   unlock();
}

/**
 * Create JSON representation: every chain with its rules, the main chain first
 */
json_t *EventProcessingPolicy::toJson() const
{
   json_t *chainsJson = json_array();
   readLock();
   EventPolicyChain *mainChain = m_chains.get(0);
   if (mainChain != nullptr)
      json_array_append_new(chainsJson, mainChain->toJson(true, countChainCallers(0)));
   m_chains.forEach(
      [this, chainsJson](const uint32_t& chainId, const shared_ptr<EventPolicyChain>& chain) -> EnumerationCallbackResult
      {
         if (chainId != 0)
            json_array_append_new(chainsJson, chain->toJson(true, countChainCallers(chainId)));
         return _CONTINUE;
      });
   unlock();
   json_t *root = json_object();
   json_object_set_new(root, "chains", chainsJson);
   return root;
}

/**
 * Policy with rules as seen by given user: only chains the user can read
 */
json_t *EventProcessingPolicy::toJson(uint32_t userId) const
{
   json_t *root = json_object();
   json_object_set_new(root, "chains", chainsToJson(true, userId));
   return root;
}


/**
 * Get chain registry as JSON array (all chains without rules, the main chain first)
 */
/**
 * Chain JSON as seen by given user: the user's effective rights are added, and the access
 * list is included only for users with the global EPP right
 */
json_t *EventProcessingPolicy::chainToJsonForUser(const EventPolicyChain& chain, bool includeRules, uint32_t userId, bool globalRights) const
{
   json_t *json = chain.toJson(includeRules, countChainCallers(chain.getId()));
   json_object_set_new(json, "effectiveRights", json_integer(globalRights ? (EPP_CHAIN_ACCESS_READ | EPP_CHAIN_ACCESS_EDIT) : chain.getUserRights(userId)));
   if (!globalRights)
      json_object_del(json, "accessList");
   return json;
}

/**
 * Chain registry (without rules) filtered to chains readable by given user
 */
json_t *EventProcessingPolicy::getChainsAsJson(uint32_t userId) const
{
   return chainsToJson(false, userId);
}

/**
 * Chains readable by given user; main chain first. With includeRules each chain carries its rules.
 */
json_t *EventProcessingPolicy::chainsToJson(bool includeRules, uint32_t userId) const
{
   bool globalRights = (GetEffectiveSystemRights(userId) & SYSTEM_ACCESS_EPP) != 0;
   json_t *chains = json_array();
   readLock();
   EventPolicyChain *mainChain = m_chains.get(0);
   if ((mainChain != nullptr) && globalRights)
      json_array_append_new(chains, chainToJsonForUser(*mainChain, includeRules, userId, globalRights));
   m_chains.forEach(
      [this, chains, includeRules, userId, globalRights](const uint32_t& chainId, const shared_ptr<EventPolicyChain>& chain) -> EnumerationCallbackResult
      {
         if ((chainId != 0) && (globalRights || (chain->getUserRights(userId) & EPP_CHAIN_ACCESS_READ)))
            json_array_append_new(chains, chainToJsonForUser(*chain, includeRules, userId, globalRights));
         return _CONTINUE;
      });
   unlock();
   return chains;
}

/**
 * Chain with rules as seen by given user. Returns nullptr and sets *rcc to RCC_INVALID_ARGUMENT
 * for unknown chain or RCC_ACCESS_DENIED when the user cannot read it.
 */
json_t *EventProcessingPolicy::getChainAsJson(uint32_t chainId, uint32_t userId, uint32_t *rcc) const
{
   bool globalRights = (GetEffectiveSystemRights(userId) & SYSTEM_ACCESS_EPP) != 0;
   json_t *json = nullptr;
   readLock();
   EventPolicyChain *chain = m_chains.get(chainId);
   if (chain == nullptr)
   {
      *rcc = RCC_INVALID_ARGUMENT;
   }
   else if (globalRights || ((chainId != 0) && (chain->getUserRights(userId) & EPP_CHAIN_ACCESS_READ)))
   {
      json = chainToJsonForUser(*chain, true, userId, globalRights);
      *rcc = RCC_SUCCESS;
   }
   else
   {
      *rcc = RCC_ACCESS_DENIED;
   }
   unlock();
   return json;
}


/**
 * Collects information about all EPRules that are using specified event
 */
void EventProcessingPolicy::getEventReferences(uint32_t eventCode, ObjectArray<EventReference>* eventReferences) const
{
   readLock();
   forEachRule(
      [eventCode, eventReferences](const shared_ptr<EPRule>& rule, const EventPolicyChain& chain) -> EnumerationCallbackResult
      {
         if (rule->isUsingEvent(eventCode))
            eventReferences->add(new EventReference(EventReferenceType::EP_RULE, rule->getId() + 1, rule->getGuid(), rule->getComments()));
         return _CONTINUE;
      });
   unlock();
}


/**
 * Show rules on server console
 */
void EventProcessingPolicy::showRules(ServerConsole *console) const
{
   readLock();

   console->printf(_T(" \x1b[1mChain\x1b[0m | \x1b[1mID\x1b[0m  | \x1b[1mGUID\x1b[0m                                 | \x1b[1mVersion\x1b[0m | \x1b[1mComment\x1b[0m\n"));
   console->printf(_T("-------+-----+--------------------------------------+---------+------------------------------------------\n"));

   int total = 0;
   forEachRule(
      [console, &total](const shared_ptr<EPRule>& rule, const EventPolicyChain& chain) -> EnumerationCallbackResult
      {
         TCHAR guidText[64];
         const wchar_t *comment = rule->getComments();
         console->printf(_T(" %5u | %3d | %s | %7u | %s\n"),
            chain.getId(),
            rule->getId() + 1,
            rule->getGuid().toString(guidText),
            rule->getVersion(),
            (comment != nullptr && *comment != 0) ? comment : _T(""));
         total++;
         return _CONTINUE;
      });

   console->printf(_T("\n%d rules total\n\n"), total);

   unlock();
}


/**
 * Get script dependencies for rules identified by GUIDs
 */
void EventProcessingPolicy::getScriptDependencies(uint32_t count, const uuid *guids, StringSet *dependencies) const
{
   readLock();
   for (uint32_t i = 0; i < count; i++)
   {
      shared_ptr<EPRule> rule = findRuleByGuid(guids[i]);
      if (rule != nullptr)
         rule->getScriptDependencies(dependencies);
   }
   unlock();
}


/**
 * Create response to successful update of chain rules from JSON document
 */
static json_t *CreateChainUpdateResponse(uint32_t chainId, uint32_t version, size_t ruleCount, const StructArray<EPPChainVersion>& updatedChains, const ImportContext& importContext)
{
   json_t *response = json_object();
   json_object_set_new(response, "chainId", json_integer(chainId));
   json_object_set_new(response, "version", json_integer(version));
   json_object_set_new(response, "ruleCount", json_integer(ruleCount));
   json_t *versions = json_array();
   for(int i = 0; i < updatedChains.size(); i++)
   {
      json_t *v = json_object();
      json_object_set_new(v, "chainId", json_integer(updatedChains.get(i)->chainId));
      json_object_set_new(v, "version", json_integer(updatedChains.get(i)->version));
      json_array_append_new(versions, v);
   }
   json_object_set_new(response, "updatedChains", versions);
   if (!importContext.isEmpty())
      json_object_set_new(response, "warnings", json_string_t(importContext.cstr()));
   return response;
}

/**
 * Replace rules of one chain (main chain when chainId is 0) from JSON document. Input document format:
 *   { "version": <optional integer>, "rules": [ <rule>, ... ] }
 * where each rule is in the form produced by EPRule::toJson() (export records produced by
 * EPRule::createExportRecord() are also accepted, as they are a superset of that form).
 *
 * If "version" is present it must match the current chain version, otherwise RCC_EPP_CONFLICT is
 * returned and *response is set to { "currentVersion": <n> }. If "version" is omitted the chain is
 * replaced unconditionally. On success *response is set to { "chainId": <id>, "version": <new>,
 * "ruleCount": <n>, "updatedChains": [ { "chainId": <id>, "version": <new> }, ... ],
 * "warnings": <text> (only if there were import warnings) } and RCC_SUCCESS is returned.
 * "updatedChains" lists other chains changed by this update: a rule not yet in the chain that has
 * the GUID of a rule in another chain is a rule moved between chains, and is removed from that
 * chain (user needs edit access to it, RCC_ACCESS_DENIED otherwise). Returns RCC_INVALID_ARGUMENT
 * for malformed input or unknown chain and RCC_DB_FAILURE on database error. *response is set
 * only when RCC_SUCCESS or RCC_EPP_CONFLICT is returned.
 */
uint32_t UpdateEventProcessingPolicyFromJson(json_t *request, uint32_t chainId, uint32_t userId, json_t **response)
{
   if (!json_is_object(request))
      return RCC_INVALID_ARGUMENT;

   json_t *rulesArray = json_object_get(request, "rules");
   if (!json_is_array(rulesArray))
      return RCC_INVALID_ARGUMENT;

   json_t *versionField = json_object_get(request, "version");
   if ((versionField != nullptr) && !json_is_integer(versionField))
      return RCC_INVALID_ARGUMENT;
   bool checkVersion = (versionField != nullptr);
   uint32_t expectedVersion = checkVersion ? static_cast<uint32_t>(json_integer_value(versionField)) : 0;

   // Parse all rules before touching the policy, so a malformed rule aborts the whole update
   ImportContext importContext;
   SharedObjectArray<EPRule> rules;
   size_t i;
   json_t *ruleJson;
   json_array_foreach(rulesArray, i, ruleJson)
   {
      if (!json_is_object(ruleJson))
         return RCC_INVALID_ARGUMENT;
      rules.add(make_shared<EPRule>(ruleJson, &importContext));
   }

   EventProcessingPolicy *epp = GetEventProcessingPolicy();
   uint32_t rcc = epp->checkChainEditAccess(chainId, userId);
   if (rcc == RCC_SUCCESS)
      rcc = epp->checkChainCallAccess(rules, userId);
   if (rcc != RCC_SUCCESS)
      return rcc;

   uint32_t newVersion = 0;
   StructArray<EPPChainVersion> updatedChains;
   rcc = epp->replaceAllRules(chainId, rules, checkVersion, expectedVersion, userId, &newVersion, &updatedChains);
   if (rcc == RCC_SUCCESS)
   {
      *response = CreateChainUpdateResponse(chainId, newVersion, rules.size(), updatedChains, importContext);
   }
   else if (rcc == RCC_EPP_CONFLICT)
   {
      *response = json_object();
      json_object_set_new(*response, "currentVersion", json_integer(newVersion));
   }
   return rcc;
}

/**
 * Save rules of one chain (main chain when chainId is 0) from JSON document, merging them with changes made by other
 * clients since given chain version (see EventProcessingPolicy::saveWithMerge). Input document format:
 *   { "version": <integer>, "rules": [ <rule>, ... ], "deletedRules": [ { "guid": <GUID>, "version": <integer> }, ... ],
 *     "reordered": <boolean> }
 * "version" is the chain version the client's rule list is based on. "rules" is the complete rule list in client's order,
 * where each element is one of:
 *   - rule not changed by the client: object with "guid" and "version" only;
 *   - rule changed by the client: rule in the form accepted by UpdateEventProcessingPolicyFromJson with "version" set to
 *     the rule version the change is based on;
 *   - new rule: rule without "version". A new rule with GUID of a rule in another chain is a rule moved from that chain;
 *     optional "baseVersion" is the version the rule had there.
 * "deletedRules" (optional) lists rules deleted by the client with the versions they had, "reordered" (optional) tells
 * that the client changed the order of existing rules.
 *
 * On success *response is set to the same document as for UpdateEventProcessingPolicyFromJson with additional element
 * "rules": [ { "guid": <GUID>, "version": <integer> }, ... ] (rules now in the chain, in chain order) and RCC_SUCCESS
 * is returned. If changes of the client are in conflict with changes made by other clients, RCC_EPP_CONFLICT is returned
 * and *response is set to { "currentVersion": <n>, "conflicts": [ <conflict>, ... ] }. Other return codes are as for
 * UpdateEventProcessingPolicyFromJson. *response is set only when RCC_SUCCESS or RCC_EPP_CONFLICT is returned.
 */
uint32_t MergeEventProcessingPolicyFromJson(json_t *request, uint32_t chainId, uint32_t userId, json_t **response)
{
   if (!json_is_object(request))
      return RCC_INVALID_ARGUMENT;

   json_t *rulesArray = json_object_get(request, "rules");
   if (!json_is_array(rulesArray) || !json_is_integer(json_object_get(request, "version")))
      return RCC_INVALID_ARGUMENT;

   json_t *deletedRulesArray = json_object_get(request, "deletedRules");
   if ((deletedRulesArray != nullptr) && !json_is_array(deletedRulesArray))
      return RCC_INVALID_ARGUMENT;

   // Parse all rules before touching the policy, so a malformed rule aborts the whole update
   ImportContext importContext;
   SharedObjectArray<EPRule> rules;
   size_t i;
   json_t *element;
   json_array_foreach(rulesArray, i, element)
   {
      if (!json_is_object(element))
         return RCC_INVALID_ARGUMENT;

      json_t *versionField = json_object_get(element, "version");
      if ((versionField != nullptr) && !json_is_integer(versionField))
         return RCC_INVALID_ARGUMENT;
      uint32_t version = json_object_get_uint32(element, "version", 0);

      // Rule not changed by the client is sent as GUID and version only
      bool unmodified = (json_object_size(element) == 2) && (versionField != nullptr) && (json_object_get(element, "guid") != nullptr);
      if (unmodified && ((version == 0) || json_object_get_uuid(element, "guid").isNull()))
         return RCC_INVALID_ARGUMENT;

      auto rule = make_shared<EPRule>(element, unmodified ? nullptr : &importContext);
      rule->setMergeAttributes(version, json_object_get_uint32(element, "baseVersion", 0), !unmodified);
      rules.add(rule);
   }

   std::vector<DeletedRuleInfo> deletedRules;
   json_array_foreach(deletedRulesArray, i, element)
   {
      DeletedRuleInfo d;
      d.guid = json_object_get_uuid(element, "guid");
      d.version = json_object_get_uint32(element, "version", 0);
      if (d.guid.isNull())
         return RCC_INVALID_ARGUMENT;
      deletedRules.push_back(d);
   }

   EventProcessingPolicy *epp = GetEventProcessingPolicy();
   uint32_t rcc = epp->checkChainEditAccess(chainId, userId);
   if (rcc == RCC_SUCCESS)
      rcc = epp->checkChainCallAccess(rules, userId);
   if (rcc != RCC_SUCCESS)
      return rcc;

   ObjectArray<EPPConflict> conflicts(0, 16, Ownership::True);
   uint32_t newVersion = 0;
   StructArray<EPPChainVersion> updatedChains;
   rcc = epp->saveWithMerge(chainId, json_object_get_uint32(request, "version", 0), rules, json_object_get_boolean(request, "reordered", false),
      static_cast<uint32_t>(deletedRules.size()), deletedRules.data(), userId, &conflicts, &newVersion, &updatedChains);
   if (rcc == RCC_SUCCESS)
   {
      json_t *ruleVersions = epp->getRuleVersionsAsJson(chainId);
      *response = CreateChainUpdateResponse(chainId, newVersion, json_array_size(ruleVersions), updatedChains, importContext);
      json_object_set_new(*response, "rules", ruleVersions);
   }
   else if (rcc == RCC_EPP_CONFLICT)
   {
      *response = json_object();
      json_object_set_new(*response, "currentVersion", json_integer(newVersion));
      json_t *conflictList = json_array();
      for(int j = 0; j < conflicts.size(); j++)
         json_array_append_new(conflictList, conflicts.get(j)->toJson());
      json_object_set_new(*response, "conflicts", conflictList);
   }
   return rcc;
}
