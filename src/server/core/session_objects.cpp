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
** File: session_objects.cpp
**
**/

#include "nxcore.h"
#include <entity_mib.h>
#include <asset_management.h>
#include <nms_users.h>

/**
 * Mask credential fields in object message for users that may not see them.
 * Node credentials are visible only to users holding MODIFY or READ_CREDENTIALS access.
 */
static void MaskNodeCredentials(NXCPMessage *msg, const NetObj& object, uint64_t rights)
{
   if ((object.getObjectClass() != OBJECT_NODE) || (rights & (OBJECT_ACCESS_MODIFY | OBJECT_ACCESS_READ_CREDENTIALS)))
      return;

   static const wchar_t *mask = L"********";
   msg->setField(VID_SHARED_SECRET, mask);
   msg->setField(VID_SNMP_AUTH_OBJECT, mask);
   msg->setField(VID_SNMP_AUTH_PASSWORD, mask);
   msg->setField(VID_SNMP_PRIV_PASSWORD, mask);
   msg->setField(VID_SSH_PASSWORD, mask);
   msg->setField(VID_VNC_PASSWORD, mask);
   msg->setField(VID_SNMP_TRAP_AUTH_OBJECT, mask);
   msg->setField(VID_SNMP_TRAP_AUTH_PASSWORD, mask);
   msg->setField(VID_SNMP_TRAP_PRIV_PASSWORD, mask);

   int agentCount = msg->getFieldAsInt32(VID_SNMP_AGENT_COUNT);
   uint32_t fieldId = VID_SNMP_AGENT_LIST_BASE;
   for(int i = 0; i < agentCount; i++, fieldId += 10)
   {
      msg->setField(fieldId + 4, mask);
      msg->setField(fieldId + 5, mask);
      msg->setField(fieldId + 6, mask);
   }
}

/**
 * Send all objects to client
 */
void ClientSession::getObjects(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   response.setField(VID_RCC, RCC_SUCCESS);
   sendMessage(response);    // Send confirmation message
   response.deleteAllFields();

   // Set sync components flag
   bool syncNodeComponents = false;
   if (request.getFieldAsBoolean(VID_SYNC_NODE_COMPONENTS))
      syncNodeComponents = true;

   // Prepare message
   response.setCode(CMD_OBJECT);

   // Overlapping synchronizations share one handoff based on earliest outstanding start
   m_pendingObjectNotificationsLock.lock();
   m_activeObjectSyncs++;
   if (!m_objectSyncHandoffPending)
   {
      m_objectSyncAccessSequence = GetAccessChangeSequence();
      m_objectSyncHandoffPending = true;
   }
   m_pendingObjectNotificationsLock.unlock();

   // Send objects, one per message
   time_t baseTimeStamp = request.getFieldAsTime(VID_TIMESTAMP);
	unique_ptr<SharedObjectArray<NetObj>> objects = g_idxObjectById.getObjects(
	   [baseTimeStamp, this] (NetObj *object) -> bool
	   {
         return !object->isUnpublished() && !object->isDeleted() &&
                (object->getTimeStamp() >= baseTimeStamp) &&
                (object->checkAccessRights(m_userId, OBJECT_ACCESS_READ) || (object->getObjectClass() == OBJECT_ZONE));
	   });
	for(int i = 0; i < objects->size(); i++)
	{
      NetObj *object = objects->get(i);
	   if (!syncNodeComponents && (object->getObjectClass() == OBJECT_INTERFACE ||
	         object->getObjectClass() == OBJECT_VPNCONNECTOR || object->getObjectClass() == OBJECT_NETWORKSERVICE))
	   {
         continue;
	   }

      // Access may have been revoked after filtering
      NetObj::AccessSnapshot access = object->getAccessSnapshot(m_userId);
      bool readable = (access.rights & OBJECT_ACCESS_READ) != 0;
      if (!readable && (object->getObjectClass() != OBJECT_ZONE))
         continue;

      object->fillMessage(&response, m_userId, readable, access);
      MaskNodeCredentials(&response, *object, access.rights);
      sendMessage(response);
      response.deleteAllFields();
	}

   // Send end of list notification
   response.setCode(CMD_OBJECT_LIST_END);
   sendMessage(&response);

   InterlockedOr(&m_flags, CSF_OBJECT_SYNC_FINISHED);
   m_pendingObjectNotificationsLock.lock();
   m_activeObjectSyncs--;
   m_pendingObjectNotificationsLock.unlock();
   completeObjectSyncHandoff();
}

/**
 * Send selected objects to client
 */
void ClientSession::getSelectedObjects(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   uint32_t options = request.getFieldAsUInt16(VID_FLAGS);

   shared_ptr<NetObj> delegateObject;
   uint32_t delegateObjectId = request.getFieldAsUInt32(VID_MAP_ID);
   if ((delegateObjectId != 0) && (options & OBJECT_SYNC_ALLOW_PARTIAL))
   {
      delegateObject = FindObjectById(delegateObjectId);
      if (delegateObject == nullptr || !delegateObject->isDelegate())
      {
         response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
         sendMessage(response);
         return;
      }
      if (!delegateObject->checkAccessRights(m_userId, OBJECT_ACCESS_READ))
      {
         writeAuditLog(AUDIT_OBJECTS, false, delegateObjectId, _T("Access denied on reading map related objects"));
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
         sendMessage(response);
         return;
      }
   }

   response.setField(VID_RCC, RCC_SUCCESS);
   sendMessage(response);    // Send confirmation message
   response.deleteAllFields();

   time_t timestamp = request.getFieldAsTime(VID_TIMESTAMP);
	IntegerArray<uint32_t> objects;
	request.getFieldAsInt32Array(VID_OBJECT_LIST, &objects);

   // Prepare message
	response.setCode((options & OBJECT_SYNC_SEND_UPDATES) ? CMD_OBJECT_UPDATE : CMD_OBJECT);

   // Send objects, one per message
   for(int i = 0; i < objects.size(); i++)
	{
		shared_ptr<NetObj> object = FindObjectById(objects.get(i));
      if ((object != nullptr) && (object->getTimeStamp() >= timestamp) && !object->isUnpublished())
      {
         NetObj::AccessSnapshot access = object->getAccessSnapshot(m_userId);
         if (access.rights & OBJECT_ACCESS_READ)
         {
            object->fillMessage(&response, m_userId, true, access);
            MaskNodeCredentials(&response, *object, access.rights);
            sendMessage(response);
            response.deleteAllFields();
         }
         else if ((delegateObject != nullptr) && delegateObject->getAsDelegate()->containsObject(object) && (access.rights & OBJECT_ACCESS_DELEGATED_READ))
         {
            object->fillMessage(&response, m_userId, false, access);
            sendMessage(response);
            response.deleteAllFields();
         }
      }
	}

   InterlockedOr(&m_flags, CSF_OBJECT_SYNC_FINISHED);

	if (options & OBJECT_SYNC_DUAL_CONFIRM)
	{
		response.setCode(CMD_REQUEST_COMPLETED);
		response.setField(VID_RCC, RCC_SUCCESS);
      sendMessage(response);
	}
}

/**
 * Query object details
 */
void ClientSession::queryObjectDetails(const NXCPMessage& request)
{
   uint32_t requestId = request.getId();
   NXCPMessage response(CMD_REQUEST_COMPLETED, requestId);

   std::function<void(int)> progressCallback = request.getFieldAsBoolean(VID_REPORT_PROGRESS) ?
      [requestId, this] (int progress) -> void
      {
         NXCPMessage msg(CMD_PROGRESS_REPORT, requestId);
         msg.setField(VID_PROGRESS, progress);
         sendMessage(msg);
      } : std::function<void(int)>();

   NXCPMessage outputMsg(CMD_EXECUTE_SCRIPT_UPDATE, requestId);
   std::function<void(const TCHAR*)> outputCallback =
      [&outputMsg, this] (const TCHAR *text) -> void
      {
         outputMsg.setField(VID_MESSAGE, text);
         sendMessage(outputMsg);
      };

   // Context object is available to query script, so user should have read access to it
   uint32_t contextObjectId = request.getFieldAsUInt32(VID_CONTEXT_OBJECT_ID);
   if (contextObjectId != 0)
   {
      shared_ptr<NetObj> contextObject = FindObjectById(contextObjectId);
      if ((contextObject == nullptr) || !contextObject->checkAccessRights(m_userId, OBJECT_ACCESS_READ))
      {
         response.setField(VID_RCC, (contextObject == nullptr) ? RCC_INVALID_OBJECT_ID : RCC_ACCESS_DENIED);
         sendMessage(response);
         return;
      }
   }

   wchar_t *query = request.getFieldAsString(VID_QUERY);
   StringList fields(request, VID_FIELD_LIST_BASE, VID_FIELDS);
   StringList orderBy(request, VID_ORDER_FIELD_LIST_BASE, VID_ORDER_FIELDS);
   StringMap inputFields(request, VID_INPUT_FIELD_BASE, VID_INPUT_FIELD_COUNT);
   wchar_t errorMessage[1024];
   StringMap metadata;
   unique_ptr<ObjectArray<ObjectQueryResult>> objects = QueryObjects(query, request.getFieldAsUInt32(VID_ROOT), m_userId,
      errorMessage, 1024, progressCallback, request.getFieldAsBoolean(VID_READ_ALL_FIELDS), &fields, &orderBy, &inputFields,
      contextObjectId, request.getFieldAsUInt32(VID_RECORD_LIMIT), &metadata, outputCallback);

   outputMsg.setEndOfSequence();
   sendMessage(outputMsg);

   if (objects != nullptr)
   {
      Buffer<uint32_t, 1024> idList(objects->size());
      uint32_t fieldId = VID_ELEMENT_LIST_BASE;
      for(int i = 0; i < objects->size(); i++)
      {
         ObjectQueryResult *curr = objects->get(i);
         idList[i] = curr->object->getId();
         curr->values->fillMessage(&response, fieldId + 1, fieldId);
         fieldId += curr->values->size() * 2 + 1;
      }
      response.setFieldFromInt32Array(VID_OBJECT_LIST, objects->size(), idList);
      metadata.fillMessage(&response, VID_METADATA_BASE, VID_METADATA_SIZE);
   }
   else
   {
      response.setField(VID_RCC, RCC_NXSL_EXECUTION_ERROR);
      response.setField(VID_ERROR_TEXT, errorMessage);
   }
   MemFree(query);

   sendMessage(response);
}

/**
 * Send pending object updates
 */
