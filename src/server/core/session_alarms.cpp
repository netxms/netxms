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
** File: session_alarms.cpp
**
**/

#include "nxcore.h"
#include <nms_incident.h>

/**
 * Send alarm categories to client
*/
void ClientSession::getAlarmCategories(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   if (checkSystemAccessRights(SYSTEM_ACCESS_EPP))
   {
      GetAlarmCategories(&response);
      response.setField(VID_RCC, RCC_SUCCESS);
   }
   else
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }
   sendMessage(response);
}

/**
* Update alarm category
*/
void ClientSession::modifyAlarmCategory(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   if (checkSystemAccessRights(SYSTEM_ACCESS_EPP))
   {
      uint32_t id = 0;
      response.setField(VID_RCC, UpdateAlarmCategory(request, &id));
      response.setField(VID_CATEGORY_ID, id);
   }
   else
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }
   sendMessage(response);
}

/**
* Delete alarm category
*/
void ClientSession::deleteAlarmCategory(const NXCPMessage& request)
{
   NXCPMessage msg(CMD_REQUEST_COMPLETED, request.getId());
   if (checkSystemAccessRights(SYSTEM_ACCESS_EPP))
   {
      uint32_t categoryId = request.getFieldAsInt32(VID_CATEGORY_ID);
      if (!GetEventProcessingPolicy()->isCategoryInUse(categoryId))
      {
         msg.setField(VID_RCC, DeleteAlarmCategory(categoryId));
      }
      else
      {
         msg.setField(VID_RCC, RCC_CATEGORY_IN_USE);
      }
   }
   else
   {
      msg.setField(VID_RCC, RCC_ACCESS_DENIED);
   }
   sendMessage(&msg);
}

/**
 * Alarm update worker function (executed in thread pool)
 */
void ClientSession::alarmUpdateWorker(Alarm *alarm)
{
   NXCPMessage msg(CMD_ALARM_UPDATE, 0);
   alarm->fillMessage(&msg);
   m_mutexSendAlarms.lock();
   sendMessage(msg);
   m_mutexSendAlarms.unlock();
   delete alarm;
   decRefCount();
}

/**
 * Process changes in alarms
 */
void ClientSession::onAlarmUpdate(UINT32 code, const Alarm *alarm)
{
   if (isAuthenticated() && isSubscribedTo(NXC_CHANNEL_ALARMS))
   {
      shared_ptr<NetObj> object = FindObjectById(alarm->getSourceObject());
      if ((object != nullptr) &&
          object->checkAccessRights(m_userId, OBJECT_ACCESS_READ_ALARMS) &&
          alarm->checkCategoryAccess(this))
      {
         incRefCount();
         TCHAR key[16];
         _sntprintf(key, 16, _T("ALRM-%d"), m_id);
         ThreadPoolExecuteSerialized(g_clientThreadPool, key, this, &ClientSession::alarmUpdateWorker, new Alarm(alarm, false, code));
      }
   }
}

/**
 * Send all alarms to client
 */
void ClientSession::getAlarms(const NXCPMessage& request)
{
   m_mutexSendAlarms.lock();
   SendAlarmsToClient(request.getId(), this);
   m_mutexSendAlarms.unlock();
}

/**
 * Get specific alarm object
 */
void ClientSession::getAlarm(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   // Get alarm id and it's source object
   uint32_t alarmId = request.getFieldAsUInt32(VID_ALARM_ID);
   shared_ptr<NetObj> object = GetAlarmSourceObject(alarmId, false, true);
   if (object != nullptr)
   {
      // User should have "view alarm" right to the object
      if (object->checkAccessRights(m_userId, OBJECT_ACCESS_READ_ALARMS))
      {
         response.setField(VID_RCC, GetAlarm(alarmId, &response, this));
      }
      else
      {
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
			WriteAuditLog(AUDIT_OBJECTS, FALSE, m_userId, m_workstation, m_id, object->getId(), _T("Access denied on get alarm for object %s"), object->getName());
      }
   }
   else
   {
      // Normally, for existing alarms object will not be nullptr,
      // so we assume that alarm id is invalid
      response.setField(VID_RCC, RCC_INVALID_ALARM_ID);
   }

   sendMessage(response);
}

