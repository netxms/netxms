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
** File: session_events.cpp
**
**/

#include "nxcore.h"
#include <nxcore_syslog.h>
#include <nms_users.h>
#include <nxai.h>
#include "session.h"

unique_ptr<ObjectArray<EventReference>> GetAllEventReferences(uint32_t eventCode);

/**
 * Get configured event templates
 */
void ClientSession::getEventTemplates(const NXCPMessage& request)
{
   NXCPMessage msg(CMD_REQUEST_COMPLETED, request.getId());
   if (checkSystemAccessRights(SYSTEM_ACCESS_VIEW_EVENT_DB) || checkSystemAccessRights(SYSTEM_ACCESS_EDIT_EVENT_DB) || checkSystemAccessRights(SYSTEM_ACCESS_EPP))
   {
      if (!(g_flags & AF_DB_CONNECTION_LOST))
      {
         msg.setField(VID_RCC, RCC_SUCCESS);
         GetEventConfiguration(&msg);
      }
   }
   else
   {
      msg.setField(VID_RCC, RCC_ACCESS_DENIED);
   }
   sendMessage(msg);
}

/**
 * Update event template
 */
void ClientSession::modifyEventTemplate(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   // Check access rights
   if (checkSystemAccessRights(SYSTEM_ACCESS_EDIT_EVENT_DB))
   {
      json_t *oldValue, *newValue;
      uint32_t rcc = UpdateEventTemplate(request, &response, &oldValue, &newValue);
      if (rcc == RCC_SUCCESS)
      {
         TCHAR name[MAX_EVENT_NAME];
         request.getFieldAsString(VID_NAME, name, MAX_EVENT_NAME);
         writeAuditLogWithValues(AUDIT_SYSCFG, true, 0, oldValue, newValue, _T("Event template %s [%d] modified"), name, request.getFieldAsUInt32(VID_EVENT_CODE));
         json_decref(oldValue);
         json_decref(newValue);
      }
      response.setField(VID_RCC, rcc);
   }
   else
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
      TCHAR name[MAX_EVENT_NAME];
      request.getFieldAsString(VID_NAME, name, MAX_EVENT_NAME);
      writeAuditLog(AUDIT_SYSCFG, false, 0, _T("Access denied on modify event template %s [%u]"), name, request.getFieldAsUInt32(VID_EVENT_CODE));
   }

   sendMessage(response);
}

/**
 * Delete event template
 */
void ClientSession::deleteEventTemplate(const NXCPMessage& request)
{
   NXCPMessage msg(CMD_REQUEST_COMPLETED, request.getId());

   uint32_t eventCode = request.getFieldAsUInt32(VID_EVENT_CODE);

   // Check access rights
   if (checkSystemAccessRights(SYSTEM_ACCESS_EDIT_EVENT_DB) && (eventCode >= FIRST_USER_EVENT_ID))
   {
      uint32_t rcc = DeleteEventTemplate(eventCode);
      if (rcc == RCC_SUCCESS)
			writeAuditLog(AUDIT_SYSCFG, true, 0, _T("Event template [%u] deleted"), eventCode);

      msg.setField(VID_RCC, rcc);
   }
   else
   {
      msg.setField(VID_RCC, RCC_ACCESS_DENIED);
      writeAuditLog(AUDIT_SYSCFG, false, 0, _T("Access denied on delete event template [%u]"), eventCode);
   }

   sendMessage(msg);
}

/**
 * Generate event code for new event template
 */
void ClientSession::generateEventCode(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   if (checkSystemAccessRights(SYSTEM_ACCESS_EDIT_EVENT_DB))
   {
      response.setField(VID_EVENT_CODE, CreateUniqueId(IDG_EVENT));
   }
   else
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }
   sendMessage(response);
}

/**
 * Get event processing policy
 */
void ClientSession::getEventProcessingPolicy(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   // Without VID_CHAIN_ID the request loads the chain registry; with it, the rules of one chain
   bool singleChain = request.isFieldExist(VID_CHAIN_ID);
   uint32_t chainId = request.getFieldAsUInt32(VID_CHAIN_ID);

   // A user without the global EPP right may still read chains they have chain-level access to
   bool globalRights = checkSystemAccessRights(SYSTEM_ACCESS_EPP);
   EventProcessingPolicy *epp = GetEventProcessingPolicy();
   uint32_t rcc = singleChain ? epp->fillChainLoadResponse(&response, chainId, m_userId, globalRights) : epp->fillChainRegistry(&response, m_userId, globalRights);
   response.setField(VID_RCC, rcc);
   if (rcc == RCC_SUCCESS)
      writeAuditLog(AUDIT_SYSCFG, true, 0, _T("Open event processing policy"));
   else if (rcc == RCC_ACCESS_DENIED)
      writeAuditLog(AUDIT_SYSCFG, false, 0, _T("Access denied on opening event processing policy"));

   sendMessage(response);

   if ((rcc == RCC_SUCCESS) && singleChain)
      epp->sendChainRules(this, request.getId(), chainId);
}