void ClientSession::sendObjectUpdates()
{
   if (isTerminated())
   {
      decRefCount();
      return;
   }

   uint32_t *idList = reinterpret_cast<uint32_t*>(alloca(m_objectNotificationBatchSize * sizeof(uint32_t)));
   bool *unverified = reinterpret_cast<bool*>(alloca(m_objectNotificationBatchSize * sizeof(bool)));
   size_t count = 0;

   m_pendingObjectNotificationsLock.lock();
   auto it = m_pendingObjectNotifications.begin();
   while(it.hasNext() && (count < m_objectNotificationBatchSize))
   {
      uint32_t id = *it.next();
      it.remove();
      unverified[count] = m_unverifiedObjectNotifications.contains(id);
      if (unverified[count])
         m_unverifiedObjectNotifications.remove(id);
      idList[count++] = id;
   }
   m_pendingObjectNotificationsLock.unlock();

   int64_t startTime = GetCurrentTimeMs();

   NXCPMessage response(CMD_OBJECT_UPDATE, 0);
   for(size_t i = 0; i < count; i++)
   {
      response.deleteAllFields();
      shared_ptr<NetObj> object = FindObjectById(idList[i]);
      NetObj::AccessSnapshot access{};
      if (object != nullptr)
         access = object->getAccessSnapshot(m_userId);
      // Zone objects are always visible (essential info sent even without read access).
      // Any other object the session can no longer read (e.g. after an ACL change) is
      // reported as removed so the client drops it from its cache. Objects queued without
      // known read access are not reported, as session's user may never have seen them.
      if ((object != nullptr) && !object->isDeleted() &&
          ((access.rights & OBJECT_ACCESS_READ) || (object->getObjectClass() == OBJECT_ZONE)))
      {
         // Zone objects might be scheduled for update without read access - in that case send essential info only
         object->fillMessage(&response, m_userId, (access.rights & OBJECT_ACCESS_READ) != 0, access);
         MaskNodeCredentials(&response, *object, access.rights);
      }
      else if (unverified[i])
      {
         continue;
      }
      else
      {
         response.setField(VID_OBJECT_ID, idList[i]);
         response.setField(VID_IS_DELETED, true);
      }
      sendMessage(response);
   }

   uint32_t elapsedTime = static_cast<uint32_t>(GetCurrentTimeMs() - startTime);
   if ((elapsedTime > 500) && ((m_objectNotificationBatchSize > 100) || (m_objectNotificationDelay < 1000)))
   {
      if (m_objectNotificationBatchSize > 100)
         m_objectNotificationBatchSize -= 100;
      if (m_objectNotificationDelay < 1000)
         m_objectNotificationDelay += 100;
      debugPrintf(4, _T("Object notification settings changed: batchSize=%u delay=%u"), static_cast<uint32_t>(m_objectNotificationBatchSize), m_objectNotificationDelay);
   }
   else if ((elapsedTime < 500) && ((m_objectNotificationBatchSize < 1000) || (m_objectNotificationDelay > 200)))
   {
      if (m_objectNotificationBatchSize < 1000)
         m_objectNotificationBatchSize += 1000;
      if (m_objectNotificationDelay > 200)
         m_objectNotificationDelay -= 100;
      debugPrintf(4, _T("Object notification settings changed: batchSize=%u delay=%u"), static_cast<uint32_t>(m_objectNotificationBatchSize), m_objectNotificationDelay);
   }

   if (count == m_objectNotificationBatchSize)
   {
      if ((getFlags() & CSF_OBJECTS_OUT_OF_SYNC) == 0)
      {
         InterlockedOr(&m_flags, CSF_OBJECTS_OUT_OF_SYNC);
         notify(NX_NOTIFY_OBJECTS_OUT_OF_SYNC);
         debugPrintf(4, _T("Objects out of sync flag set"));
      }
   }
   else
   {
      if ((getFlags() & CSF_OBJECTS_OUT_OF_SYNC) != 0)
      {
         InterlockedAnd(&m_flags, ~CSF_OBJECTS_OUT_OF_SYNC);
         notify(NX_NOTIFY_OBJECTS_IN_SYNC);
         debugPrintf(4, _T("Objects out of sync flag cleared"));
      }
   }

   m_pendingObjectNotificationsLock.lock();
   if ((m_pendingObjectNotifications.size() > 0) && !isTerminated())
   {
      ThreadPoolScheduleRelative(g_clientThreadPool, m_objectNotificationDelay, this, &ClientSession::sendObjectUpdates);
   }
   else
   {
      m_objectNotificationScheduled = false;
      decRefCount();
   }
   m_pendingObjectNotificationsLock.unlock();
}

/**
 * Schedule sending of pending object updates. Pending notifications lock must be held by caller.
 */
void ClientSession::scheduleObjectUpdatesLocked()
{
   if (!m_objectNotificationScheduled)
   {
      m_objectNotificationScheduled = true;
      incRefCount();
      ThreadPoolScheduleRelative(g_clientThreadPool, m_objectNotificationDelay, this, &ClientSession::sendObjectUpdates);
   }
}

/**
 * After full object synchronization has finished and client has subscribed to object changes, queue objects
 * with access changes made since synchronization start. Rights sent with synchronized copies of these objects may be
 * outdated, and changes made before subscription or during synchronization were not delivered or could be overtaken.
 */
void ClientSession::completeObjectSyncHandoff()
{
   m_pendingObjectNotificationsLock.lock();
   bool ready = m_objectSyncHandoffPending && (m_activeObjectSyncs == 0) && isSubscribedTo(NXC_CHANNEL_OBJECTS);
   if (ready)
      m_objectSyncHandoffPending = false;
   uint64_t sequence = m_objectSyncAccessSequence;
   m_pendingObjectNotificationsLock.unlock();
   if (!ready || (GetAccessChangeSequence() == sequence))
      return;

   SharedObjectArray<NetObj> objects(0, 64);
   g_idxObjectById.getObjects(&objects,
      [sequence] (NetObj *object) -> bool
      {
         return object->getAccessChangeSequence() > sequence;
      });
   if (objects.isEmpty())
      return;

   debugPrintf(5, L"%d object(s) with access changes during object synchronization queued for update", objects.size());
   m_pendingObjectNotificationsLock.lock();
   for(int i = 0; i < objects.size(); i++)
   {
      uint32_t id = objects.get(i)->getId();
      m_pendingObjectNotifications.put(id);
      m_unverifiedObjectNotifications.remove(id);
   }
   scheduleObjectUpdatesLocked();
   m_pendingObjectNotificationsLock.unlock();
}

/**
 * Handler for object changes
 */
void ClientSession::onObjectChange(const shared_ptr<NetObj>& object, bool accessChange)
{
   if (((getFlags() & (CSF_AUTHENTICATED | CSF_OBJECT_SYNC_FINISHED | CSF_TERMINATED | CSF_TERMINATE_REQUESTED)) != (CSF_AUTHENTICATED | CSF_OBJECT_SYNC_FINISHED)) ||
       !isSubscribedTo(NXC_CHANNEL_OBJECTS))
      return;

   // For access rights changes the object is queued unconditionally so that a session
   // losing read access can be notified to remove the object from its cache. The actual
   // full-object-vs-removal decision is made at send time in sendObjectUpdates().
   // This is called with object locks held, so read access is checked here only if it is known
   // without reading the parent list; objects with unknown access are queued as unverified.
   bool verified = true;
   if (!accessChange && !object->isDeleted() && (object->getObjectClass() != OBJECT_ZONE))
   {
      uint64_t rights;
      if (object->getKnownUserRights(m_userId, &rights))
      {
         if ((rights & OBJECT_ACCESS_READ) == 0)
            return;
      }
      else
      {
         verified = false;
      }
   }

   uint32_t id = object->getId();
   m_pendingObjectNotificationsLock.lock();
   if (verified)
   {
      m_pendingObjectNotifications.put(id);
      m_unverifiedObjectNotifications.remove(id);
   }
   else if (!m_pendingObjectNotifications.contains(id))
   {
      m_pendingObjectNotifications.put(id);
      m_unverifiedObjectNotifications.put(id);
   }
   scheduleObjectUpdatesLocked();
   m_pendingObjectNotificationsLock.unlock();
}

/**
 * Set information about conflicting nodes to VID_VALUE field
 */
static void SetNodesConflictString(NXCPMessage *msg, int32_t zoneUIN, const InetAddress& ipAddr)
{
   if (!ipAddr.isValid())
      return;

   shared_ptr<NetObj> conflictingObject = FindNodeByIP(zoneUIN, ipAddr);
   if (conflictingObject == nullptr)
      conflictingObject = FindSubnetByIP(zoneUIN, ipAddr);
   if (conflictingObject == nullptr)
      conflictingObject = FindAccessPointByIP(zoneUIN, ipAddr);
   msg->setField(VID_VALUE, (conflictingObject != nullptr) ? conflictingObject->getName() : L"");
}

/**
 * Modify object
 */