/**
 * Get all related events for specific alarm object
 */
void ClientSession::getAlarmEvents(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   // Get alarm id and it's source object
   uint32_t alarmId = request.getFieldAsUInt32(VID_ALARM_ID);
   shared_ptr<NetObj> object = GetAlarmSourceObject(alarmId, false, true);
   if (object != nullptr)
   {
      // User should have "view alarm" right to the object and
		// system-wide "view event log" access
      if ((m_systemAccessRights & SYSTEM_ACCESS_VIEW_EVENT_LOG) && object->checkAccessRights(m_userId, OBJECT_ACCESS_READ_ALARMS))
      {
         response.setField(VID_RCC, GetAlarmEvents(alarmId, &response, this));
      }
      else
      {
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
			WriteAuditLog(AUDIT_OBJECTS, FALSE, m_userId, m_workstation, m_id, object->getId(), _T("Access denied on get alarm events for object %s"), object->getName());
      }
   }
   else
   {
      // Normally, for existing alarms object will not be nullptr,
      // so we assume that alarm id is invalid
      response.setField(VID_RCC, RCC_INVALID_ALARM_ID);
   }

   sendMessage(&response);
}

/**
 * Acknowledge alarm
 */
void ClientSession::acknowledgeAlarm(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   // Get alarm id and it's source object
   uint32_t alarmId = 0;
   TCHAR hdref[MAX_HELPDESK_REF_LEN];
   shared_ptr<NetObj> object;
   bool byHelpdeskRef;
   if (request.isFieldExist(VID_HELPDESK_REF))
   {
      request.getFieldAsString(VID_HELPDESK_REF, hdref, MAX_HELPDESK_REF_LEN);
      object = GetAlarmSourceObject(hdref);
      byHelpdeskRef = true;
   }
   else
   {
      alarmId = request.getFieldAsUInt32(VID_ALARM_ID);
      object = GetAlarmSourceObject(alarmId);
      byHelpdeskRef = false;
   }
   if (object != nullptr)
   {
      // User should have "acknowledge alarm" right to the object
      if (object->checkAccessRights(m_userId, OBJECT_ACCESS_UPDATE_ALARMS))
      {
			response.setField(VID_RCC,
            byHelpdeskRef ?
            AckAlarmByHDRef(hdref, this, request.getFieldAsUInt16(VID_STICKY_FLAG) != 0, request.getFieldAsUInt32(VID_TIMESTAMP)) :
            AckAlarmById(alarmId, this, request.getFieldAsUInt16(VID_STICKY_FLAG) != 0, request.getFieldAsUInt32(VID_TIMESTAMP), false));
      }
      else
      {
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
			WriteAuditLog(AUDIT_OBJECTS, FALSE, m_userId, m_workstation, m_id, object->getId(), _T("Access denied on acknowledged alarm on object %s"), object->getName());
      }
   }
   else
   {
      // Normally, for existing alarms object will not be nullptr,
      // so we assume that alarm id is invalid
      response.setField(VID_RCC, RCC_INVALID_ALARM_ID);
   }

   sendMessage(response);
}

/**
 * Terminate bulk alarms
 */
void ClientSession::bulkResolveAlarms(const NXCPMessage& request, bool terminate)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   IntegerArray<uint32_t> alarmIds, failIds, failCodes;
   request.getFieldAsInt32Array(VID_ALARM_ID_LIST, &alarmIds);

   ResolveAlarmsById(alarmIds, &failIds, &failCodes, this, terminate, false);
   response.setField(VID_RCC, RCC_SUCCESS);
   if (failIds.size() > 0)
   {
      response.setFieldFromInt32Array(VID_ALARM_ID_LIST, &failIds);
      response.setFieldFromInt32Array(VID_FAIL_CODE_LIST, &failCodes);
   }

   sendMessage(response);
}

