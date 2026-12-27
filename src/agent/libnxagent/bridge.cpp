/*
** NetXMS - Network Management System
** Copyright (C) 2003-2025 Victor Kirhenshtein
**
** This program is free software; you can redistribute it and/or modify
** it under the terms of the GNU Lesser General Public License as published
** by the Free Software Foundation; either version 3 of the License, or
** (at your option) any later version.
**
** This program is distributed in the hope that it will be useful,
** but WITHOUT ANY WARRANTY; without even the implied warranty of
** MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
** GNU General Public License for more details.
**
** You should have received a copy of the GNU Lesser General Public License
** along with this program; if not, write to the Free Software
** Foundation, Inc., 675 Mass Ave, Cambridge, MA 02139, USA.
**
** File: bridge.cpp
**
**/

#include "libnxagent.h"
#include <math.h>

/**
 * Static data
 */
static void (*s_fpPostEvent1)(uint32_t, const TCHAR*, time_t) = nullptr;
static void (*s_fpPostEvent2)(uint32_t, const TCHAR*, time_t, const StringMap&) = nullptr;
static void (*s_fpPostEvent3)(uint32_t, const TCHAR*, time_t, const StringMap&, uint64_t) = nullptr;
static shared_ptr<AbstractCommSession> (*s_fpFindServerSession)(uint64_t) = nullptr;
static bool (*s_fpEnumerateSessions)(EnumerationCallbackResult (*)(AbstractCommSession *, void *), void *) = nullptr;
static bool (*s_fpPushData)(const TCHAR *, const TCHAR *, uint32_t, Timestamp) = nullptr;
static bool (*s_fpPushData2)(const TCHAR *, const TCHAR *, uint32_t, Timestamp, uint64_t) = nullptr;
static const TCHAR *s_dataDirectory = nullptr;
static DB_HANDLE (*s_fpGetLocalDatabaseHandle)() = nullptr;
static void (*s_fpExecuteAction)(const TCHAR*, const StringList&) = nullptr;
static bool (*s_fpGetScreenInfoForUserSession)(uint32_t, uint32_t *, uint32_t *, uint32_t *) = nullptr;
static void (*s_fpQueueNotificationMessage)(NXCPMessage*) = nullptr;
static void (*s_fpRegisterProblem)(int, const TCHAR*, const TCHAR*) = nullptr;
static void (*s_fpUnregisterProblem)(const TCHAR*) = nullptr;
static ThreadPool *s_timerThreadPool = nullptr;
static void (*s_fpRegisterScreenshotProvider)(const TCHAR*, ScreenshotProviderCallback) = nullptr;
static void (*s_fpUnregisterScreenshotProvider)(const TCHAR*) = nullptr;

/**
 * Initialize subagent API
 */
void LIBNXAGENT_EXPORTABLE InitSubAgentAPI(
      void (*postEvent1)(uint32_t, const TCHAR*, time_t),
      void (*postEvent2)(uint32_t, const TCHAR*, time_t, const StringMap&),
      void (*postEvent3)(uint32_t, const TCHAR*, time_t, const StringMap&, uint64_t),
      bool (*enumerateSessions)(EnumerationCallbackResult (*)(AbstractCommSession *, void *), void*),
      shared_ptr<AbstractCommSession> (*findServerSession)(uint64_t),
      bool (*pushData)(const TCHAR *, const TCHAR *, uint32_t, Timestamp),
      bool (*pushData2)(const TCHAR *, const TCHAR *, uint32_t, Timestamp, uint64_t),
      DB_HANDLE (*getLocalDatabaseHandle)(),
      const TCHAR *dataDirectory,
      void (*executeAction)(const TCHAR*, const StringList&),
      bool (*getScreenInfoForUserSession)(uint32_t, uint32_t *, uint32_t *, uint32_t *),
      void (*queueNotificationMessage)(NXCPMessage*),
      void (*registerProblem)(int, const TCHAR*, const TCHAR*),
      void (*unregisterProblem)(const TCHAR*),
      ThreadPool *timerThreadPool,
      void (*registerScreenshotProvider)(const TCHAR*, ScreenshotProviderCallback),
      void (*unregisterScreenshotProvider)(const TCHAR*))
{
   s_fpPostEvent1 = postEvent1;
   s_fpPostEvent2 = postEvent2;
   s_fpPostEvent3 = postEvent3;
	s_fpEnumerateSessions = enumerateSessions;
   s_fpFindServerSession = findServerSession;
	s_fpPushData = pushData;
   s_fpPushData2 = pushData2;
   s_dataDirectory = dataDirectory;
   s_fpGetLocalDatabaseHandle = getLocalDatabaseHandle;
   s_fpExecuteAction = executeAction;
   s_fpGetScreenInfoForUserSession = getScreenInfoForUserSession;
   s_fpQueueNotificationMessage = queueNotificationMessage;
   s_fpRegisterProblem = registerProblem;
   s_fpUnregisterProblem = unregisterProblem;
   s_timerThreadPool = timerThreadPool;
   s_fpRegisterScreenshotProvider = registerScreenshotProvider;
   s_fpUnregisterScreenshotProvider = unregisterScreenshotProvider;
}