/**
 * Maximum number of uploaded or deleted rules in a single event processing policy save request
 */
#define MAX_EPP_SAVE_RULE_COUNT  65536

/**
 * Save event processing policy (optimistic concurrency)
 */
void ClientSession::saveEventProcessingPolicy(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   // Request is validated before any upload state is touched, so a rejected request leaves an upload
   // in progress intact. Each save request covers exactly one existing chain; a request without
   // VID_CHAIN_ID is malformed rather than a main chain save, so a stale client cannot overwrite
   // the main chain by accident.
   uint32_t chainId = request.getFieldAsUInt32(VID_CHAIN_ID);
   uint32_t rcc = request.isFieldExist(VID_CHAIN_ID) ? GetEventProcessingPolicy()->checkChainEditAccess(chainId, m_userId) : RCC_INVALID_ARGUMENT;
   if (rcc != RCC_SUCCESS)
   {
      if (rcc == RCC_INVALID_ARGUMENT)
         debugPrintf(4, L"saveEventProcessingPolicy: chain ID %s", request.isFieldExist(VID_CHAIN_ID) ? L"refers to unknown chain" : L"missing");
      else if (rcc == RCC_ACCESS_DENIED)
         writeAuditLog(AUDIT_SYSCFG, false, 0, L"Access denied on event processing policy change");
      response.setField(VID_RCC, rcc);
      sendMessage(response);
      return;
   }

   uint32_t expectedRuleCount = request.getFieldAsUInt32(VID_NUM_RULES);
   uint32_t deletedRuleCount = request.getFieldAsUInt32(VID_DELETED_RULE_COUNT);
   if ((expectedRuleCount > MAX_EPP_SAVE_RULE_COUNT) || (deletedRuleCount > MAX_EPP_SAVE_RULE_COUNT))
   {
      debugPrintf(4, L"saveEventProcessingPolicy: rule count %u or deleted rule count %u exceeds limit", expectedRuleCount, deletedRuleCount);
      response.setField(VID_RCC, RCC_INVALID_ARGUMENT);
      sendMessage(response);
      return;
   }

   // Accepted request replaces any upload in progress
   InterlockedAnd(&m_flags, ~CSF_EPP_UPLOAD);
   m_eppChainId = chainId;
   m_eppBaseVersion = request.getFieldAsUInt32(VID_BASE_VERSION);
   m_eppExpectedRuleCount = expectedRuleCount;
   m_eppRuleList.clear();

   MemFree(m_eppDeletedRules);
   m_eppDeletedRuleCount = deletedRuleCount;
   if (m_eppDeletedRuleCount > 0)
   {
      m_eppDeletedRules = MemAllocArray<DeletedRuleInfo>(m_eppDeletedRuleCount);
      for (uint32_t i = 0; i < m_eppDeletedRuleCount; i++)
      {
         m_eppDeletedRules[i].guid = request.getFieldAsGUID(VID_DELETED_RULE_LIST_BASE + i * 2);
         m_eppDeletedRules[i].version = request.getFieldAsUInt32(VID_DELETED_RULE_LIST_BASE + i * 2 + 1);
      }
   }
   else
   {
      m_eppDeletedRules = nullptr;
   }

   if (m_eppExpectedRuleCount == 0)
   {
      // Special case: clearing policy or just deleting rules
      finishEPPSave(request.getId());
   }
   else
   {
      m_eppRequestId = request.getId();
      InterlockedOr(&m_flags, CSF_EPP_UPLOAD);
      response.setField(VID_RCC, RCC_SUCCESS);
      debugPrintf(5, _T("Accepted EPP upload request for %u rules in chain %u (base version %u)"), m_eppExpectedRuleCount, m_eppChainId, m_eppBaseVersion);
      sendMessage(response);
   }
}

/**
 * Process EPP rule received from client. Records carry the request ID of the CMD_SAVE_EPP message
 * that started the upload; records belonging to any other save request are rejected.
 */