/**
 * Resolve/Terminate alarm
 */
void ClientSession::resolveAlarm(const NXCPMessage& request, bool terminate)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   // Get alarm id and its source object
   uint32_t alarmId = 0;
   TCHAR hdref[MAX_HELPDESK_REF_LEN];
   shared_ptr<NetObj> object;
   bool byHelpdeskRef;
   if (request.isFieldExist(VID_HELPDESK_REF))
   {
      request.getFieldAsString(VID_HELPDESK_REF, hdref, MAX_HELPDESK_REF_LEN);
      object = GetAlarmSourceObject(hdref);
      byHelpdeskRef = true;
   }
   else
   {
      alarmId = request.getFieldAsUInt32(VID_ALARM_ID);
      object = GetAlarmSourceObject(alarmId);
      byHelpdeskRef = false;
   }
   if (object != nullptr)
   {
      // User should have "terminate alarm" right to the object
      if (object->checkAccessRights(m_userId, OBJECT_ACCESS_TERM_ALARMS))
      {
         response.setField(VID_RCC,
            byHelpdeskRef ?
            ResolveAlarmByHDRef(hdref, this, terminate) :
            ResolveAlarmById(alarmId, this, terminate, false));
      }
      else
      {
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
			WriteAuditLog(AUDIT_OBJECTS, FALSE, m_userId, m_workstation, m_id, object->getId(),
            _T("Access denied on %s alarm on object %s"), terminate ? _T("terminate") : _T("resolve"), object->getName());
      }
   }
   else
   {
      // Normally, for existing alarms object will not be nullptr,
      // so we assume that alarm id is invalid
      response.setField(VID_RCC, RCC_INVALID_ALARM_ID);
   }

   sendMessage(response);
}

/**
 * Delete alarm
 */
void ClientSession::deleteAlarm(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   // Get alarm id and it's source object
   uint32_t alarmId = request.getFieldAsUInt32(VID_ALARM_ID);
   shared_ptr<NetObj> object = GetAlarmSourceObject(alarmId);
   if (object != nullptr)
   {
      // User should have "terminate alarm" right to the object
      // and system right "delete alarms"
      if ((object->checkAccessRights(m_userId, OBJECT_ACCESS_TERM_ALARMS)) &&
          (m_systemAccessRights & SYSTEM_ACCESS_DELETE_ALARMS))
      {
         DeleteAlarm(alarmId, false);
         response.setField(VID_RCC, RCC_SUCCESS);
      }
      else
      {
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
			WriteAuditLog(AUDIT_OBJECTS, FALSE, m_userId, m_workstation, m_id, object->getId(), _T("Access denied on delete alarm on object %s"), object->getName());
      }
   }
   else
   {
      // Normally, for existing alarms object will not be nullptr,
      // so we assume that alarm id is invalid
      response.setField(VID_RCC, RCC_INVALID_ALARM_ID);
   }

   sendMessage(response);
}

/**
 * Open issue in helpdesk system from given alarm
 */
void ClientSession::openHelpdeskIssue(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   // Get alarm id and it's source object
   uint32_t alarmId = request.getFieldAsUInt32(VID_ALARM_ID);
   shared_ptr<NetObj> object = GetAlarmSourceObject(alarmId);
   if (object != nullptr)
   {
      if (object->checkAccessRights(m_userId, OBJECT_ACCESS_CREATE_ISSUE))
      {
         TCHAR hdref[MAX_HELPDESK_REF_LEN];
         response.setField(VID_RCC, OpenHelpdeskIssue(alarmId, this, hdref));
         response.setField(VID_HELPDESK_REF, hdref);
         WriteAuditLog(AUDIT_OBJECTS, TRUE, m_userId, m_workstation, m_id, object->getId(),
            _T("Helpdesk issue created successfully from alarm on object %s"), object->getName());
      }
      else
      {
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
			WriteAuditLog(AUDIT_OBJECTS, FALSE, m_userId, m_workstation, m_id, object->getId(),
            _T("Access denied on creating issue from alarm on object %s"), object->getName());
      }
   }
   else
   {
      // Normally, for existing alarms object will not be nullptr,
      // so we assume that alarm id is invalid
      response.setField(VID_RCC, RCC_INVALID_ALARM_ID);
   }

   sendMessage(response);
}