void ClientSession::modifyObject(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   uint32_t rcc = RCC_SUCCESS;
   uint32_t objectId = request.getFieldAsUInt32(VID_OBJECT_ID);
   shared_ptr<NetObj> object = FindObjectById(objectId);
   if (object != nullptr)
   {
      if (object->checkAccessRights(m_userId, OBJECT_ACCESS_MODIFY))
      {
         json_t *oldValue = object->toJson(OBJECT_JSON_SERVER_SIDE_ATTRIBUTES);

         // If user attempts to change object's ACL, check
         // if he has OBJECT_ACCESS_ACL permission
         if (request.isFieldExist(VID_ACL_SIZE))
            if (!object->checkAccessRights(m_userId, OBJECT_ACCESS_ACL))
            {
               debugPrintf(6, L"User %u does not have access control rights on object \"%s\" [%u]", m_userId, object->getName(), object->getId());
               rcc = RCC_ACCESS_DENIED;
            }

         // If allowed, change object and set completion code
         if (rcc == RCC_SUCCESS)
			{
            rcc = object->modifyFromMessage(request, this);
	         if (rcc == RCC_SUCCESS)
				{
					object->postModify();
				}
				else if (rcc == RCC_IP_ADDRESS_CONFLICT)
				{
               // Add information about conflicting nodes
               wchar_t primaryName[MAX_DNS_NAME];
               request.getFieldAsString(VID_PRIMARY_NAME, primaryName, MAX_DNS_NAME);
               int32_t zoneUIN = static_cast<Node&>(*object).getZoneUIN();
               SetNodesConflictString(&response, zoneUIN, ResolveHostName(zoneUIN, primaryName));
            }
			}
         response.setField(VID_RCC, rcc);

			if (rcc == RCC_SUCCESS)
			{
			   json_t *newValue = object->toJson(OBJECT_JSON_SERVER_SIDE_ATTRIBUTES);
			   writeAuditLogWithValues(AUDIT_OBJECTS, true, objectId, oldValue, newValue, _T("Object %s modified from client"), object->getName());
	         json_decref(newValue);
			}
			json_decref(oldValue);
      }
      else
      {
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
			writeAuditLog(AUDIT_OBJECTS, false, objectId, _T("Access denied on object modification"));
         debugPrintf(6, L"User %u does not have modification rights on object \"%s\" [%u]", m_userId, object->getName(), object->getId());
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   sendMessage(response);
}

/**
 * Enable anonymous access to object
 */
void ClientSession::enableAnonymousObjectAccess(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   uint32_t objectId = request.getFieldAsUInt32(VID_OBJECT_ID);
   shared_ptr<NetObj> object = FindObjectById(objectId);
   if (object != nullptr)
   {
      if (object->checkAccessRights(m_userId, OBJECT_ACCESS_ACL))
      {
         uint32_t uid = ResolveUserName(_T("anonymous"));
         if (uid != INVALID_UID)
         {
            bool validToken = false;

            TCHAR tokenText[64];
            if (object->getCustomAttribute(_T("$anonymousAccessToken"), tokenText, 64) != nullptr)
            {
               uint32_t tokenUserId;
               UserAuthenticationToken token = UserAuthenticationToken::parse(tokenText);
               validToken = ValidateAuthenticationToken(token, &tokenUserId);
               if (validToken && (tokenUserId != uid))
               {
                  debugPrintf(4, _T("Anonymous access token for object \"%s\" [%u] is valid but issued for incorrect user ID"), object->getName(), object->getId());
                  RevokeAuthenticationToken(token);
                  validToken = false;
               }
            }

            if (!validToken)
            {
               StringBuffer description(L"Anonymous access token for object \"");
               description.append(object->getName());
               description.append(L"\"");
               shared_ptr<AuthenticationTokenDescriptor> token = IssueAuthenticationToken(uid, 3650 * 86400, AuthenticationTokenType::PERSISTENT, description);
               if (token == nullptr)
               {
                  debugPrintf(4, L"Cannot enable anonymous access for object \"%s\" [%u] (access token cannot be issued)", object->getName(), object->getId());
                  response.setField(VID_RCC, RCC_RESOURCE_NOT_AVAILABLE);
                  sendMessage(response);
                  return;
               }
               token->token.toString(tokenText);
               token->wipeValue();
               object->setCustomAttribute(L"$anonymousAccessToken", tokenText, StateChange::CLEAR);
            }

            // Access rights are granted only after a usable token is available, so that a failed
            // request does not leave the object readable by anonymous user
            object->setUserAccess(uid, OBJECT_ACCESS_READ);

            debugPrintf(4, L"Enabled anonymous access for object \"%s\" [%u]", object->getName(), object->getId());
            writeAuditLog(AUDIT_OBJECTS, true, objectId, L"Enabled anonymous access");
            response.setField(VID_RCC, RCC_SUCCESS);
            response.setField(VID_TOKEN, tokenText);
         }
         else
         {
            debugPrintf(4, _T("Cannot enable anonymous access for object \"%s\" [%u] (user \"anonymous\" not found)"), object->getName(), object->getId());
            response.setField(VID_RCC, RCC_RESOURCE_NOT_AVAILABLE);
         }
      }
      else
      {
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
         writeAuditLog(AUDIT_OBJECTS, false, objectId, _T("Access denied on enabling anonymous access"));
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   sendMessage(response);
}

/**
 * Change management status for the object
 */
void ClientSession::changeObjectMgmtStatus(const NXCPMessage& request)
{
   NXCPMessage msg(CMD_REQUEST_COMPLETED, request.getId());

   // Get object id and check access rights
   uint32_t dwObjectId = request.getFieldAsUInt32(VID_OBJECT_ID);
   shared_ptr<NetObj> object = FindObjectById(dwObjectId);
   if (object != nullptr)
   {
      if (object->checkAccessRights(m_userId, OBJECT_ACCESS_MODIFY))
      {
			if ((object->getObjectClass() != OBJECT_TEMPLATE) &&
				 (object->getObjectClass() != OBJECT_TEMPLATEGROUP) &&
				 (object->getObjectClass() != OBJECT_TEMPLATEROOT))
			{
				bool managed = request.getFieldAsBoolean(VID_MGMT_STATUS);
				if (object->isManagementStatusChangeAllowed(managed))
				{
               object->setMgmtStatus(managed);
               msg.setField(VID_RCC, RCC_SUCCESS);
               writeAuditLog(AUDIT_OBJECTS, true, object->getId(), _T("Object %s set to %s state"), object->getName(), managed ? _T("managed") : _T("unmanaged"));
				}
				else
            {
				   debugPrintf(4, L"Attempted to change management status of object \"%s\" [%u] to %s state, but operation is not allowed", object->getName(), object->getId(), managed ? _T("managed") : _T("unmanaged"));
               msg.setField(VID_RCC, RCC_INCOMPATIBLE_OPERATION);
            }
			}
			else
			{
	         msg.setField(VID_RCC, RCC_INCOMPATIBLE_OPERATION);
			}
      }
      else
      {
         msg.setField(VID_RCC, RCC_ACCESS_DENIED);
      }
   }
   else
   {
      msg.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   // Send response
   sendMessage(msg);
}

/**
 * Enter maintenance mode for object
 */
void ClientSession::enterMaintenanceMode(const NXCPMessage& request)
{
   NXCPMessage msg(CMD_REQUEST_COMPLETED, request.getId());

   // Get object id and check access rights
   shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID));
   if (object != nullptr)
   {
      if (object->checkAccessRights(m_userId, OBJECT_ACCESS_MAINTENANCE))
      {
         if (object->isMaintenanceApplicable())
         {
            TCHAR *comments = request.getFieldAsString(VID_COMMENTS);
            object->enterMaintenanceMode(m_userId, comments);
            MemFree(comments);
            msg.setField(VID_RCC, RCC_SUCCESS);
            WriteAuditLog(AUDIT_OBJECTS, TRUE, m_userId, m_workstation, m_id, object->getId(),
               _T("Requested maintenance mode enter for object %s [%d]"), object->getName(), object->getId());
         }
         else
         {
            msg.setField(VID_RCC, RCC_INCOMPATIBLE_OPERATION);
         }
      }
      else
      {
         msg.setField(VID_RCC, RCC_ACCESS_DENIED);
         WriteAuditLog(AUDIT_OBJECTS, FALSE, m_userId, m_workstation, m_id, object->getId(),
            _T("Access denied on maintenance mode enter request for object %s [%d]"), object->getName(), object->getId());
      }
   }
   else
   {
      msg.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   sendMessage(msg);
}

/**
 * Leave maintenance mode for object
 */
void ClientSession::leaveMaintenanceMode(const NXCPMessage& request)
{
   NXCPMessage msg(CMD_REQUEST_COMPLETED, request.getId());

   // Get object id and check access rights
   shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID));
   if (object != nullptr)
   {
      if (object->checkAccessRights(m_userId, OBJECT_ACCESS_MAINTENANCE))
      {
         if (object->isMaintenanceApplicable())
         {
            object->leaveMaintenanceMode(m_userId);
            msg.setField(VID_RCC, RCC_SUCCESS);
            WriteAuditLog(AUDIT_OBJECTS, TRUE, m_userId, m_workstation, m_id, object->getId(),
               _T("Requested maintenance mode exit for object %s [%d]"), object->getName(), object->getId());
         }
         else
         {
            msg.setField(VID_RCC, RCC_INCOMPATIBLE_OPERATION);
         }
      }
      else
      {
         msg.setField(VID_RCC, RCC_ACCESS_DENIED);
         WriteAuditLog(AUDIT_OBJECTS, FALSE, m_userId, m_workstation, m_id, object->getId(),
            _T("Access denied on maintenance mode exit request for object %s [%d]"), object->getName(), object->getId());
      }
   }
   else
   {
      msg.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   sendMessage(msg);
}

/**
 * Create new object
 */
void ClientSession::createObject(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   int objectClass = request.getFieldAsUInt16(VID_OBJECT_CLASS);
   int32_t zoneUIN = request.getFieldAsUInt32(VID_ZONE_UIN);

   // Find parent object
   shared_ptr<NetObj> parent = FindObjectById(request.getFieldAsUInt32(VID_PARENT_ID));

   TCHAR nodePrimaryName[MAX_DNS_NAME];
   InetAddress ipAddr;
   bool parentAlwaysValid = false;

   if (objectClass == OBJECT_NODE)
   {
		if (request.isFieldExist(VID_PRIMARY_NAME))
		{
			request.getFieldAsString(VID_PRIMARY_NAME, nodePrimaryName, MAX_DNS_NAME);
         ipAddr = ResolveHostName(zoneUIN, nodePrimaryName);
		}
		else
		{
         ipAddr = request.getFieldAsInetAddress(VID_IP_ADDRESS);
         if (!ipAddr.isValid())
            ipAddr = InetAddress::NONE;   // node without IP address
         ipAddr.toString(nodePrimaryName);
		}
      if ((parent == nullptr) && ipAddr.isValidUnicast())
      {
         parent = FindSubnetForNode(zoneUIN, ipAddr);
         parentAlwaysValid = true;
      }
   }

   uint32_t assetId = request.getFieldAsUInt32(VID_ASSET_ID);
   shared_ptr<Asset> asset = static_pointer_cast<Asset>(FindObjectById(assetId, OBJECT_ASSET));

   // Object to link the new asset to (create + link + autofill in one request); if component serial number is given,
   // new asset will be linked to that component of the object instead of the object itself
   uint32_t linkedObjectId = (objectClass == OBJECT_ASSET) ? request.getFieldAsUInt32(VID_LINKED_OBJECT) : 0;
   shared_ptr<NetObj> linkedObject = FindObjectById(linkedObjectId);
   TCHAR componentSerial[64] = _T("");
   if (linkedObject != nullptr)
      request.getFieldAsString(VID_SERIAL_NUMBER, componentSerial, 64);

   if (((parent != nullptr) || (objectClass == OBJECT_NODE)) &&
       ((assetId == 0) || (asset != nullptr)) &&
       ((linkedObjectId == 0) || (linkedObject != nullptr)))
   {
      // User should have create access to parent object
      if ((parent != nullptr) ?
            parent->checkAccessRights(m_userId, OBJECT_ACCESS_CREATE) :
            g_entireNetwork->checkAccessRights(m_userId, OBJECT_ACCESS_CREATE))
      {
         TCHAR objectName[MAX_OBJECT_NAME];
         request.getFieldAsString(VID_OBJECT_NAME, objectName, MAX_OBJECT_NAME);

         // Do additional checks
         uint32_t rcc = RCC_SUCCESS;

         // Parent object should be of valid type
         // If asset ID is set then class should be valid target for linking asset
         if ((!parentAlwaysValid && !IsValidParentClass(objectClass, (parent != nullptr) ? parent->getObjectClass() : -1)) ||
             ((assetId != 0) && !IsValidAssetLinkTargetClass(objectClass)))
         {
            debugPrintf(4, _T("Creation of object \"%s\" of class %d under %s [%u] failed (incompatible operation)"), objectName, objectClass,
                  (parent != nullptr) ? parent->getName() : _T("<no parent>"), (parent != nullptr) ? parent->getId() : 0);
            rcc = RCC_INCOMPATIBLE_OPERATION;
         }

         // Object to be linked to the new asset should be of valid class and user should have modify access to it
         // (as well as to the asset currently linked to that object, because it will be unlinked). For component link
         // object should be a node and component with given serial number should be present in its inventory.
         if ((rcc == RCC_SUCCESS) && (linkedObject != nullptr))
         {
            if (componentSerial[0] != 0)
            {
               if (linkedObject->getObjectClass() != OBJECT_NODE)
               {
                  debugPrintf(4, L"Creation of asset object \"%s\" failed (object %s [%u] is not a node and cannot have component assets)",
                        objectName, linkedObject->getName(), linkedObject->getId());
                  rcc = RCC_INCOMPATIBLE_OPERATION;
               }
               else if (!static_cast<Node&>(*linkedObject).hasComponent(componentSerial))
               {
                  debugPrintf(4, L"Creation of asset object \"%s\" failed (component with serial number %s not found on node %s [%u])",
                        objectName, componentSerial, linkedObject->getName(), linkedObject->getId());
                  response.setField(VID_ERROR_TEXT, StringBuffer(L"Component with serial number ").append(componentSerial).append(L" not found in node inventory"));
                  rcc = RCC_INVALID_ARGUMENT;
               }
               else if (!linkedObject->checkAccessRights(m_userId, OBJECT_ACCESS_MODIFY))
               {
                  writeAuditLog(AUDIT_OBJECTS, false, linkedObject->getId(), L"Access denied on linking component %s of this object to new asset \"%s\"", componentSerial, objectName);
                  rcc = RCC_ACCESS_DENIED;
               }
            }
            else if (IsValidAssetLinkTargetClass(linkedObject->getObjectClass()))
            {
               shared_ptr<NetObj> oldAsset = FindObjectById(linkedObject->getAssetId(), OBJECT_ASSET);
               if (!linkedObject->checkAccessRights(m_userId, OBJECT_ACCESS_MODIFY) ||
                   ((oldAsset != nullptr) && !oldAsset->checkAccessRights(m_userId, OBJECT_ACCESS_MODIFY)))
               {
                  writeAuditLog(AUDIT_OBJECTS, false, linkedObject->getId(), L"Access denied on linking this object to new asset \"%s\"", objectName);
                  rcc = RCC_ACCESS_DENIED;
               }
            }
            else
            {
               debugPrintf(4, L"Creation of asset object \"%s\" failed (object %s [%u] cannot be linked to an asset)",
                     objectName, linkedObject->getName(), linkedObject->getId());
               rcc = RCC_INCOMPATIBLE_OPERATION;
            }
         }

         // Existing asset to be linked to the new object will be moved from object it is currently linked to,
         // so user should have modify access to both asset and that object
         if ((rcc == RCC_SUCCESS) && (asset != nullptr))
         {
            shared_ptr<NetObj> oldTarget = FindObjectById(asset->getLinkedObjectId());
            if (!asset->checkAccessRights(m_userId, OBJECT_ACCESS_MODIFY) ||
                ((oldTarget != nullptr) && !oldTarget->checkAccessRights(m_userId, OBJECT_ACCESS_MODIFY)))
            {
               writeAuditLog(AUDIT_OBJECTS, false, asset->getId(), L"Access denied on linking this asset to new object \"%s\"", objectName);
               rcc = RCC_ACCESS_DENIED;
            }
         }

         // User should have read access to chassis controller node
         if ((rcc == RCC_SUCCESS) && (objectClass == OBJECT_CHASSIS) && (request.getFieldAsUInt32(VID_CONTROLLER_ID) != 0))
         {
            rcc = CheckSourceNodeAccess(request.getFieldAsUInt32(VID_CONTROLLER_ID), m_userId);
            if (rcc == RCC_ACCESS_DENIED)
               writeAuditLog(AUDIT_OBJECTS, false, request.getFieldAsUInt32(VID_CONTROLLER_ID), L"Access denied on using this node as controller for new chassis \"%s\"", objectName);
         }

         // Check zone (-1 on a traffic observer means "match hosts in all zones")
         if ((rcc == RCC_SUCCESS) && IsZoningEnabled() && (zoneUIN != 0) && (objectClass != OBJECT_ZONE) &&
             !((objectClass == OBJECT_TRAFFICOBSERVER) && (zoneUIN == -1)) && (FindZoneByUIN(zoneUIN) == nullptr))
         {
            debugPrintf(4, _T("Creation of object \"%s\" of class %d under %s [%u] failed (invalid zone UIN %d)"), objectName, objectClass,
                  (parent != nullptr) ? parent->getName() : _T("<no parent>"), (parent != nullptr) ? parent->getId() : 0, zoneUIN);
            rcc = RCC_INVALID_ZONE_ID;
         }

         // Check if all mandatory asset properties are set and are valid
         StringMap assetProperties;
         if ((rcc == RCC_SUCCESS) && (objectClass == OBJECT_ASSET))
         {
            assetProperties.addAllFromMessage(request, VID_ASSET_PROPERTIES_BASE, VID_NUM_ASSET_PROPERTIES);
            unique_ptr<StringSet> mandatoryAttributes = GetAssetAttributeNames(true);
            for(const TCHAR *a : *mandatoryAttributes)
            {
               if (!assetProperties.contains(a))
               {
                  debugPrintf(4, _T("Creation of asset object \"%s\" under %s [%u] failed (mandatory attribute \"%s\" missing)"), objectName,
                        (parent != nullptr) ? parent->getName() : _T("<no parent>"), (parent != nullptr) ? parent->getId() : 0, a);
                  rcc = RCC_MANDATORY_ATTRIBUTE_MISSING;
                  break;
               }
            }
            for (KeyValuePair<const TCHAR> *entry : assetProperties)
            {
               std::pair<uint32_t, String> result = ValidateAssetPropertyValue(entry->key, entry->value);
               if (result.first != RCC_SUCCESS)
               {
                  rcc = result.first;
                  response.setField(VID_ERROR_TEXT, result.second);
                  break;
               }
            }
         }

#if WITH_PRIVATE_EXTENSIONS || (defined(_WIN32) && !defined(WIN32_UNRESTRICTED_BUILD))
         if ((rcc == RCC_SUCCESS) && (objectClass == OBJECT_NODE) && !(g_flags & AF_UNLIMITED_NODES) && (g_idxNodeById.size() >= GetMaxAllowedNodeCount()))
         {
            // Re-read license keys from the database in case a new license was added at runtime
            CheckNodeCountRestrictions();

            int maxNodes = GetMaxAllowedNodeCount();
            int count = 0;
            g_idxNodeById.forEach(
               [&count](NetObj *node) -> EnumerationCallbackResult
            {
               if (node->getStatus() != STATUS_UNMANAGED)
                  count++;
               return _CONTINUE;
            });
            if (count >= maxNodes)
            {
               debugPrintf(4, _T("Creation of node \"%s\" blocked by license check"), objectName);
               rcc = RCC_LICENSE_VIOLATION;
            }
         }
#endif

         if ((rcc == RCC_SUCCESS) &&
             (((objectClass == OBJECT_FACILITY) && !Facility::validateAttributes(request)) ||
              ((objectClass == OBJECT_POWERDOMAIN) && !PowerDomain::validateAttributes(request)) ||
              ((objectClass == OBJECT_COOLINGZONE) && !CoolingZone::validateAttributes(request)) ||
              ((objectClass == OBJECT_NETWORKSERVICE) && !NetworkService::validateAttributes(request))))
         {
            debugPrintf(4, _T("Creation of object \"%s\" of class %d failed (invalid class-specific attributes)"), objectName, objectClass);
            rcc = RCC_INVALID_ARGUMENT;
         }

         // Do additional validation by modules
         if (rcc == RCC_SUCCESS)
         {
            ENUMERATE_MODULES(pfValidateObjectCreation)
            {
               rcc = CURRENT_MODULE.pfValidateObjectCreation(objectClass, objectName, ipAddr, zoneUIN, request);
               if (rcc != RCC_SUCCESS)
               {
                  debugPrintf(4, _T("Creation of object \"%s\" of class %d blocked by module %s (RCC=%u)"), objectName, objectClass, CURRENT_MODULE.name, rcc);
                  break;
               }
            }
         }

         if (rcc == RCC_SUCCESS)
         {
            // Create new object
            shared_ptr<NetObj> object;
            uint32_t nodeCreateRCC = RCC_OBJECT_CREATION_FAILED;
            TCHAR deviceId[MAX_OBJECT_NAME];
            switch(objectClass)
            {
               case OBJECT_ASSET:
                  object = make_shared<Asset>(objectName, assetProperties);
                  NetObjInsert(object, true, false);
                  object->calculateCompoundStatus();  // Force status change to NORMAL
                  break;
               case OBJECT_ASSETGROUP:
                  object = make_shared<AssetGroup>(objectName);
                  NetObjInsert(object, true, false);
                  object->calculateCompoundStatus();  // Force status change to NORMAL
                  break;
               case OBJECT_BUSINESSSERVICEPROTO:
                  object = make_shared<BusinessServicePrototype>(objectName, request.getFieldAsUInt32(VID_INSTD_METHOD));
                  NetObjInsert(object, true, false);
                  break;
               case OBJECT_BUSINESSSERVICE:
                  object = make_shared<BusinessService>(objectName);
                  NetObjInsert(object, true, false);
                  break;
               case OBJECT_CHASSIS:
                  object = make_shared<Chassis>(objectName, request.getFieldAsUInt32(VID_CONTROLLER_ID));
                  NetObjInsert(object, true, false);
                  break;
               case OBJECT_CIRCUIT:
                  object = make_shared<Circuit>(objectName);
                  NetObjInsert(object, true, false);
                  break;
               case OBJECT_CLUSTER:
                  object = make_shared<Cluster>(objectName, zoneUIN);
                  NetObjInsert(object, true, false);
                  break;
               case OBJECT_COLLECTOR:
                  object = make_shared<Collector>(objectName);
                  NetObjInsert(object, true, false);
                  object->calculateCompoundStatus();  // Force status change to NORMAL
                  break;
               case OBJECT_COOLINGZONE:
                  object = make_shared<CoolingZone>(objectName, request);
                  NetObjInsert(object, true, false);
                  object->calculateCompoundStatus();  // Force status change to NORMAL
                  break;
               case OBJECT_ROOM:
                  object = make_shared<Room>(objectName, request);
                  NetObjInsert(object, true, false);
                  object->calculateCompoundStatus();  // Force status change to NORMAL
                  break;
               case OBJECT_FACILITY:
                  object = make_shared<Facility>(objectName, request);
                  NetObjInsert(object, true, false);
                  object->calculateCompoundStatus();  // Force status change to NORMAL
                  break;
               case OBJECT_POWERDOMAIN:
                  object = make_shared<PowerDomain>(objectName, request);
                  NetObjInsert(object, true, false);
                  object->calculateCompoundStatus();  // Force status change to NORMAL
                  break;
               case OBJECT_CONDITION:
                  object = make_shared<ConditionObject>(true);
                  object->setName(objectName);
                  NetObjInsert(object, true, false);
                  break;
               case OBJECT_CONTAINER:
                  object = make_shared<Container>(objectName);
                  NetObjInsert(object, true, false);
                  object->calculateCompoundStatus();  // Force status change to NORMAL
                  break;
               case OBJECT_DASHBOARD:
                  object = make_shared<Dashboard>(objectName);
                  NetObjInsert(object, true, false);
                  break;
               case OBJECT_DASHBOARDTEMPLATE:
                  object = make_shared<DashboardTemplate>(objectName);
                  NetObjInsert(object, true, false);
                  break;
               case OBJECT_DASHBOARDGROUP:
                  object = make_shared<DashboardGroup>(objectName);
                  NetObjInsert(object, true, false);
                  object->calculateCompoundStatus();
                  break;
               case OBJECT_INTERFACE:
                  {
                     InterfaceInfo ifInfo(request.getFieldAsUInt32(VID_IF_INDEX));
                     _tcslcpy(ifInfo.name, objectName, MAX_DB_STRING);
                     InetAddress addr = request.getFieldAsInetAddress(VID_IP_ADDRESS);
                     if (addr.isValidUnicast())
                        ifInfo.ipAddrList.add(addr);
                     ifInfo.type = request.getFieldAsUInt32(VID_IF_TYPE);
                     request.getFieldAsBinary(VID_MAC_ADDR, ifInfo.macAddr, MAC_ADDR_LENGTH);
                     if (request.getFieldAsBoolean(VID_IS_PHYS_PORT))
                     {
                        // Lane is optional and should be within 0..127 range; port is considered not split otherwise
                        int32_t lane = request.isFieldExist(VID_PHY_LANE) ? request.getFieldAsInt32(VID_PHY_LANE) : INTERFACE_LANE_NONE;
                        ifInfo.setPhysicalLocation(request.getFieldAsUInt32(VID_PHY_CHASSIS), request.getFieldAsUInt32(VID_PHY_MODULE),
                           request.getFieldAsUInt32(VID_PHY_PIC), request.getFieldAsUInt32(VID_PHY_PORT),
                           ((lane >= 0) && (lane <= 127)) ? static_cast<int8_t>(lane) : INTERFACE_LANE_NONE);
                     }
                     object = static_cast<Node&>(*parent).createNewInterface(&ifInfo, true, false);
                  }
                  break;
               case OBJECT_MOBILEDEVICE:
                  request.getFieldAsString(VID_DEVICE_ID, deviceId, MAX_OBJECT_NAME);
                  object = make_shared<MobileDevice>(objectName, deviceId);
                  NetObjInsert(object, true, false);
                  break;
               case OBJECT_SENSOR:
                  object = make_shared<Sensor>(objectName, request);
                  NetObjInsert(object, true, false);
                  break;
               case OBJECT_CLOUDDOMAIN:
                  object = make_shared<CloudDomain>(objectName, request);
                  NetObjInsert(object, true, false);
                  break;
               case OBJECT_TRAFFICOBSERVER:
                  object = make_shared<TrafficObserver>(objectName, request);
                  NetObjInsert(object, true, false);
                  break;
               case OBJECT_NETWORKMAP:
                  {
                     IntegerArray<uint32_t> seeds;
                     request.getFieldAsInt32Array(VID_SEED_OBJECTS, &seeds);
                     auto netmap = make_shared<NetworkMap>((int)request.getFieldAsUInt16(VID_MAP_TYPE), seeds);
                     netmap->setName(objectName);
                     if (request.isFieldExist(VID_MAP_CANVAS_TYPE))
                        netmap->setCanvasType(static_cast<MapCanvasType>(request.getFieldAsUInt16(VID_MAP_CANVAS_TYPE)));
                     object = netmap;
                     NetObjInsert(object, true, false);
                  }
                  break;
               case OBJECT_NETWORKMAPGROUP:
                  object = make_shared<NetworkMapGroup>(objectName);
                  NetObjInsert(object, true, false);
                  object->calculateCompoundStatus();  // Force status change to NORMAL
                  break;
               case OBJECT_NETWORKSERVICE:
                  object = make_shared<NetworkService>(request.getFieldAsInt16(VID_SERVICE_TYPE),
                                              request.getFieldAsUInt16(VID_IP_PROTO),
                                              request.getFieldAsUInt16(VID_IP_PORT),
                                              request.getFieldAsString(VID_SERVICE_REQUEST),
                                              request.getFieldAsString(VID_SERVICE_RESPONSE),
                                              static_pointer_cast<Node>(parent));
                  object->setName(objectName);
                  NetObjInsert(object, true, false);
                  break;
               case OBJECT_NODE:
               {
                  NewNodeData newNodeData(request, ipAddr);
                  if ((parent != nullptr) && (parent->getObjectClass() == OBJECT_CLUSTER))
                     newNodeData.cluster = static_pointer_cast<Cluster>(parent);
                  object = PollNewNode(&newNodeData, &nodeCreateRCC);
                  if (object != nullptr)
                  {
                     static_cast<Node&>(*object).setPrimaryHostName(nodePrimaryName);
                  }
                  break;
               }
               case OBJECT_RACK:
                  object = make_shared<Rack>(objectName, (int)request.getFieldAsUInt16(VID_HEIGHT), request.getFieldAsInt32(VID_WIDTH), request.getFieldAsInt32(VID_DEPTH));
                  NetObjInsert(object, true, false);
                  break;
               case OBJECT_SUBNET:
               {
                  auto ipAddr = request.getFieldAsInetAddress(VID_IP_ADDRESS);
                  IntegerArray<uint32_t> objects = CheckSubnetOverlap(ipAddr, zoneUIN);
                  if (objects.size() > 0)
                  {
                     response.setFieldFromInt32Array(VID_OBJECT_LIST, objects);
                  }
                  else
                  {
                     object = make_shared<Subnet>(objectName, ipAddr, zoneUIN);
                     NetObjInsert(object, true, false);
                  }
                  break;
               }
               case OBJECT_TEMPLATE:
                  object = make_shared<Template>(objectName);
                  NetObjInsert(object, true, false);
                  object->calculateCompoundStatus();  // Force status change to NORMAL
                  break;
               case OBJECT_TEMPLATEGROUP:
                  object = make_shared<TemplateGroup>(objectName);
                  NetObjInsert(object, true, false);
                  object->calculateCompoundStatus();	// Force status change to NORMAL
                  break;
               case OBJECT_VPNCONNECTOR:
                  object = make_shared<VPNConnector>(true);
                  object->setName(objectName);
                  NetObjInsert(object, true, false);
                  break;
               case OBJECT_WIRELESSDOMAIN:
                  object = make_shared<WirelessDomain>(objectName);
                  NetObjInsert(object, true, false);
                  break;
               case OBJECT_ZONE:
                  if (zoneUIN == 0)
                     zoneUIN = FindUnusedZoneUIN();
                  if ((zoneUIN > 0) && (zoneUIN != ALL_ZONES) && (FindZoneByUIN(zoneUIN) == nullptr))
                  {
                     object = make_shared<Zone>(zoneUIN, objectName);
                     NetObjInsert(object, true, false);
                  }
                  break;
               default:
                  // Try to create unknown classes by modules
                  ENUMERATE_MODULES(pfCreateObject)
                  {
                     object = CURRENT_MODULE.pfCreateObject(objectClass, objectName, parent, request);
                     if (object != nullptr)
                        break;
                  }
                  break;
            }

            // If creation was successful do binding and set comments if needed
            if (object != nullptr)
            {
               if ((parent != nullptr) &&          // parent can be nullptr for nodes
                   (objectClass != OBJECT_INTERFACE)) // interface already linked by Node::createNewInterface
               {
                  NetObj::linkObjects(parent, object);
                  parent->calculateCompoundStatus();
                  if (parent->getObjectClass() == OBJECT_CLUSTER)
                  {
                     static_cast<Cluster&>(*parent).applyToTarget(static_pointer_cast<DataCollectionTarget>(object));
                  }
                  else if ((object->getObjectClass() == OBJECT_NETWORKSERVICE) && request.getFieldAsBoolean(VID_CREATE_STATUS_DCI))
                  {
                     TCHAR dciName[MAX_DB_STRING], dciDescription[MAX_DB_STRING];
                     _sntprintf(dciName, MAX_DB_STRING, _T("ChildStatus(%d)"), object->getId());
                     _sntprintf(dciDescription, MAX_DB_STRING, _T("Status of network service %s"), object->getName());
                     static_cast<Node&>(*parent).addDCObject(new DCItem(CreateUniqueId(IDG_ITEM), dciName, DS_INTERNAL, DCI_DT_INT,
                           DC_POLLING_SCHEDULE_DEFAULT, nullptr, DC_RETENTION_POLICY, nullptr, static_pointer_cast<Node>(parent),
                           dciDescription));
                  }
                  else if (object->getObjectClass() == OBJECT_ASSET)
                  {
                     for (KeyValuePair<const TCHAR> *pair : assetProperties)
                        WriteAssetChangeLog(object->getId(), pair->key, AssetOperation::Create, nullptr, pair->value, m_userId, 0);
                  }
               }

               TCHAR *comments = request.getFieldAsString(VID_COMMENTS);
               if (comments != nullptr)
               {
                  object->setComments(comments);
                  MemFree(comments);
               }

               if (request.isFieldExist(VID_ALIAS))
               {
                  TCHAR alias[MAX_OBJECT_ALIAS_LEN];
                  request.getFieldAsString(VID_ALIAS, alias, MAX_OBJECT_ALIAS_LEN);
                  object->setAlias(alias);
               }

               json_t *objData = object->toJson(OBJECT_JSON_SERVER_SIDE_ATTRIBUTES);
               WriteAuditLogWithJsonValues(AUDIT_OBJECTS, true, m_userId, m_workstation, m_id, object->getId(), nullptr, objData,
                     _T("Object %s created (class %s)"), object->getName(), object->getObjectClassName());
               json_decref(objData);

               if (asset != nullptr)
               {
                  LinkAsset(asset.get(), object.get(), nullptr, this);
               }

               if (linkedObject != nullptr)
               {
                  shared_ptr<Asset> newAsset = static_pointer_cast<Asset>(object);
                  std::pair<uint32_t, String> result = UpdateAssetIdentification(newAsset.get(), linkedObject.get(), componentSerial, m_userId);
                  if (result.first != RCC_SUCCESS)
                  {
                     // Not a fatal error - asset is already created from validated properties, so link it anyway
                     debugPrintf(4, L"Cannot update identification of new asset \"%s\" [%u] from object %s [%u] (%s)",
                           newAsset->getName(), newAsset->getId(), linkedObject->getName(), linkedObject->getId(), result.second.cstr());
                  }
                  LinkAsset(newAsset.get(), linkedObject.get(), componentSerial, this);
                  newAsset->autoFillProperties();
               }

               object->publish();
               response.setField(VID_RCC, RCC_SUCCESS);
               response.setField(VID_OBJECT_ID, object->getId());
            }
            else
            {
               if (objectClass == OBJECT_NODE)
               {
                  response.setField(VID_RCC, nodeCreateRCC);
                  if (nodeCreateRCC == RCC_IP_ADDRESS_CONFLICT)
                     SetNodesConflictString(&response, zoneUIN, ipAddr);
               }
               else if (objectClass == OBJECT_ZONE)
               {
                  response.setField(VID_RCC, RCC_ZONE_ID_ALREADY_IN_USE);
               }
               else if (objectClass == OBJECT_SUBNET)
               {
                  response.setField(VID_RCC, RCC_SUBNET_OVERLAP);
               }
               else
               {
                  response.setField(VID_RCC, RCC_OBJECT_CREATION_FAILED);
               }
            }
         }
         else
         {
            response.setField(VID_RCC, rcc);
         }
      }
      else
      {
         writeAuditLog(AUDIT_OBJECTS, false, (parent != nullptr) ? parent->getId() : 0, _T("Access denied on new object creation"));
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   sendMessage(response);
}

/**
 * Add cluster node
 */
void ClientSession::addClusterNode(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   shared_ptr<NetObj> cluster = FindObjectById(request.getFieldAsUInt32(VID_PARENT_ID));
   shared_ptr<NetObj> node = FindObjectById(request.getFieldAsUInt32(VID_CHILD_ID));
	if ((cluster != nullptr) && (node != nullptr))
	{
		if ((cluster->getObjectClass() == OBJECT_CLUSTER) && (node->getObjectClass() == OBJECT_NODE))
		{
		   shared_ptr<Cluster> currentCluster = static_cast<Node&>(*node).getCluster();
			if (currentCluster == nullptr)
			{
				if (cluster->checkAccessRights(m_userId, OBJECT_ACCESS_MODIFY) &&
					 node->checkAccessRights(m_userId, OBJECT_ACCESS_MODIFY))
				{
				   if (static_cast<Cluster&>(*cluster).addNode(static_pointer_cast<Node>(node)))
				   {
                  response.setField(VID_RCC, RCC_SUCCESS);
                  writeAuditLog(AUDIT_OBJECTS, true, cluster->getId(), _T("Node %s [%u] added to cluster %s [%u]"), node->getName(), node->getId(), cluster->getName(), cluster->getId());
				   }
				   else
				   {
	               response.setField(VID_RCC, RCC_ZONE_MISMATCH);
				   }
				}
				else
				{
					response.setField(VID_RCC, RCC_ACCESS_DENIED);
					writeAuditLog(AUDIT_OBJECTS, false, cluster->getId(), _T("Access denied on adding node %s [%u] to cluster %s [%u]"), node->getName(), node->getId(), cluster->getName(), cluster->getId());
				}
			}
			else
			{
			   if (currentCluster->getId() == cluster->getId())
			   {
               response.setField(VID_RCC, RCC_SUCCESS);
			   }
			   else
			   {
			      response.setField(VID_RCC, RCC_CLUSTER_MEMBER_ALREADY);
			   }
			}
		}
		else
		{
			response.setField(VID_RCC, RCC_INCOMPATIBLE_OPERATION);
		}
	}
	else
	{
		response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
	}

   sendMessage(response);
}

/**
 * Add controller to wireless domain node
 */
void ClientSession::addWirelessDomainController(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   shared_ptr<NetObj> domain = FindObjectById(request.getFieldAsUInt32(VID_DOMAIN_ID));
   shared_ptr<NetObj> node = FindObjectById(request.getFieldAsUInt32(VID_NODE_ID));
   if ((domain != nullptr) && (node != nullptr))
   {
      if ((domain->getObjectClass() == OBJECT_WIRELESSDOMAIN) && (node->getObjectClass() == OBJECT_NODE))
      {
         shared_ptr<WirelessDomain> currentDomain = static_cast<Node&>(*node).getWirelessDomain();
         if (currentDomain == nullptr)
         {
            if (domain->checkAccessRights(m_userId, OBJECT_ACCESS_MODIFY) && node->checkAccessRights(m_userId, OBJECT_ACCESS_MODIFY))
            {
               static_cast<WirelessDomain&>(*domain).addController(static_pointer_cast<Node>(node));
               response.setField(VID_RCC, RCC_SUCCESS);
               writeAuditLog(AUDIT_OBJECTS, true, domain->getId(), _T("Node %s [%u] added to wireless domain %s [%u]"), node->getName(), node->getId(), domain->getName(), domain->getId());
            }
            else
            {
               response.setField(VID_RCC, RCC_ACCESS_DENIED);
               writeAuditLog(AUDIT_OBJECTS, false, domain->getId(), _T("Access denied on adding node %s [%u] to wireless domain %s [%u]"), node->getName(), node->getId(), domain->getName(), domain->getId());
            }
         }
         else
         {
            if (currentDomain->getId() == domain->getId())
            {
               response.setField(VID_RCC, RCC_SUCCESS);
            }
            else
            {
               response.setField(VID_RCC, RCC_DOMAIN_MEMBER_ALREADY);
            }
         }
      }
      else
      {
         response.setField(VID_RCC, RCC_INCOMPATIBLE_OPERATION);
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   sendMessage(response);
}

/**
 * Bind/unbind object
 */
void ClientSession::changeObjectBinding(const NXCPMessage& request, bool bind)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   // Get parent and child objects
   shared_ptr<NetObj> parent = FindObjectById(request.getFieldAsUInt32(VID_PARENT_ID));
   shared_ptr<NetObj> child = FindObjectById(request.getFieldAsUInt32(VID_CHILD_ID));

   // Check access rights and change binding
   if ((parent != nullptr) && (child != nullptr))
   {
      // User should have modify access to both objects
      if ((parent->checkAccessRights(m_userId, OBJECT_ACCESS_MODIFY) ||
            (parent->checkAccessRights(m_userId, OBJECT_ACCESS_READ) && (parent->getObjectClass() == OBJECT_TEMPLATE))) &&
          child->checkAccessRights(m_userId, OBJECT_ACCESS_MODIFY))
      {
         // Parent object should be container or service root,
			// or template group/root for templates and template groups
         // For unbind, it can also be template or cluster
         SharedString conflictingTemplateName;
         uint32_t rcc = ChangeObjectBinding(parent, child, bind,
               request.getFieldAsBoolean(VID_FORCE_APPLY), request.getFieldAsBoolean(VID_REMOVE_DCI),
               this, &conflictingTemplateName);
         response.setField(VID_RCC, rcc);
         if (rcc == RCC_TEMPLATE_EXCLUSION_CONFLICT)
            response.setField(VID_ERROR_TEXT, conflictingTemplateName);
      }
      else
      {
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   sendMessage(response);
}

/**
 * Move object from one parent to another
 */
void ClientSession::moveObject(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID));
   shared_ptr<NetObj> oldParent = FindObjectById(request.getFieldAsUInt32(VID_SOURCE_OBJECT_ID));
   shared_ptr<NetObj> newParent = FindObjectById(request.getFieldAsUInt32(VID_DESTINATION_OBJECT_ID));
   if ((object != nullptr) && (oldParent != nullptr) && (newParent != nullptr))
   {
      // User should have modify access to object and both parents
      if (object->checkAccessRights(m_userId, OBJECT_ACCESS_MODIFY) &&
          oldParent->checkAccessRights(m_userId, OBJECT_ACCESS_MODIFY) &&
          newParent->checkAccessRights(m_userId, OBJECT_ACCESS_MODIFY))
      {
         response.setField(VID_RCC, MoveObject(object, oldParent, newParent, this));
      }
      else
      {
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
         writeAuditLog(AUDIT_OBJECTS, false, object->getId(), L"Access denied on moving object %s [%u] from %s [%u] to %s [%u]",
               object->getName(), object->getId(), oldParent->getName(), oldParent->getId(), newParent->getName(), newParent->getId());
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   sendMessage(response);
}

/**
 * Worker thread for object deletion
 */
static void DeleteObjectWorker(const shared_ptr<NetObj>& object)
{
	object->deleteObject();
}

/**
 * Delete object
 */
void ClientSession::deleteObject(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   // Find object to be deleted
   shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID));
   if (object != nullptr)
   {
      uint32_t rcc = object->checkAccessRights(m_userId, OBJECT_ACCESS_DELETE) ? ValidateObjectDeletion(*object) : RCC_ACCESS_DENIED;
      if (rcc == RCC_SUCCESS)
      {
         // For templates and clusters, set the DCI removal option before deletion
         if (object->getObjectClass() == OBJECT_TEMPLATE)
         {
            bool removeDCI = request.isFieldExist(VID_REMOVE_DCI) ? request.getFieldAsBoolean(VID_REMOVE_DCI) : true;
            static_cast<Template&>(*object).setRemoveDCIOnDelete(removeDCI);
         }
         else if (object->getObjectClass() == OBJECT_CLUSTER)
         {
            bool removeDCI = request.isFieldExist(VID_REMOVE_DCI) ? request.getFieldAsBoolean(VID_REMOVE_DCI) : true;
            static_cast<Cluster&>(*object).setRemoveDCIOnDelete(removeDCI);
         }
         ThreadPoolExecuteSerialized(g_clientThreadPool, L"DeleteObject", DeleteObjectWorker, object);
         WriteAuditLog(AUDIT_OBJECTS, true, m_userId, m_workstation, m_id, object->getId(), L"Object %s deleted", object->getName());
      }
      else if (rcc == RCC_ACCESS_DENIED)
      {
         WriteAuditLog(AUDIT_OBJECTS, false, m_userId, m_workstation, m_id, object->getId(), L"Access denied on delete object %s", object->getName());
      }
      response.setField(VID_RCC, rcc);
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   sendMessage(response);
}

/**
 * Decommission node - mark for deletion by housekeeper
 */
void ClientSession::decommissionNode(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID));
   if (object != nullptr)
   {
      if (object->getId() >= 10)
      {
         // Use same access rights as delete
         if (object->checkAccessRights(m_userId, OBJECT_ACCESS_DELETE))
         {
            if (object->getObjectClass() == OBJECT_NODE)
            {
               time_t expirationTime = static_cast<time_t>(request.getFieldAsInt64(VID_DECOMMISSION_TIME));
               bool clearIpAddresses = request.getFieldAsBoolean(VID_CLEAR_IP_ADDRESSES);
               if (expirationTime > 0)
               {
                  static_cast<Node*>(object.get())->decommission(expirationTime, clearIpAddresses);
                  response.setField(VID_RCC, RCC_SUCCESS);
                  writeAuditLog(AUDIT_OBJECTS, true, object->getId(),
                     _T("Node %s decommissioned, expiration time %u, clear IP addresses: %s"),
                     object->getName(), static_cast<uint32_t>(expirationTime), clearIpAddresses ? _T("yes") : _T("no"));
               }
               else
               {
                  response.setField(VID_RCC, RCC_INVALID_ARGUMENT);
               }
            }
            else
            {
               response.setField(VID_RCC, RCC_INCOMPATIBLE_OPERATION);
            }
         }
         else
         {
            response.setField(VID_RCC, RCC_ACCESS_DENIED);
            WriteAuditLog(AUDIT_OBJECTS, FALSE, m_userId, m_workstation, m_id, object->getId(),
               _T("Access denied on decommission node %s"), object->getName());
         }
      }
      else
      {
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   sendMessage(response);
}

/**
 * Poll output writer that sends poll output to client as CMD_POLLING_INFO messages
 */
class ClientSessionPollOutputWriter : public PollOutputWriter
{
private:
   ClientSession *m_session;
   uint32_t m_requestId;

public:
   ClientSessionPollOutputWriter(ClientSession *session, uint32_t requestId)
   {
      m_session = session;
      m_requestId = requestId;
   }

   virtual void write(PollOutputLevel level, const wchar_t *text) override;
};

/**
 * Send poll output message to client. Client expects message level as marker character 0x7F followed by
 * level code at the beginning of the text, and line terminator at the end.
 */
void ClientSessionPollOutputWriter::write(PollOutputLevel level, const wchar_t *text)
{
   StringBuffer line;
   switch(level)
   {
      case PollOutputLevel::INFO:
         line.append(L'\x7F');
         line.append(L'i');
         break;
      case PollOutputLevel::WARNING:
         line.append(L'\x7F');
         line.append(L'w');
         break;
      case PollOutputLevel::FAILURE:
         line.append(L'\x7F');
         line.append(L'e');
         break;
      default:
         break;
   }
   line.append(text);
   line.append(L"\r\n");

   NXCPMessage msg(CMD_POLLING_INFO, m_requestId);
   msg.setField(VID_RCC, RCC_OPERATION_IN_PROGRESS);
   msg.setField(VID_POLLER_MESSAGE, line);
   m_session->sendMessage(msg);
}

/**
 * Perform a forced object poll
 */
void ClientSession::forcedObjectPoll(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   ClientSessionPollOutputWriter output(this, request.getId());

   int pollType = request.getFieldAsUInt16(VID_POLL_TYPE);
   shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID));
   uint32_t rcc = (object != nullptr) ? ValidateForcedPoll(*object, pollType, m_userId) : RCC_INVALID_OBJECT_ID;
   if (rcc == RCC_SUCCESS)
      output.write(PollOutputLevel::NORMAL, L"Poll request accepted, waiting for outstanding polling requests to complete...");
   response.setField(VID_RCC, rcc);
   sendMessage(response);

   if (rcc == RCC_SUCCESS)
   {
      ExecuteForcedPoll(object, pollType, &output);

      NXCPMessage msg(CMD_POLLING_INFO, request.getId());
      msg.setField(VID_RCC, RCC_SUCCESS);
      sendMessage(msg);
   }
}

/**
 * Wake up node
 */
void ClientSession::onWakeUpNode(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   // Find node or interface object
   shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID));
   if (object != nullptr)
   {
      if ((object->getObjectClass() == OBJECT_NODE) ||
          (object->getObjectClass() == OBJECT_INTERFACE))
      {
         if (object->checkAccessRights(m_userId, OBJECT_ACCESS_CONTROL))
         {
            uint32_t rcc;
            if (object->getObjectClass() == OBJECT_NODE)
               rcc = static_cast<Node&>(*object).wakeUp();
            else
               rcc = static_cast<Interface&>(*object).wakeUp();
            response.setField(VID_RCC, rcc);
         }
         else
         {
            response.setField(VID_RCC, RCC_ACCESS_DENIED);
         }
      }
      else
      {
         response.setField(VID_RCC, RCC_INCOMPATIBLE_OPERATION);
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   sendMessage(response);
}

/**
 * Change object's zone
 */
void ClientSession::changeObjectZone(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID));
   if (object != nullptr)
   {
      if (object->checkAccessRights(m_userId, OBJECT_ACCESS_MODIFY))
      {
         int32_t oldZoneUIN = object->getZoneUIN();
         int32_t zoneUIN = request.getFieldAsInt32(VID_ZONE_UIN);
         uint32_t rcc = ChangeObjectZone(object, zoneUIN);
         if ((rcc == RCC_SUCCESS) && (oldZoneUIN != zoneUIN))
            writeAuditLog(AUDIT_OBJECTS, true, object->getId(), L"Object %s moved from zone %d to zone %d", object->getName(), oldZoneUIN, zoneUIN);
         response.setField(VID_RCC, rcc);
      }
      else
      {
         writeAuditLog(AUDIT_OBJECTS, false, object->getId(), L"Access denied on zone change for object %s", object->getName());
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   sendMessage(response);
}

/**
 * Update object comments from client.
 * Receives comments source, expands it and sends expanded comments to all clients via setModified in setComments.
 */
void ClientSession::updateObjectComments(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID));
   if (object != nullptr)
   {
      if (object->checkAccessRights(m_userId, OBJECT_ACCESS_MODIFY) || object->checkAccessRights(m_userId, OBJECT_ACCESS_EDIT_COMMENTS))
      {
         TCHAR *commentsSource = request.getFieldAsString(VID_COMMENTS);
         object->setComments(commentsSource);
         MemFree(commentsSource);
      }
      else
      {
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   sendMessage(response);
}

/**
 * Update list of responsible users for object.
 */
void ClientSession::updateResponsibleUsers(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID));
   if (object != nullptr)
   {
      if (object->checkAccessRights(m_userId, OBJECT_ACCESS_MODIFY) || object->checkAccessRights(m_userId, OBJECT_ACCESS_EDIT_RESP_USERS))
      {
         object->setResponsibleUsersFromMessage(request, this);
         response.setField(VID_RCC, RCC_SUCCESS);
      }
      else
      {
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   sendMessage(response);
}

/**
 * Get effective list of responsible users for object (own entries followed by
 * entries inherited from ancestors, each with the ID of the contributing object)
 */
void ClientSession::getEffectiveResponsibleUsers(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID));
   if (object != nullptr)
   {
      if (object->checkAccessRights(m_userId, OBJECT_ACCESS_READ))
      {
         unique_ptr<StructArray<ResponsibleUser>> users = object->getAllResponsibleUsers();
         response.setField(VID_RESPONSIBLE_USERS_COUNT, users->size());
         uint32_t fieldId = VID_RESPONSIBLE_USERS_BASE;
         for(int i = 0; i < users->size(); i++)
         {
            const ResponsibleUser *r = users->get(i);
            response.setField(fieldId++, r->userId);
            response.setField(fieldId++, r->tag);
            response.setField(fieldId++, r->sourceObjectId);
            fieldId += 7;
         }
         response.setField(VID_RCC, RCC_SUCCESS);
      }
      else
      {
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   sendMessage(response);
}

/**
 * Get physical components of the node
 */
void ClientSession::getNodeComponents(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   // Get node id and check object class and access rights
   shared_ptr<NetObj> node = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID), OBJECT_NODE);
   if (node != nullptr)
   {
      if (node->checkAccessRights(m_userId, OBJECT_ACCESS_READ))
      {
			shared_ptr<ComponentTree> components = static_cast<Node&>(*node).getComponents();
			if (components != nullptr)
			{
				response.setField(VID_RCC, RCC_SUCCESS);
				components->fillMessage(&response, VID_COMPONENT_LIST_BASE);
			}
			else
			{
				response.setField(VID_RCC, RCC_NO_COMPONENT_DATA);
			}
      }
      else
      {
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
      }
   }
   else  // No object with given ID
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   sendMessage(response);
}

/**
 * Get device view for given node
 */
void ClientSession::getDeviceView(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   // Get node id and check object class and access rights
   shared_ptr<NetObj> node = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID), OBJECT_NODE);
   if (node != nullptr)
   {
      if (node->checkAccessRights(m_userId, OBJECT_ACCESS_READ))
      {
         shared_ptr<DeviceView> deviceView = static_cast<Node&>(*node).getDeviceView();
         if (deviceView != nullptr)
         {
            response.setField(VID_RCC, RCC_SUCCESS);
            deviceView->fillMessage(&response);
         }
         else
         {
            response.setField(VID_RCC, RCC_NO_DEVICE_VIEW);
         }
      }
      else
      {
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
      }
   }
   else  // No object with given ID
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   sendMessage(response);
}

/**
 * Get list of software packages installed on node
 */
void ClientSession::getNodeSoftware(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   // Get node id and check object class and access rights
   shared_ptr<NetObj> node = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID), OBJECT_NODE);
   if (node != nullptr)
   {
      if (node->checkAccessRights(m_userId, OBJECT_ACCESS_READ))
      {
         static_cast<Node&>(*node).writePackageListToMessage(&response);
      }
      else
      {
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
      }
   }
   else  // No object with given ID
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   sendMessage(response);
}