void ClientSession::processEventProcessingPolicyRecord(const NXCPMessage& request)
{
   if ((getFlags() & CSF_EPP_UPLOAD) && (request.getId() == m_eppRequestId))
   {
      if (m_eppRuleList.size() < m_eppExpectedRuleCount)
      {
         m_eppRuleList.add(make_shared<EPRule>(request, GetEventProcessingPolicy()->getChainName(m_eppChainId).cstr()));
         if (m_eppRuleList.size() == m_eppExpectedRuleCount)
         {
            InterlockedAnd(&m_flags, ~CSF_EPP_UPLOAD);
            finishEPPSave(request.getId());
         }
      }
   }
   else
   {
      if (getFlags() & CSF_EPP_UPLOAD)
         debugPrintf(4, L"processEventProcessingPolicyRecord: record with request ID %u does not belong to current upload (request ID %u)", request.getId(), m_eppRequestId);
      NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
      response.setField(VID_RCC, RCC_OUT_OF_STATE_REQUEST);
      sendMessage(response);
   }
}

/**
 * Finish EPP save of one chain with optimistic concurrency merge. Other chains are not touched.
 */
void ClientSession::finishEPPSave(uint32_t requestId)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, requestId);

   uuid userGuid = GetUserGuidById(m_userId);
   wchar_t userName[MAX_USER_NAME];
   ResolveUserId(m_userId, userName, true);

   EventProcessingPolicy *epp = GetEventProcessingPolicy();
   json_t *oldVersion = epp->toJson();

   // Every uploaded rule must belong to the chain being saved
   uint32_t rcc = RCC_SUCCESS;
   for (int i = 0; (i < m_eppRuleList.size()) && (rcc == RCC_SUCCESS); i++)
   {
      uint32_t chainId = m_eppRuleList.get(i)->getChainId();
      if (chainId != m_eppChainId)
      {
         debugPrintf(4, L"finishEPPSave: rule %s belongs to chain %u but chain %u is being saved",
            m_eppRuleList.get(i)->getGuid().toString().cstr(), chainId, m_eppChainId);
         rcc = RCC_INVALID_ARGUMENT;
      }
   }

   // Every chain call must target an existing chain (the target may have been deleted since the client loaded the rules),
   // and without the global EPP right a rule may only call chains the user can read
   if (rcc == RCC_SUCCESS)
   {
      rcc = epp->checkChainCallAccess(m_eppRuleList, m_userId);
      if (rcc == RCC_ACCESS_DENIED)
         writeAuditLog(AUDIT_SYSCFG, false, 0, L"Access denied on adding event processing policy chain call");
   }

   ObjectArray<EPPConflict> conflicts(0, 16, Ownership::True);
   uint32_t newVersion = 0;
   if (rcc == RCC_SUCCESS)
   {
      rcc = epp->saveWithMerge(m_eppChainId, m_eppBaseVersion, m_eppRuleList,
         m_eppDeletedRuleCount, m_eppDeletedRules, userGuid, userName, &conflicts, &newVersion);
   }

   response.setField(VID_RCC, rcc);
   if ((rcc == RCC_SUCCESS) || (rcc == RCC_EPP_CONFLICT))
      response.setField(VID_EPP_VERSION, newVersion);   // New chain version on success, current server version on conflict

   if (rcc == RCC_SUCCESS)
   {
      epp->fillRuleVersions(&response, m_eppChainId);  // Send updated rule versions for client sync
      json_t *newVersionJson = epp->toJson();
      writeAuditLogWithValues(AUDIT_SYSCFG, true, 0, oldVersion, newVersionJson, _T("Event processing policy updated"));
      json_decref(newVersionJson);
   }
   else if (rcc == RCC_EPP_CONFLICT)
   {
      response.setField(VID_CONFLICT_COUNT, static_cast<uint32_t>(conflicts.size()));
      for (int i = 0; i < conflicts.size(); i++)
      {
         conflicts.get(i)->fillMessage(&response, VID_CONFLICT_LIST_BASE + i * 20);
      }
      writeAuditLog(AUDIT_SYSCFG, false, 0, _T("Event processing policy save conflict"));
   }

   json_decref(oldVersion);

   // Cleanup - shared_ptr handles memory management automatically
   m_eppRuleList.clear();
   MemFreeAndNull(m_eppDeletedRules);
   m_eppDeletedRuleCount = 0;

   sendMessage(response);
}

/**
 * Read chain ACL from request into given array
 */
static void ReadEppChainAcl(const NXCPMessage& request, StructArray<ACL_ELEMENT> *acl)
{
   uint32_t aclSize = request.getFieldAsUInt32(VID_ACL_SIZE);
   for (uint32_t i = 0; i < aclSize; i++)
   {
      ACL_ELEMENT element;
      element.userId = request.getFieldAsUInt32(VID_ACL_USER_BASE + i);
      element.accessRights = request.getFieldAsUInt32(VID_ACL_RIGHTS_BASE + i);
      acl->add(element);
   }
}