/**
 * Get helpdesk URL for given alarm
 */
void ClientSession::getHelpdeskUrl(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   // Get alarm id and it's source object
   uint32_t alarmId = request.getFieldAsUInt32(VID_ALARM_ID);
   shared_ptr<NetObj> object = GetAlarmSourceObject(alarmId);
   if (object != nullptr)
   {
      if (object->checkAccessRights(m_userId, OBJECT_ACCESS_READ_ALARMS))
      {
         TCHAR url[MAX_PATH];
         response.setField(VID_RCC, GetHelpdeskIssueUrlFromAlarm(alarmId, m_userId, url, MAX_PATH, this));
         response.setField(VID_URL, url);
      }
      else
      {
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
			WriteAuditLog(AUDIT_OBJECTS, FALSE, m_userId, m_workstation, m_id, object->getId(),
            _T("Access denied on getting helpdesk URL for alarm on object %s"), object->getName());
      }
   }
   else
   {
      // Normally, for existing alarms object will not be nullptr,
      // so we assume that alarm id is invalid
      response.setField(VID_RCC, RCC_INVALID_ALARM_ID);
   }

   sendMessage(response);
}

/**
 * Unlink helpdesk issue from alarm
 */
void ClientSession::unlinkHelpdeskIssue(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   // Get alarm id and it's source object
   uint32_t alarmId = 0;
   TCHAR hdref[MAX_HELPDESK_REF_LEN];
   shared_ptr<NetObj> object;
   bool byHelpdeskRef;
   if (request.isFieldExist(VID_HELPDESK_REF))
   {
      request.getFieldAsString(VID_HELPDESK_REF, hdref, MAX_HELPDESK_REF_LEN);
      object = GetAlarmSourceObject(hdref);
      byHelpdeskRef = true;
   }
   else
   {
      alarmId = request.getFieldAsUInt32(VID_ALARM_ID);
      object = GetAlarmSourceObject(alarmId);
      byHelpdeskRef = false;
   }
   if (object != nullptr)
   {
      // User should have "update alarms" right to the object and "unlink issues" global right
      if (object->checkAccessRights(m_userId, OBJECT_ACCESS_UPDATE_ALARMS) && checkSystemAccessRights(SYSTEM_ACCESS_UNLINK_ISSUES))
      {
         response.setField(VID_RCC,
            byHelpdeskRef ?
            UnlinkHelpdeskIssueByHDRef(hdref, this) :
            UnlinkHelpdeskIssueById(alarmId, this));
      }
      else
      {
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
			WriteAuditLog(AUDIT_OBJECTS, FALSE, m_userId, m_workstation, m_id, object->getId(),
            _T("Access denied on unlinking helpdesk issue from alarm on object %s"), object->getName());
      }
   }
   else
   {
      // Normally, for existing alarms object will not be nullptr,
      // so we assume that alarm id is invalid
      response.setField(VID_RCC, RCC_INVALID_ALARM_ID);
   }

   sendMessage(response);
}

/**
 * Get list of incident summaries
 *
 * Expected input parameters (all optional):
 * VID_OBJECT_ID        Source object ID (0 = any object)
 * VID_INCIDENT_STATE   Int32 array of incident states to include (absent or empty = all states)
 * VID_TIME_FROM        Earliest creation time (0 = unbounded)
 * VID_TIME_TO          Latest creation time (0 = unbounded)
 * VID_MAX_RECORDS      Maximum number of summaries to return, newest first (0 = server default)
 *
 * Request is served from memory when only active states are requested without time range or limit,
 * otherwise from the database (closed incidents are not kept in memory).
 */