/**
 * Get list of hardware installed on node
 */
void ClientSession::getNodeHardware(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   shared_ptr<NetObj> node = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID), OBJECT_NODE);
   if (node != nullptr)
   {
      if (node->checkAccessRights(m_userId, OBJECT_ACCESS_READ))
         static_cast<Node&>(*node).writeHardwareListToMessage(&response);
      else
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   sendMessage(response);
}

/**
 * Get status explanation for an object
 */
void ClientSession::getStatusExplanation(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID));
   if (object != nullptr)
   {
      if (object->checkAccessRights(m_userId, OBJECT_ACCESS_READ))
      {
         json_t *json = object->buildStatusExplanation();
         char *jsonString = json_dumps(json, JSON_INDENT(2));
         response.setFieldFromUtf8String(VID_VALUE, jsonString);
         MemFree(jsonString);
         json_decref(json);
         response.setField(VID_RCC, RCC_SUCCESS);
      }
      else
      {
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   sendMessage(response);
}

/**
 * Get location history for object
 */
void ClientSession::getLocationHistory(const NXCPMessage& request)
{
   NXCPMessage msg(CMD_REQUEST_COMPLETED, request.getId());

   // Get node id and check object class and access rights
   shared_ptr<NetObj> device = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID), OBJECT_MOBILEDEVICE);
   if (device != nullptr)
   {
      if (device->checkAccessRights(m_userId, OBJECT_ACCESS_READ))
      {
         DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
         TCHAR query[256];
         _sntprintf(query, 255, _T("SELECT latitude,longitude,accuracy,start_timestamp,end_timestamp FROM gps_history_%d")
                                             _T(" WHERE start_timestamp<? AND end_timestamp>?"), request.getFieldAsUInt32(VID_OBJECT_ID));

         DB_STATEMENT hStmt = DBPrepare(hdb, query);
         if (hStmt != nullptr)
         {
            DBBind(hStmt, 1, DB_SQLTYPE_INTEGER, (INT64)request.getFieldAsTime(VID_TIME_TO));
            DBBind(hStmt, 2, DB_SQLTYPE_INTEGER, (INT64)request.getFieldAsTime(VID_TIME_FROM));
            DB_RESULT hResult = DBSelectPrepared(hStmt);
            if (hResult != nullptr)
            {
               int base = VID_LOC_LIST_BASE;
               TCHAR buffer[32];
               msg.setField(VID_NUM_RECORDS, (UINT32)DBGetNumRows(hResult));
               for(int i = 0; i < DBGetNumRows(hResult); i++, base+=10)
               {
                  msg.setField(base, DBGetField(hResult, i, 0, buffer, 32));
                  msg.setField(base+1, DBGetField(hResult, i, 1, buffer, 32));
                  msg.setField(base+2, DBGetFieldULong(hResult, i, 2));
                  msg.setField(base+3, DBGetFieldULong(hResult, i, 3));
                  msg.setField(base+4, DBGetFieldULong(hResult, i, 4));
               }
               DBFreeResult(hResult);
            }
            else
            {
               msg.setField(VID_RCC, RCC_DB_FAILURE);
            }
            DBFreeStatement(hStmt);
         }
         else
         {
            msg.setField(VID_RCC, RCC_DB_FAILURE);
         }
         DBConnectionPoolReleaseConnection(hdb);
      }
      else
      {
         msg.setField(VID_RCC, RCC_ACCESS_DENIED);
         WriteAuditLog(AUDIT_OBJECTS, FALSE, m_userId, m_workstation, m_id, device->getId(), _T("Access denied on reading routing table"));
      }
   }
   else  // No object with given ID
   {
      msg.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   // Send response
   sendMessage(&msg);
}