/**
 * Send event from agent to server
 */
void LIBNXAGENT_EXPORTABLE AgentPostEvent(uint32_t eventCode, const TCHAR *eventName, time_t timestamp)
{
   if (s_fpPostEvent1 != nullptr)
      s_fpPostEvent1(eventCode, eventName, timestamp);
}

/**
 * Send event from agent to server
 */
void LIBNXAGENT_EXPORTABLE AgentPostEvent(uint32_t eventCode, const TCHAR *eventName, time_t timestamp, const StringMap &args)
{
   if (s_fpPostEvent2 != nullptr)
      s_fpPostEvent2(eventCode, eventName, timestamp, args);
}

/**
 * Send event from agent to a specific server
 */
void LIBNXAGENT_EXPORTABLE AgentPostEvent(uint32_t eventCode, const TCHAR *eventName, time_t timestamp, const StringMap &args, uint64_t targetServerId)
{
   if (s_fpPostEvent3 != nullptr)
      s_fpPostEvent3(eventCode, eventName, timestamp, args, targetServerId);
}

/**
 * Enumerates active agent sessions. Callback will be called for each valid session.
 * Callback must return _STOP to stop enumeration or _CONTINUE to continue.
 *
 * @return true if enumeration was stopped by callback
 */
bool LIBNXAGENT_EXPORTABLE AgentEnumerateSessions(EnumerationCallbackResult (* callback)(AbstractCommSession *, void *), void *data)
{
   return (s_fpEnumerateSessions != nullptr) ? s_fpEnumerateSessions(callback, data) : false;
}

/**
 * Push parameter's value
 */
bool LIBNXAGENT_EXPORTABLE AgentPushParameterData(const TCHAR *parameter, const TCHAR *value)
{
	if (s_fpPushData == nullptr)
		return FALSE;
	return s_fpPushData(parameter, value, 0, Timestamp::fromMilliseconds(0));
}

/**
 * Push parameter's value to a specific server
 */
bool LIBNXAGENT_EXPORTABLE AgentPushParameterData(const TCHAR *parameter, const TCHAR *value, uint64_t targetServerId)
{
   if (s_fpPushData2 == nullptr)
      return false;
   return s_fpPushData2(parameter, value, 0, Timestamp::fromMilliseconds(0), targetServerId);
}

/**
 * Push parameter's value
 */
bool LIBNXAGENT_EXPORTABLE AgentPushParameterDataInt32(const TCHAR *parameter, int32_t value)
{
	TCHAR buffer[64];
	return AgentPushParameterData(parameter, IntegerToString(value, buffer));
}

/**
 * Push parameter's value
 */
bool LIBNXAGENT_EXPORTABLE AgentPushParameterDataUInt32(const TCHAR *parameter, uint32_t value)
{
   TCHAR buffer[64];
   return AgentPushParameterData(parameter, IntegerToString(value, buffer));
}

/**
 * Push parameter's value
 */
bool LIBNXAGENT_EXPORTABLE AgentPushParameterDataInt64(const TCHAR *parameter, int64_t value)
{
   TCHAR buffer[64];
   return AgentPushParameterData(parameter, IntegerToString(value, buffer));
}

/**
 * Push parameter's value
 */
bool LIBNXAGENT_EXPORTABLE AgentPushParameterDataUInt64(const TCHAR *parameter, uint64_t value)
{
   TCHAR buffer[64];
   return AgentPushParameterData(parameter, IntegerToString(value, buffer));
}

/**
 * Push parameter's value. Value is formatted with as many significant digits as needed to get the same value when
 * it is converted back. Fixed notation is used for absolute values between 1e-200 and 1e200, because server takes only
 * digits before decimal point or exponent when it converts value of integer DCI ("5e-05" would be read as 5).
 * Values outside of that range are sent with exponent to stay within the length limit of DCI value.
 */