void ClientSession::getIncidents(const NXCPMessage& request)
{
   IntegerArray<uint32_t> requestedStates;
   request.getFieldAsInt32Array(VID_INCIDENT_STATE, &requestedStates);

   IntegerArray<int32_t> states(requestedStates.size());
   for (int i = 0; i < requestedStates.size(); i++)
   {
      uint32_t state = requestedStates.get(i);
      if (state > INCIDENT_STATE_CLOSED)
      {
         NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
         response.setField(VID_RCC, RCC_INVALID_INCIDENT_STATE);
         sendMessage(response);
         return;
      }
      states.add(static_cast<int32_t>(state));
   }

   SendIncidentsToClient(request.getFieldAsUInt32(VID_OBJECT_ID), states, request.getFieldAsTime(VID_TIME_FROM),
      request.getFieldAsTime(VID_TIME_TO), request.getFieldAsInt32(VID_MAX_RECORDS), request.getId(), this);
}

/**
 * Get incident details
 */
void ClientSession::getIncidentDetails(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   uint32_t incidentId = request.getFieldAsUInt32(VID_INCIDENT_ID);
   shared_ptr<Incident> incident = LoadIncidentById(incidentId);
   if (incident != nullptr)
   {
      shared_ptr<NetObj> object = FindObjectById(incident->getSourceObjectId());
      if ((object != nullptr) && object->checkAccessRights(m_userId, OBJECT_ACCESS_READ))
      {
         incident->fillMessage(&response);
         response.setField(VID_RCC, RCC_SUCCESS);
      }
      else
      {
         writeAuditLog(AUDIT_OBJECTS, false, incident->getSourceObjectId(), L"Access denied on reading incident [%u]", incidentId);
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_INCIDENT_ID);
   }

   sendMessage(response);
}

/**
 * Create new incident
 */
void ClientSession::createIncident(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   uint32_t objectId = request.getFieldAsUInt32(VID_OBJECT_ID);
   shared_ptr<NetObj> object = FindObjectById(objectId);

   if (object == nullptr)
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }
   else if (!object->checkAccessRights(m_userId, OBJECT_ACCESS_MANAGE_INCIDENTS))
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }
   else
   {
      TCHAR title[256];
      request.getFieldAsString(VID_INCIDENT_TITLE, title, 256);
      TCHAR *initialComment = request.getFieldAsString(VID_COMMENTS);
      uint32_t alarmId = request.getFieldAsUInt32(VID_SOURCE_ALARM_ID);

      uint32_t incidentId;
      uint32_t rcc = CreateIncident(objectId, title, initialComment, alarmId, m_userId, &incidentId);
      MemFree(initialComment);
      response.setField(VID_RCC, rcc);
      if (rcc == RCC_SUCCESS)
         response.setField(VID_INCIDENT_ID, incidentId);
   }

   sendMessage(response);
}

/**
 * Update incident title
 */
void ClientSession::updateIncident(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   uint32_t incidentId = request.getFieldAsUInt32(VID_INCIDENT_ID);
   shared_ptr<Incident> incident = FindIncidentById(incidentId);
   if (incident != nullptr)
   {
      shared_ptr<NetObj> object = FindObjectById(incident->getSourceObjectId());
      if ((object != nullptr) && object->checkAccessRights(m_userId, OBJECT_ACCESS_MANAGE_INCIDENTS))
      {
         TCHAR title[256];
         request.getFieldAsString(VID_INCIDENT_TITLE, title, 256);
         response.setField(VID_RCC, UpdateIncident(incidentId, title, m_userId));
      }
      else
      {
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_INCIDENT_ID);
   }

   sendMessage(response);
}

/**
 * Change incident state
 */
void ClientSession::changeIncidentState(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   uint32_t incidentId = request.getFieldAsUInt32(VID_INCIDENT_ID);
   int newState = request.getFieldAsInt16(VID_INCIDENT_STATE);
   wchar_t *comment = request.getFieldAsString(VID_COMMENTS);
   shared_ptr<Incident> incident = FindIncidentById(incidentId);

   if (incident != nullptr)
   {
      shared_ptr<NetObj> object = FindObjectById(incident->getSourceObjectId());
      if ((object != nullptr) && object->checkAccessRights(m_userId, OBJECT_ACCESS_MANAGE_INCIDENTS))
      {
         response.setField(VID_RCC, incident->changeState(newState, m_userId, comment));
      }
      else
      {
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_INCIDENT_ID);
   }

   MemFree(comment);
   sendMessage(response);
}