/**
 * Issue agent token for mobile device
 */
void ClientSession::issueMobileDeviceToken(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   UserAuthenticationToken token;
   time_t issueTime;
   uint32_t rcc = IssueMobileDeviceToken(request.getFieldAsUInt32(VID_OBJECT_ID), this, &token, &issueTime);
   if (rcc == RCC_SUCCESS)
   {
      response.setField(VID_AUTH_TOKEN, token.toString());
      response.setFieldFromTime(VID_TOKEN_ISSUE_TIME, issueTime);
   }
   response.setField(VID_RCC, rcc);

   sendMessage(response);
}

/**
 * Revoke agent token of mobile device
 */
void ClientSession::revokeMobileDeviceToken(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   response.setField(VID_RCC, RevokeMobileDeviceToken(request.getFieldAsUInt32(VID_OBJECT_ID), this));
   sendMessage(response);
}

/**
 * Get business service check list
 * Expected input parameters:
 * VID_OBJECT_ID                     ID of business service
 *
 * Return values:
 * VID_CHECK_COUNT                   Number of checks. List offset is 10.
 * VID_CHECK_LIST_BASE + offset      Id of business service check
 * VID_CHECK_LIST_BASE + offset + 1  Business service check violation reason
 * VID_CHECK_LIST_BASE + offset + 2  Related data collection item id in related data collection target object
 * VID_CHECK_LIST_BASE + offset + 3  Related NetObj object id
 * VID_CHECK_LIST_BASE + offset + 4  Threshold for object check and DCI check
 * VID_CHECK_LIST_BASE + offset + 5  Business service check name
 * VID_CHECK_LIST_BASE + offset + 6  Script text for script check
 * VID_RCC                           Request Completion Code
 */