/**
 * Create event processing policy chain. Response carries ID and GUID of the new chain.
 */
void ClientSession::createEppChain(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   if (m_systemAccessRights & SYSTEM_ACCESS_EPP)
   {
      wchar_t name[64];
      request.getFieldAsString(VID_NAME, name, 64);
      wchar_t *description = request.getFieldAsString(VID_DESCRIPTION);
      StructArray<ACL_ELEMENT> acl;
      ReadEppChainAcl(request, &acl);

      uint32_t chainId;
      uuid chainGuid;
      uint32_t rcc = GetEventProcessingPolicy()->createChain(name, description, acl, &chainId, &chainGuid);
      if (rcc == RCC_SUCCESS)
      {
         response.setField(VID_CHAIN_ID, chainId);
         response.setField(VID_CHAIN_GUID, chainGuid);
         writeAuditLog(AUDIT_SYSCFG, true, 0, L"Event processing policy chain \"%s\" created", name);
      }
      response.setField(VID_RCC, rcc);
      MemFree(description);
   }
   else
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
      writeAuditLog(AUDIT_SYSCFG, false, 0, L"Access denied on event processing policy chain creation");
   }

   sendMessage(response);
}

/**
 * Modify name and description of event processing policy chain; ACL is replaced when VID_ACL_SIZE is present
 * and kept otherwise. The main chain (ID 0) cannot be modified.
 */
void ClientSession::modifyEppChain(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   if (m_systemAccessRights & SYSTEM_ACCESS_EPP)
   {
      wchar_t name[64];
      request.getFieldAsString(VID_NAME, name, 64);
      wchar_t *description = request.getFieldAsString(VID_DESCRIPTION);
      StructArray<ACL_ELEMENT> acl;
      ReadEppChainAcl(request, &acl);

      uint32_t rcc = GetEventProcessingPolicy()->modifyChain(request.getFieldAsUInt32(VID_CHAIN_ID), name, description,
            request.isFieldExist(VID_ACL_SIZE) ? &acl : nullptr);
      if (rcc == RCC_SUCCESS)
         writeAuditLog(AUDIT_SYSCFG, true, 0, L"Event processing policy chain \"%s\" modified", name);
      response.setField(VID_RCC, rcc);
      MemFree(description);
   }
   else
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
      writeAuditLog(AUDIT_SYSCFG, false, 0, L"Access denied on event processing policy chain change");
   }

   sendMessage(response);
}

/**
 * Delete event processing policy chain with its rules. Calls to the chain are removed from other rules;
 * response lists the new version of every chain that lost a call.
 */
void ClientSession::deleteEppChain(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   if (m_systemAccessRights & SYSTEM_ACCESS_EPP)
   {
      uint32_t chainId = request.getFieldAsUInt32(VID_CHAIN_ID);
      StructArray<EPPChainVersion> updatedChains;
      uint32_t rcc = GetEventProcessingPolicy()->deleteChain(chainId, &updatedChains);
      if (rcc == RCC_SUCCESS)
      {
         writeAuditLog(AUDIT_SYSCFG, true, 0, L"Event processing policy chain [%u] deleted", chainId);
         response.setField(VID_NUM_CHAINS, static_cast<uint32_t>(updatedChains.size()));
         uint32_t fieldId = VID_CHAIN_LIST_BASE;
         for (int i = 0; i < updatedChains.size(); i++)
         {
            response.setField(fieldId++, updatedChains.get(i)->chainId);
            response.setField(fieldId++, updatedChains.get(i)->version);
         }
      }
      response.setField(VID_RCC, rcc);
   }
   else
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
      writeAuditLog(AUDIT_SYSCFG, false, 0, L"Access denied on event processing policy chain deletion");
   }

   sendMessage(response);
}

/**
 * Get rules calling event processing policy chain
 */
void ClientSession::getEppChainCallers(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   if (m_systemAccessRights & SYSTEM_ACCESS_EPP)
   {
      response.setField(VID_RCC, GetEventProcessingPolicy()->fillChainCallers(&response, request.getFieldAsUInt32(VID_CHAIN_ID)));
   }
   else
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
      writeAuditLog(AUDIT_SYSCFG, false, 0, L"Access denied on reading event processing policy chain callers");
   }

   sendMessage(response);
}

/**
 * Explain event processing policy rule
 */