/**
 * Assign incident to user
 */
void ClientSession::assignIncident(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   uint32_t incidentId = request.getFieldAsUInt32(VID_INCIDENT_ID);
   uint32_t userId = request.getFieldAsUInt32(VID_USER_ID);
   shared_ptr<Incident> incident = FindIncidentById(incidentId);
   if (incident != nullptr)
   {
      shared_ptr<NetObj> object = FindObjectById(incident->getSourceObjectId());
      if ((object != nullptr) && object->checkAccessRights(m_userId, OBJECT_ACCESS_MANAGE_INCIDENTS))
      {
         response.setField(VID_RCC, AssignIncident(incidentId, userId, m_userId));
      }
      else
      {
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_INCIDENT_ID);
   }

   sendMessage(response);
}

/**
 * Link alarm to incident
 */
void ClientSession::linkAlarmToIncident(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   uint32_t incidentId = request.getFieldAsUInt32(VID_INCIDENT_ID);
   uint32_t alarmId = request.getFieldAsUInt32(VID_ALARM_ID);
   shared_ptr<Incident> incident = FindIncidentById(incidentId);
   if (incident != nullptr)
   {
      shared_ptr<NetObj> object = FindObjectById(incident->getSourceObjectId());
      if ((object != nullptr) && object->checkAccessRights(m_userId, OBJECT_ACCESS_MANAGE_INCIDENTS))
      {
         response.setField(VID_RCC, LinkAlarmToIncident(incidentId, alarmId, m_userId));
      }
      else
      {
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_INCIDENT_ID);
   }

   sendMessage(response);
}

/**
 * Unlink alarm from incident
 */
void ClientSession::unlinkAlarmFromIncident(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   uint32_t incidentId = request.getFieldAsUInt32(VID_INCIDENT_ID);
   uint32_t alarmId = request.getFieldAsUInt32(VID_ALARM_ID);
   shared_ptr<Incident> incident = FindIncidentById(incidentId);
   if (incident != nullptr)
   {
      shared_ptr<NetObj> object = FindObjectById(incident->getSourceObjectId());
      if ((object != nullptr) && object->checkAccessRights(m_userId, OBJECT_ACCESS_MANAGE_INCIDENTS))
      {
         response.setField(VID_RCC, UnlinkAlarmFromIncident(incidentId, alarmId, m_userId));
      }
      else
      {
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_INCIDENT_ID);
   }

   sendMessage(response);
}

/**
 * Add comment to incident
 */
void ClientSession::addIncidentComment(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   uint32_t incidentId = request.getFieldAsUInt32(VID_INCIDENT_ID);
   shared_ptr<Incident> incident = FindIncidentById(incidentId);
   if (incident != nullptr)
   {
      shared_ptr<NetObj> object = FindObjectById(incident->getSourceObjectId());
      if ((object != nullptr) && object->checkAccessRights(m_userId, OBJECT_ACCESS_MANAGE_INCIDENTS))
      {
         TCHAR *text = request.getFieldAsString(VID_COMMENTS);
         uint32_t commentId;
         uint32_t rcc = AddIncidentComment(incidentId, text, m_userId, &commentId);
         response.setField(VID_RCC, rcc);
         if (rcc == RCC_SUCCESS)
            response.setField(VID_COMMENT_ID, commentId);
         MemFree(text);
      }
      else
      {
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_INCIDENT_ID);
   }

   sendMessage(response);
}

/**
 * Get incident activity log
 */