void ClientSession::getBusinessServiceCheckList(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID));
   if (object != nullptr)
   {
      if ((object->getObjectClass() == OBJECT_BUSINESSSERVICE) || (object->getObjectClass() == OBJECT_BUSINESSSERVICEPROTO))
      {
         if (object->checkAccessRights(m_userId, OBJECT_ACCESS_READ))
         {
            unique_ptr<SharedObjectArray<BusinessServiceCheck>> checks = static_cast<BaseBusinessService&>(*object).getChecks();
            uint32_t fieldId = VID_CHECK_LIST_BASE;
            for (const shared_ptr<BusinessServiceCheck>& check : *checks)
            {
               check->fillMessage(&response, fieldId);
               fieldId += 100;
            }
            response.setField(VID_CHECK_COUNT, checks->size());
            response.setField(VID_RCC, RCC_SUCCESS);
         }
         else
         {
            writeAuditLog(AUDIT_OBJECTS, false, object->getId(), L"Access denied on reading business service check list");
            response.setField(VID_RCC, RCC_ACCESS_DENIED);
         }
      }
      else
      {
         response.setField(VID_RCC, RCC_INCOMPATIBLE_OPERATION);
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }
   sendMessage(response);
}

/**
 * Modify business service check
 * Expected input parameters:
 * VID_OBJECT_ID         ID of business service
 * VID_CHECK_ID          ID of business service check
 * VID_CHECK_TYPE        Business service check type. Object = 0, Script = 1, DCI = 2
 * VID_RELATED_OBJECT    Related NetObj object id. Mandatory in object and DCI checks, optional in script check
 * VID_RELATED_DCI       Related data collection item id in related data collection target object. Mandatory in DCI checks
 * VID_SCRIPT            Script text for script check. Optional, without it script check just do nothing and stays in NORMAL state.
 * VID_DESCRIPTION       Business service check description
 * VID_THRESHOLD         Threshold for object check and DCI check. If not set, default threshold will be used instead
 *
 * Return values:
 * VID_RCC                       Request Completion Code
 */