void ClientSession::explainEventProcessingPolicyRule(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   if (m_systemAccessRights & SYSTEM_ACCESS_EPP)
   {
      uuid ruleId = request.getFieldAsGUID(VID_RULE_ID);
      json_t *rule = GetEventProcessingPolicy()->getRuleDetails(ruleId);
      if (rule != nullptr)
      {
         char *jsonString = json_dumps(rule, JSON_INDENT(3) | JSON_PRESERVE_ORDER);
         std::string prompt =
                  "Provide detailed explanation of the following event processing policy rule;"
                  "provide plain language summary first, then detailed breakdown of all components;"
                  "rule data is in JSON format; do not include raw JSON elements into your answer, use only terms understandable by non-programmer;"
                  "only include relevant information from the rule into your explanation;"
                  "always lookup details for objects, events, and actions referenced in the rule;"
                  "you will need event processing skills to do that;"
                  "use additional tools and skills to extract missing information. Rule data:\n";
         prompt.append(jsonString);
         MemFree(jsonString);
         json_decref(rule);
         char *explanation = QueryAIAssistant(prompt.c_str(), nullptr, nullptr, true, m_userId);
         response.setField(VID_RCC, RCC_SUCCESS);
         response.setFieldFromUtf8String(VID_MESSAGE, explanation);
         MemFree(explanation);
      }
      else
      {
         response.setField(VID_RCC, RCC_INVALID_ARGUMENT);
      }
   }
   else
   {
      // Current user has no rights for event policy management
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
      writeAuditLog(AUDIT_SYSCFG, false, 0, _T("Access denied on event processing policy change"));
   }

   sendMessage(response);
}

/**
 * Create new server action
 */
void ClientSession::createAction(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   if (m_systemAccessRights & SYSTEM_ACCESS_MANAGE_ACTIONS)
   {
      TCHAR actionName[MAX_OBJECT_NAME];
      request.getFieldAsString(VID_ACTION_NAME, actionName, MAX_OBJECT_NAME);
      uint32_t actionId;
      uint32_t rcc = CreateAction(actionName, &actionId);
      response.setField(VID_RCC, rcc);
      if (rcc == RCC_SUCCESS)
         response.setField(VID_ACTION_ID, actionId);   // Send id of new action to client
   }
   else
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }

   sendMessage(response);
}

/**
 * Update existing action's data
 */
void ClientSession::updateAction(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   if (m_systemAccessRights & SYSTEM_ACCESS_MANAGE_ACTIONS)
   {
      response.setField(VID_RCC, ModifyActionFromMessage(request));
   }
   else
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }
   sendMessage(response);
}

/**
 * Delete action
 */