void ClientSession::getIncidentActivity(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   uint32_t incidentId = request.getFieldAsUInt32(VID_INCIDENT_ID);
   shared_ptr<Incident> incident = LoadIncidentById(incidentId);
   if (incident != nullptr)
   {
      shared_ptr<NetObj> object = FindObjectById(incident->getSourceObjectId());
      if ((object != nullptr) && object->checkAccessRights(m_userId, OBJECT_ACCESS_READ))
      {
         response.setField(VID_RCC, GetIncidentActivity(incidentId, &response));
      }
      else
      {
         writeAuditLog(AUDIT_OBJECTS, false, incident->getSourceObjectId(), L"Access denied on reading activity log for incident [%u]", incidentId);
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_INCIDENT_ID);
   }

   sendMessage(response);
}

/**
 * Get comments for given alarm
 */
void ClientSession::getAlarmComments(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   // Get alarm id and it's source object
   uint32_t alarmId = request.getFieldAsUInt32(VID_ALARM_ID);
   shared_ptr<NetObj> object = GetAlarmSourceObject(alarmId, false, true);
   if (object != nullptr)
   {
      // User should have "view alarms" right to the object
		if (object->checkAccessRights(m_userId, OBJECT_ACCESS_READ_ALARMS))
      {
			response.setField(VID_RCC, GetAlarmComments(alarmId, &response));
      }
      else
      {
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
      }
   }
   else
   {
      // Normally, for existing alarms object will not be nullptr,
      // so we assume that alarm id is invalid
      response.setField(VID_RCC, RCC_INVALID_ALARM_ID);
   }

   sendMessage(response);
}

/**
 * Update alarm comment
 */
void ClientSession::updateAlarmComment(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   // Get alarm id and it's source object
   uint32_t alarmId = 0;
   TCHAR hdref[MAX_HELPDESK_REF_LEN];
   shared_ptr<NetObj> object;
   bool byHelpdeskRef;
   if (request.isFieldExist(VID_HELPDESK_REF))
   {
      request.getFieldAsString(VID_HELPDESK_REF, hdref, MAX_HELPDESK_REF_LEN);
      object = GetAlarmSourceObject(hdref);
      byHelpdeskRef = true;
   }
   else
   {
      alarmId = request.getFieldAsUInt32(VID_ALARM_ID);
      object = GetAlarmSourceObject(alarmId);
      byHelpdeskRef = false;
   }
   if (object != nullptr)
   {
      // User should have "update alarm" right to the object
		if (object->checkAccessRights(m_userId, OBJECT_ACCESS_UPDATE_ALARMS))
      {
			uint32_t commentId = request.getFieldAsUInt32(VID_COMMENT_ID);
			TCHAR *text = request.getFieldAsString(VID_COMMENTS);
			response.setField(VID_RCC,
            byHelpdeskRef ?
            AddAlarmComment(hdref, CHECK_NULL(text), m_userId) :
            UpdateAlarmComment(alarmId, &commentId, CHECK_NULL(text), m_userId));
			MemFree(text);
      }
      else
      {
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
      }
   }
   else
   {
      // Normally, for existing alarms object will not be nullptr,
      // so we assume that alarm id is invalid
      response.setField(VID_RCC, RCC_INVALID_ALARM_ID);
   }

   sendMessage(response);
}

/**
 * Delete alarm comment
 */
void ClientSession::deleteAlarmComment(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   // Get alarm id and it's source object
   uint32_t alarmId = request.getFieldAsUInt32(VID_ALARM_ID);
   shared_ptr<NetObj> object = GetAlarmSourceObject(alarmId);
   if (object != nullptr)
   {
      // User should have "acknowledge alarm" right to the object
		if (object->checkAccessRights(m_userId, OBJECT_ACCESS_UPDATE_ALARMS))
      {
			uint32_t commentId = request.getFieldAsUInt32(VID_COMMENT_ID);
			response.setField(VID_RCC, DeleteAlarmCommentByID(alarmId, commentId));
      }
      else
      {
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
      }
   }
   else
   {
      // Normally, for existing alarms object will not be nullptr,
      // so we assume that alarm id is invalid
      response.setField(VID_RCC, RCC_INVALID_ALARM_ID);
   }

   sendMessage(response);
}