void ClientSession::modifyBusinessServiceCheck(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID));
   if (object != nullptr)
   {
      if ((object->getObjectClass() == OBJECT_BUSINESSSERVICE) || (object->getObjectClass() == OBJECT_BUSINESSSERVICEPROTO))
      {
         if (object->checkAccessRights(m_userId, OBJECT_ACCESS_MODIFY))
         {
            writeAuditLog(AUDIT_OBJECTS, true, object->getId(), L"Business service check modified");
            response.setField(VID_RCC, static_cast<BaseBusinessService&>(*object).modifyCheckFromMessage(request));
         }
         else
         {
            writeAuditLog(AUDIT_OBJECTS, false, object->getId(), L"Access denied on modifying business service check");
            response.setField(VID_RCC, RCC_ACCESS_DENIED);
         }
      }
      else
      {
         response.setField(VID_RCC, RCC_INCOMPATIBLE_OPERATION);
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }
   sendMessage(response);
}

/**
 * Delete business service check from business service
 * Expected input parameters:
 * VID_OBJECT_ID  id of business service
 * VID_CHECK_ID   id of business service check
 *
 * Return values:
 * VID_RCC                       Request Completion Code
 */
void ClientSession::deleteBusinessServiceCheck(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID));
   if (object != nullptr)
   {
      if ((object->getObjectClass() == OBJECT_BUSINESSSERVICE) || (object->getObjectClass() == OBJECT_BUSINESSSERVICEPROTO))
      {
         if (object->checkAccessRights(m_userId, OBJECT_ACCESS_MODIFY))
         {
            writeAuditLog(AUDIT_OBJECTS, true, object->getId(), L"Business service check deleted");
            response.setField(VID_RCC, static_cast<BaseBusinessService&>(*object).deleteCheck(request.getFieldAsUInt32(VID_CHECK_ID)));
         }
         else
         {
            writeAuditLog(AUDIT_OBJECTS, false, object->getId(), L"Access denied on deleting business service check");
            response.setField(VID_RCC, RCC_ACCESS_DENIED);
         }
      }
      else
      {
         response.setField(VID_RCC, RCC_INCOMPATIBLE_OPERATION);
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }
   sendMessage(response);
}