bool LIBNXAGENT_EXPORTABLE AgentPushParameterDataDouble(const TCHAR *parameter, double value)
{
   char text[MAX_RESULT_LENGTH];
   double absValue = fabs(value);
   if ((absValue < 1e200) && (value == floor(value)))
   {
      snprintf(text, MAX_RESULT_LENGTH, "%.0f", value);
   }
   else
   {
      int precision = 15;
      snprintf(text, MAX_RESULT_LENGTH, "%.*g", precision, value);
      if (strtod(text, nullptr) != value)
      {
         precision = 17;
         snprintf(text, MAX_RESULT_LENGTH, "%.*g", precision, value);
      }

      // %g switches to exponent notation for values below 1e-4
      char *exponent = strchr(text, 'e');
      if ((exponent != nullptr) && (absValue >= 1e-200) && (absValue < 1))
      {
         snprintf(text, MAX_RESULT_LENGTH, "%.*f", precision - 1 - atoi(exponent + 1), value);
         char *last = text + strlen(text) - 1;
         while(*last == '0')
            *last-- = 0;
      }
   }

   TCHAR buffer[MAX_RESULT_LENGTH];
   utf8_to_tchar(text, -1, buffer, MAX_RESULT_LENGTH);
   return AgentPushParameterData(parameter, buffer);
}

/**
 * Get data directory
 */
const TCHAR LIBNXAGENT_EXPORTABLE *AgentGetDataDirectory()
{
   return s_dataDirectory;
}

/**
 * Find server session. Caller must call decRefCount() for session object when finished.
 *
 * @param serverId server ID
 * @return server session object or nullptr
 */
shared_ptr<AbstractCommSession> LIBNXAGENT_EXPORTABLE AgentFindServerSession(uint64_t serverId)
{
   return (s_fpFindServerSession != nullptr) ? s_fpFindServerSession(serverId) : shared_ptr<AbstractCommSession>();
}

/**
 * Get handle to local database.
 *
 * @return database handle or nullptr if not available
 */
DB_HANDLE LIBNXAGENT_EXPORTABLE AgentGetLocalDatabaseHandle()
{
   return (s_fpGetLocalDatabaseHandle != nullptr) ? s_fpGetLocalDatabaseHandle() : nullptr;
}

/**
 * Execute agent action or command line command
 *
 * @param agent action or command
 */
void LIBNXAGENT_EXPORTABLE AgentExecuteAction(const TCHAR *action, const StringList& args)
{
   if (s_fpExecuteAction != nullptr)
      s_fpExecuteAction(action, args);
}

/**
 * Get screen information for given user session via session agent.
 */
bool LIBNXAGENT_EXPORTABLE AgentGetScreenInfoForUserSession(uint32_t sessionId, uint32_t *width, uint32_t *height, uint32_t *bpp)
{
   return (s_fpGetScreenInfoForUserSession != nullptr) ? s_fpGetScreenInfoForUserSession(sessionId, width, height, bpp) : false;
}

/**
 * Add message to notification queue. Ownership will be taken by the queue and
 * pointer to message should be considered invalid after this call.
 */
void LIBNXAGENT_EXPORTABLE AgentQueueNotificationMessage(NXCPMessage *msg)
{
   if (s_fpQueueNotificationMessage != nullptr)
      s_fpQueueNotificationMessage(msg);
   else
      delete msg;
}

/**
 * Register agent problem
 */
void LIBNXAGENT_EXPORTABLE AgentRegisterProblem(int severity, const TCHAR *key, const TCHAR *message)
{
   if (s_fpRegisterProblem != nullptr)
      s_fpRegisterProblem(severity, key, message);
}

/**
 * Unregister agent problem with given key
 */
void LIBNXAGENT_EXPORTABLE AgentUnregisterProblem(const TCHAR *key)
{
   if (s_fpUnregisterProblem != nullptr)
      s_fpUnregisterProblem(key);
}

/**
 * Set timer
 */
void LIBNXAGENT_EXPORTABLE AgentSetTimer(uint32_t delay, std::function<void()> callback)
{
   if (s_timerThreadPool != nullptr && !IsShutdownInProgress())
      ThreadPoolScheduleRelative(s_timerThreadPool, delay, callback);
}

/**
 * Register screenshot provider for given session name
 */
void LIBNXAGENT_EXPORTABLE AgentRegisterScreenshotProvider(const TCHAR *sessionName, ScreenshotProviderCallback callback)
{
   if (s_fpRegisterScreenshotProvider != nullptr)
      s_fpRegisterScreenshotProvider(sessionName, callback);
}

/**
 * Unregister screenshot provider for given session name
 */
void LIBNXAGENT_EXPORTABLE AgentUnregisterScreenshotProvider(const TCHAR *sessionName)
{
   if (s_fpUnregisterScreenshotProvider != nullptr)
      s_fpUnregisterScreenshotProvider(sessionName);
}