void ClientSession::deleteAction(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   if (m_systemAccessRights & SYSTEM_ACCESS_MANAGE_ACTIONS)
   {
      // Get Id of action to be deleted
      uint32_t actionId = request.getFieldAsUInt32(VID_ACTION_ID);
      if (!GetEventProcessingPolicy()->isActionInUse(actionId))
      {
         response.setField(VID_RCC, DeleteAction(actionId));
      }
      else
      {
         response.setField(VID_RCC, RCC_ACTION_IN_USE);
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }

   sendMessage(response);
}

/**
 * Send action configuration update message
 */
void ClientSession::sendActionDBUpdateMessage(NXCP_MESSAGE *msg)
{
   m_mutexSendActions.lock();
   sendRawMessage(msg);
   m_mutexSendActions.unlock();
   MemFree(msg);
}

/**
 * Process changes in actions
 */
void ClientSession::onActionDBUpdate(UINT32 dwCode, const Action *action)
{
   if (isAuthenticated() && (checkSystemAccessRights(SYSTEM_ACCESS_MANAGE_ACTIONS) || checkSystemAccessRights(SYSTEM_ACCESS_EPP)))
   {
      NXCPMessage msg(CMD_ACTION_DB_UPDATE, 0);
      msg.setField(VID_NOTIFICATION_CODE, dwCode);
      msg.setField(VID_ACTION_ID, action->id);
      if (dwCode != NX_NOTIFY_ACTION_DELETED)
         action->fillMessage(&msg);
      ThreadPoolExecute(g_clientThreadPool, this, &ClientSession::sendActionDBUpdateMessage, msg.serialize(isCompressionEnabled()));
   }
}

/**
 * Send all actions to client
 */
void ClientSession::sendAllActions(const NXCPMessage& request)
{
   NXCPMessage msg(CMD_REQUEST_COMPLETED, request.getId());

   if ((m_systemAccessRights & SYSTEM_ACCESS_MANAGE_ACTIONS) || (m_systemAccessRights & SYSTEM_ACCESS_EPP))
   {
      msg.setField(VID_RCC, RCC_SUCCESS);
      sendMessage(msg);
      m_mutexSendActions.lock();
      SendActionsToClient(this, request.getId());
      m_mutexSendActions.unlock();
   }
   else
   {
      msg.setField(VID_RCC, RCC_ACCESS_DENIED);
      sendMessage(msg);
   }
}

/**
 * Receive event from user
 */
void ClientSession::onTrap(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   // Find event's source object
   uint32_t objectId = request.getFieldAsUInt32(VID_OBJECT_ID);
   shared_ptr<NetObj> object;
   if (objectId != 0)
	{
      object = FindObjectById(objectId);  // Object is specified explicitely
	}
   else   // Client is the source
	{
      if (m_clientAddr.isLoopback())
      {
			object = FindObjectById(g_dwMgmtNode);
      }
      else
      {
			object = FindNodeByIP(0, m_clientAddr);
      }
	}

   if (object != nullptr)
   {
      // User should have SEND_EVENTS access right to object
      if (object->checkAccessRights(m_userId, OBJECT_ACCESS_SEND_EVENTS))
      {
         uint32_t eventCode = request.getFieldAsUInt32(VID_EVENT_CODE);
			if ((eventCode == 0) && request.isFieldExist(VID_EVENT_NAME))
			{
				TCHAR eventName[256];
				request.getFieldAsString(VID_EVENT_NAME, eventName, 256);
				eventCode = EventCodeFromName(eventName, 0);
			}
		   TCHAR userTag[MAX_USERTAG_LENGTH] = _T("");
			request.getFieldAsString(VID_USER_TAG, userTag, MAX_USERTAG_LENGTH);
			Trim(userTag);

			bool success = EventBuilder(eventCode, *object)
			   .origin(EventOrigin::CLIENT)
			   .originTimestamp(request.getFieldAsTime(VID_ORIGIN_TIMESTAMP))
			   .tag(userTag)
			   .params(request, VID_EVENT_ARG_BASE, VID_EVENT_ARG_NAMES_BASE, VID_NUM_ARGS)
            .post();
         response.setField(VID_RCC, success ? RCC_SUCCESS : RCC_INVALID_EVENT_CODE);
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
 * Edit trap configuration record
 */
void ClientSession::editTrap(const NXCPMessage& request, int operation)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   // Check access rights
   if (checkSystemAccessRights(SYSTEM_ACCESS_CONFIGURE_TRAPS))
   {
      uint32_t trapMappingId, rcc;
      switch(operation)
      {
         case TRAP_CREATE:
            rcc = CreateNewTrapMapping(&trapMappingId);
            response.setField(VID_RCC, rcc);
            if (rcc == RCC_SUCCESS)
            {
               response.setField(VID_TRAP_ID, trapMappingId);
               writeAuditLog(AUDIT_SYSCFG, true, 0, _T("Trap mapping [%u] created"), trapMappingId);
            }
            break;
         case TRAP_UPDATE:
            rcc = UpdateTrapMappingFromMsg(request);
            response.setField(VID_RCC, rcc);
            if (rcc == RCC_SUCCESS)
               writeAuditLog(AUDIT_SYSCFG, true, 0, _T("Trap mapping [%u] updated"), request.getFieldAsUInt32(VID_TRAP_ID));
            break;
         case TRAP_DELETE:
            trapMappingId = request.getFieldAsUInt32(VID_TRAP_ID);
            rcc = DeleteTrapMapping(trapMappingId);
            response.setField(VID_RCC, rcc);
            if (rcc == RCC_SUCCESS)
               writeAuditLog(AUDIT_SYSCFG, true, 0, _T("Trap mapping [%u] deleted"), trapMappingId);
            break;
         default:
				response.setField(VID_RCC, RCC_INVALID_ARGUMENT);
            break;
      }
   }
   else
   {
      // Current user has no rights for trap management
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
      writeAuditLog(AUDIT_SYSCFG, false, 0, _T("Access denied on trap configuration update"));
   }

   sendMessage(response);
}

/**
 * Send all trap configuration records to client
 */
void ClientSession::sendAllTraps(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
	if (checkSystemAccessRights(SYSTEM_ACCESS_CONFIGURE_TRAPS))
   {
      response.setField(VID_RCC, RCC_SUCCESS);
      sendMessage(response);
      SendTrapMappingsToClient(this, request.getId());
   }
   else
   {
      // Current user has no rights for trap management
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
      sendMessage(response);
   }
}

/**
 * Send all trap configuration records to client
 * Send all in one message with less information and don't need a lock
 */
void ClientSession::sendAllTraps2(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
	if (checkSystemAccessRights(SYSTEM_ACCESS_CONFIGURE_TRAPS))
   {
      response.setField(VID_RCC, RCC_SUCCESS);
      CreateTrapMappingMessage(&response);
   }
   else
   {
      // Current user has no rights for trap management
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }
   sendMessage(response);
}

/**
 * Handler for new syslog messages
 */
void ClientSession::onSyslogMessage(const SyslogMessage *sm)
{
   if (isAuthenticated() && isSubscribedTo(NXC_CHANNEL_SYSLOG) && (m_systemAccessRights & SYSTEM_ACCESS_VIEW_SYSLOG))
   {
      shared_ptr<Node> node = sm->getNode();
      // If can't find object - just send to all sessions, if object found send to those who have rights
      if ((node == nullptr) || node->checkAccessRights(m_userId, OBJECT_ACCESS_READ_ALARMS))
      {
         NXCPMessage msg(CMD_SYSLOG_RECORDS, 0);
         sm->fillNXCPMessage(&msg);
         postMessage(&msg);
      }
   }
}

/**
 * Get event forwarders
 */
void ClientSession::getEventForwarders(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   if (m_systemAccessRights & SYSTEM_ACCESS_SERVER_CONFIG)
   {
      GetEventForwarders(&response);
      response.setField(VID_RCC, RCC_SUCCESS);
   }
   else
   {
      writeAuditLog(AUDIT_SYSCFG, false, 0, _T("Access denied on reading event forwarder list"));
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }
   sendMessage(response);
}

/**
 * Add event forwarder
 */
void ClientSession::addEventForwarder(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   if (m_systemAccessRights & SYSTEM_ACCESS_SERVER_CONFIG)
   {
      wchar_t name[MAX_OBJECT_NAME];
      request.getFieldAsString(VID_NAME, name, MAX_OBJECT_NAME);
      if (name[0] != 0)
      {
         wchar_t driverName[MAX_OBJECT_NAME];
         request.getFieldAsString(VID_DRIVER_NAME, driverName, MAX_OBJECT_NAME);
         if (driverName[0] != 0)
         {
            if (!IsEventForwarderExists(name))
            {
               wchar_t description[MAX_NC_DESCRIPTION];
               request.getFieldAsString(VID_DESCRIPTION, description, MAX_NC_DESCRIPTION);
               json_t *configuration = request.getFieldAsJson(VID_XML_CONFIG);
               CreateEventForwarder(name, description, driverName, configuration);
               response.setField(VID_RCC, RCC_SUCCESS);
               NotifyClientSessions(NX_NOTIFY_EVENT_FORWARDER_CHANGED, 0);
               writeAuditLog(AUDIT_SYSCFG, true, 0, _T("Created new event forwarder %s"), name);
            }
            else
            {
               response.setField(VID_RCC, RCC_CHANNEL_ALREADY_EXIST);
            }
         }
         else
         {
            response.setField(VID_RCC, RCC_INVALID_DRIVER_NAME);
         }
      }
      else
      {
         response.setField(VID_RCC, RCC_INVALID_CHANNEL_NAME);
      }
   }
   else
   {
      writeAuditLog(AUDIT_SYSCFG, false, 0, _T("Access denied on new event forwarder creation"));
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }
   sendMessage(response);
}

/**
 * Update event forwarder
 */
void ClientSession::updateEventForwarder(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   if (m_systemAccessRights & SYSTEM_ACCESS_SERVER_CONFIG)
   {
      wchar_t name[MAX_OBJECT_NAME];
      request.getFieldAsString(VID_NAME, name, MAX_OBJECT_NAME);
      if (name[0] != 0)
      {
         wchar_t driverName[MAX_OBJECT_NAME];
         request.getFieldAsString(VID_DRIVER_NAME, driverName, MAX_OBJECT_NAME);
         if (driverName[0] != 0)
         {
            if (IsEventForwarderExists(name))
            {
               wchar_t description[MAX_NC_DESCRIPTION];
               request.getFieldAsString(VID_DESCRIPTION, description, MAX_NC_DESCRIPTION);
               json_t *configuration = request.getFieldAsJson(VID_XML_CONFIG);
               UpdateEventForwarder(name, description, driverName, configuration);
               response.setField(VID_RCC, RCC_SUCCESS);
               NotifyClientSessions(NX_NOTIFY_EVENT_FORWARDER_CHANGED, 0);
               writeAuditLog(AUDIT_SYSCFG, true, 0, _T("Updated configuration of event forwarder %s"), name);
            }
            else
            {
               response.setField(VID_RCC, RCC_NO_CHANNEL_NAME);
            }
         }
         else
         {
            response.setField(VID_RCC, RCC_INVALID_DRIVER_NAME);
         }
      }
      else
      {
         response.setField(VID_RCC, RCC_INVALID_CHANNEL_NAME);
      }
   }
   else
   {
      writeAuditLog(AUDIT_SYSCFG, false, 0, _T("Access denied on event forwarder update"));
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }
   sendMessage(response);
}

/**
 * Remove event forwarder
 */
void ClientSession::removeEventForwarder(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   if (m_systemAccessRights & SYSTEM_ACCESS_SERVER_CONFIG)
   {
      wchar_t name[MAX_OBJECT_NAME];
      request.getFieldAsString(VID_NAME, name, MAX_OBJECT_NAME);
      if (!CheckForwarderIsUsedInAction(name))
      {
         if (DeleteEventForwarder(name))
         {
            NotifyClientSessions(NX_NOTIFY_EVENT_FORWARDER_CHANGED, 0);
            response.setField(VID_RCC, RCC_SUCCESS);
            writeAuditLog(AUDIT_SYSCFG, true, 0, _T("Event forwarder %s deleted"), name);
         }
         else
         {
            response.setField(VID_RCC, RCC_NO_CHANNEL_NAME);
         }
      }
      else
      {
         response.setField(VID_RCC, RCC_CHANNEL_IN_USE);
      }
   }
   else
   {
      writeAuditLog(AUDIT_SYSCFG, false, 0, _T("Access denied on event forwarder deletion"));
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }
   sendMessage(response);
}

/**
 * Rename event forwarder
 */
void ClientSession::renameEventForwarder(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   if (m_systemAccessRights & SYSTEM_ACCESS_SERVER_CONFIG)
   {
      wchar_t *name = request.getFieldAsString(VID_NAME);
      if ((name != nullptr) && (name[0] != 0))
      {
         if (IsEventForwarderExists(name))
         {
            wchar_t *newName = request.getFieldAsString(VID_NEW_NAME);
            if (!IsEventForwarderExists(newName))
            {
               writeAuditLog(AUDIT_SYSCFG, true, 0, _T("Event forwarder %s renamed to %s"), name, newName);
               RenameEventForwarder(name, newName); // releases name and newName
               response.setField(VID_RCC, RCC_SUCCESS);
            }
            else
            {
               MemFree(name);
               MemFree(newName);
               response.setField(VID_RCC, RCC_CHANNEL_ALREADY_EXIST);
            }
         }
         else
         {
            MemFree(name);
            response.setField(VID_RCC, RCC_NO_CHANNEL_NAME);
         }
      }
      else
      {
         MemFree(name);
         response.setField(VID_RCC, RCC_INVALID_CHANNEL_NAME);
      }
   }
   else
   {
      writeAuditLog(AUDIT_SYSCFG, false, 0, _T("Access denied on event forwarder rename"));
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }
   sendMessage(response);
}

/**
 * Get list of available event forwarder drivers
 */
void ClientSession::getEventForwarderDrivers(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   if (m_systemAccessRights & SYSTEM_ACCESS_SERVER_CONFIG)
   {
      GetEventForwarderDrivers(&response);
      response.setField(VID_RCC, RCC_SUCCESS);
   }
   else
   {
      writeAuditLog(AUDIT_SYSCFG, false, 0, _T("Access denied on reading event forwarder driver list"));
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }
   sendMessage(response);
}

/**
 * Collect information about objects that are using the event and send it back to client.
 */
void ClientSession::getEventRefences(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   if (checkSystemAccessRights(SYSTEM_ACCESS_VIEW_EVENT_DB) ||
       checkSystemAccessRights(SYSTEM_ACCESS_EDIT_EVENT_DB) ||
       checkSystemAccessRights(SYSTEM_ACCESS_EPP))
   {
      uint32_t eventCode = request.getFieldAsInt32(VID_EVENT_CODE);
      unique_ptr<ObjectArray<EventReference>> eventReferences = GetAllEventReferences(eventCode);

      response.setField(VID_NUM_ELEMENTS, eventReferences->size());
      uint32_t fieldId = VID_ELEMENT_LIST_BASE;
      for (int i = 0; i < eventReferences->size(); i++, fieldId += 100)
         eventReferences->get(i)->fillMessage(&response, fieldId);

      response.setField(VID_RCC, RCC_SUCCESS);
   }
   else
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
      writeAuditLog(AUDIT_SYSCFG, false, 0, L"Access denied getting event references");
   }

   sendMessage(response);
}