/**
 * Get business service uptime
 * Expected input parameters:
 * VID_OBJECT_ID                 id of business service
 * VID_TIME_FROM                 Make uptime calculation from this time. Seconds since the Epoch.
 * VID_TIME_TO                   Make uptime calculation to this time. Seconds since the Epoch.
 *
 * Return values:
 * VID_BUSINESS_SERVICE_UPTIME   Business service uptime in percents. Double.
 * VID_RCC                       Request Completion Code
 */
void ClientSession::getBusinessServiceUptime(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID), OBJECT_BUSINESSSERVICE);
   if (object != nullptr)
   {
      if (object->checkAccessRights(m_userId, OBJECT_ACCESS_READ))
      {
         time_t from = 0;
         if (request.isFieldExist(VID_TIME_FROM))
         {
            from = request.getFieldAsUInt64(VID_TIME_FROM);
         }
         time_t to = time(nullptr);
         if (request.isFieldExist(VID_TIME_TO))
         {
            to = request.getFieldAsUInt64(VID_TIME_TO);
         }

         double uptime = GetServiceUptime(object->getId(), from, to);
         if (uptime >= 0)
         {
            response.setField(VID_BUSINESS_SERVICE_UPTIME, uptime);
            response.setField(VID_RCC, RCC_SUCCESS);
         }
         else
         {
            response.setField(VID_RCC, RCC_DB_FAILURE);
         }
      }
      else
      {
         writeAuditLog(AUDIT_OBJECTS, false, object->getId(), L"Access denied on reading business service uptime");
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }
   sendMessage(response);
}

/**
 * Get business service tickets list for business service
 * Expected input parameters:
 * VID_OBJECT_ID                 Id of business service
 * VID_TIME_FROM                 Get valid tickets from this time. Seconds since the Epoch.
 * VID_TIME_TO                   Get valid tickets to this time. Seconds since the Epoch.
 *
 * Return values:
 * VID_TICKET_COUNT                  Number of tickets. List offset is 10.
 * VID_TICKET_LIST_BASE + offset     Id of business service ticket
 * VID_TICKET_LIST_BASE + offset + 1 Id of business service
 * VID_TICKET_LIST_BASE + offset + 2 Id of business service check
 * VID_TICKET_LIST_BASE + offset + 3 Ticket creation timestamp
 * VID_TICKET_LIST_BASE + offset + 4 Ticket closing timestamp
 * VID_TICKET_LIST_BASE + offset + 5 Reason
 * VID_TICKET_LIST_BASE + offset + 6 Business service check description
 * VID_RCC                           Request Completion Code
 */
void ClientSession::getBusinessServiceTickets(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID), OBJECT_BUSINESSSERVICE);
   if (object != nullptr)
   {
      if (object->checkAccessRights(m_userId, OBJECT_ACCESS_READ))
      {
         time_t from = 0;
         if (request.isFieldExist(VID_TIME_FROM))
         {
            from = request.getFieldAsUInt64(VID_TIME_FROM);
         }
         time_t to = time(nullptr);
         if (request.isFieldExist(VID_TIME_TO))
         {
            to = request.getFieldAsUInt64(VID_TIME_TO);
         }
         GetServiceTickets(object->getId(), from, to, &response);
         response.setField(VID_RCC, RCC_SUCCESS);
      }
      else
      {
         writeAuditLog(AUDIT_OBJECTS, false, object->getId(), L"Access denied on reading business service tickets");
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }
   sendMessage(response);
}
