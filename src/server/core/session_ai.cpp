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
** File: session_ai.cpp
**
**/

#include "nxcore.h"
#include <nms_incident.h>
#include <nxai.h>
#include <ai_messages.h>

void FillAITaskListMessage(NXCPMessage *msg, uint32_t userId);

/**
 * Query AI assistant
 */
void ClientSession::queryAiAssistant(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   if (!checkSystemAccessRights(SYSTEM_ACCESS_USE_AI_ASSISTANT))
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
      sendMessage(response);
      return;
   }

   uint32_t chatId = request.getFieldAsUInt32(VID_CHAT_ID);
   char *userMessage = request.getFieldAsUtf8String(VID_MESSAGE);
   uint32_t rcc;
   shared_ptr<Chat> chat = GetAIAssistantChat(chatId, m_userId, &rcc);
   if (chat != nullptr)
   {
      char *context = request.getFieldAsUtf8String(VID_AI_QUESTION_CONTEXT);
      char *answer = chat->sendRequest(userMessage, context);
      if (answer != nullptr)
      {
         response.setField(VID_RCC, RCC_SUCCESS);
         response.setFieldFromUtf8String(VID_MESSAGE, answer);
         chat->getContextUsage().fillMessage(&response);
         MemFree(answer);
      }
      else
      {
         response.setField(VID_RCC, RCC_SYSTEM_FAILURE);
      }
      MemFree(context);
   }
   else
   {
      response.setField(VID_RCC, rcc);
   }
   MemFree(userMessage);

   sendMessage(response);
}

/**
 * Create new AI assistant chat
 *
 * Called by:
 * CMD_CREATE_AI_ASSISTANT_CHAT
 *
 * Expected input parameters:
 * VID_INCIDENT_ID  (optional) Incident ID to bind chat to
 *
 * Return values:
 * VID_RCC                          Request completion code
 * VID_CHAT_ID                      Created chat ID
 * VID_INCIDENT_ID                  Bound incident ID (if specified)
 */
void ClientSession::createAiAssistantChat(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   if (!checkSystemAccessRights(SYSTEM_ACCESS_USE_AI_ASSISTANT))
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
      sendMessage(response);
      return;
   }

   // Get optional incident ID
   uint32_t incidentId = request.getFieldAsUInt32(VID_INCIDENT_ID);

   uint32_t rcc = RCC_SUCCESS;
   shared_ptr<Chat> chat = nullptr;

   // If incident specified, verify access rights
   if (incidentId != 0)
   {
      shared_ptr<Incident> incident = LoadIncidentById(incidentId);
      if (incident != nullptr)
      {
         shared_ptr<NetObj> sourceObject = FindObjectById(incident->getSourceObjectId());
         if ((sourceObject == nullptr) || !sourceObject->checkAccessRights(m_userId, OBJECT_ACCESS_READ))
         {
            rcc = RCC_ACCESS_DENIED;
         }
         else
         {
            chat = CreateAIAssistantChat(m_userId, incidentId, true, &rcc);
         }
      }
      else
      {
         rcc = RCC_INVALID_INCIDENT_ID;
      }
   }
   else
   {
      chat = CreateAIAssistantChat(m_userId, 0, true, &rcc);
   }

   if (chat != nullptr)
   {
      response.setField(VID_RCC, RCC_SUCCESS);
      response.setField(VID_CHAT_ID, chat->getId());
      if (incidentId != 0)
      {
         response.setField(VID_INCIDENT_ID, incidentId);
      }
   }
   else
   {
      response.setField(VID_RCC, rcc);
   }

   sendMessage(response);
}

/**
 * Clear AI assistant chat history
 *
 * Called by:
 * CMD_CLEAR_AI_ASSISTANT_CHAT
 *
 * Expected input parameters:
 * VID_CHAT_ID     Chat ID
 *
 * Return values:
 * VID_RCC                          Request completion code
 */
void ClientSession::clearAiAssistantChat(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   if (!checkSystemAccessRights(SYSTEM_ACCESS_USE_AI_ASSISTANT))
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
      sendMessage(response);
      return;
   }
   uint32_t chatId = request.getFieldAsUInt32(VID_CHAT_ID);
   response.setField(VID_RCC, ClearAIAssistantChat(chatId, m_userId));
   sendMessage(response);
}

/**
 * Delete AI assistant chat
 *
 * Called by:
 * CMD_DELETE_AI_ASSISTANT_CHAT
 *
 * Expected input parameters:
 * VID_CHAT_ID     Chat ID
 *
 * Return values:
 * VID_RCC                          Request completion code
 */
void ClientSession::deleteAiAssistantChat(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   if (!checkSystemAccessRights(SYSTEM_ACCESS_USE_AI_ASSISTANT))
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
      sendMessage(response);
      return;
   }
   uint32_t chatId = request.getFieldAsUInt32(VID_CHAT_ID);
   response.setField(VID_RCC, DeleteAIAssistantChat(chatId, m_userId));
   sendMessage(response);
}

/**
 * Get saved AI assistant chats of current user
 *
 * Called by:
 * CMD_GET_AI_ASSISTANT_CHATS
 *
 * Return values:
 * VID_RCC                          Request completion code
 * VID_NUM_ELEMENTS                 Number of chats
 * VID_ELEMENT_LIST_BASE            Chat list (10 fields per chat)
 */
void ClientSession::getAiAssistantChats(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   if (!checkSystemAccessRights(SYSTEM_ACCESS_USE_AI_ASSISTANT))
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
      sendMessage(response);
      return;
   }

   std::vector<AIChatSummary> chats;
   uint32_t rcc = GetAIAssistantChats(m_userId, &chats);
   if (rcc == RCC_SUCCESS)
   {
      uint32_t fieldId = VID_ELEMENT_LIST_BASE;
      for(const AIChatSummary& c : chats)
      {
         c.fillMessage(&response, fieldId);
         fieldId += 10;
      }
      response.setField(VID_NUM_ELEMENTS, static_cast<uint32_t>(chats.size()));
   }
   response.setField(VID_RCC, rcc);
   sendMessage(response);
}

/**
 * Get history of saved AI assistant chat
 *
 * Called by:
 * CMD_GET_AI_ASSISTANT_CHAT_HISTORY
 *
 * Expected input parameters:
 * VID_CHAT_ID     Chat ID
 *
 * Return values:
 * VID_RCC                          Request completion code
 * VID_ELEMENT_LIST_BASE            Chat summary (10 fields)
 * VID_NUM_ELEMENTS                 Number of messages
 * VID_ELEMENT_LIST_BASE + 10       Messages (10 fields per message)
 */
void ClientSession::getAiAssistantChatHistory(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   if (!checkSystemAccessRights(SYSTEM_ACCESS_USE_AI_ASSISTANT))
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
      sendMessage(response);
      return;
   }

   AIChatSummary summary;
   std::vector<AIChatHistoryMessage> messages;
   uint32_t rcc = GetAIAssistantChatHistory(request.getFieldAsUInt32(VID_CHAT_ID), m_userId, &summary, &messages);
   if (rcc == RCC_SUCCESS)
   {
      summary.fillMessage(&response, VID_ELEMENT_LIST_BASE);
      uint32_t fieldId = VID_ELEMENT_LIST_BASE + 10;
      for(const AIChatHistoryMessage& m : messages)
      {
         response.setFieldFromTime(fieldId, m.timestamp);
         response.setField(fieldId + 1, m.prompt);
         response.setFieldFromUtf8String(fieldId + 2, m.text.c_str());
         fieldId += 10;
      }
      response.setField(VID_NUM_ELEMENTS, static_cast<uint32_t>(messages.size()));
   }
   response.setField(VID_RCC, rcc);
   sendMessage(response);
}

/**
 * Update title or pinned flag of saved AI assistant chat
 *
 * Called by:
 * CMD_UPDATE_AI_ASSISTANT_CHAT
 *
 * Expected input parameters:
 * VID_CHAT_ID     Chat ID
 * VID_TITLE       (optional) New title
 * VID_IS_PINNED   (optional) New pinned flag
 *
 * Return values:
 * VID_RCC                          Request completion code
 */
void ClientSession::updateAiAssistantChat(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   if (!checkSystemAccessRights(SYSTEM_ACCESS_USE_AI_ASSISTANT))
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
      sendMessage(response);
      return;
   }

   uint32_t chatId = request.getFieldAsUInt32(VID_CHAT_ID);
   uint32_t rcc = RCC_SUCCESS;
   if (request.isFieldExist(VID_TITLE))
   {
      wchar_t title[256];
      request.getFieldAsString(VID_TITLE, title, 256);
      TrimW(title);
      rcc = RenameAIAssistantChat(chatId, m_userId, title);
   }
   if ((rcc == RCC_SUCCESS) && request.isFieldExist(VID_IS_PINNED))
   {
      rcc = SetAIAssistantChatPinned(chatId, m_userId, request.getFieldAsBoolean(VID_IS_PINNED));
   }
   response.setField(VID_RCC, rcc);
   sendMessage(response);
}

/**
 * Request AI assistant comment for given alarm
 *
 * Called by:
 * CMD_REQUEST_AI_ASSISTANT_COMMENT
 *
 * Expected input parameters:
 * VID_ALARM_ID     Alarm ID
 *
 * Return values:
 * VID_RCC                          Request completion code
 * VID_MESSAGE                      Comment text if request completed successfully
 */
void ClientSession::requestAiAssistantComment(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   if (!checkSystemAccessRights(SYSTEM_ACCESS_USE_AI_ASSISTANT))
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
      sendMessage(response);
      return;
   }

   uint32_t alarmId = request.getFieldAsUInt32(VID_ALARM_ID);
   Alarm *alarm = FindAlarmById(alarmId);
   if (alarm != nullptr)
   {
      shared_ptr<NetObj> object = FindObjectById(alarm->getSourceObject());
      if ((object != nullptr) && object->checkAccessRights(m_userId, OBJECT_ACCESS_READ | OBJECT_ACCESS_READ_ALARMS) &&
          alarm->checkCategoryAccess(this))
      {
         String text = alarm->requestAIAssistantComment(m_userId);
         if (!text.isEmpty())
         {
            response.setField(VID_RCC, RCC_SUCCESS);
            response.setField(VID_MESSAGE, text);
         }
         else
         {
            response.setField(VID_RCC, RCC_RESOURCE_NOT_AVAILABLE);
         }
      }
      else
      {
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
      }
      delete alarm; // FindAlarmById() creates copy of alarm
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_ALARM_ID);
   }

   sendMessage(response);
}

/**
 * Get list of AI skills and tools (with disabled status)
 */
void ClientSession::getAiSkillsAndTools(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   if (checkSystemAccessRights(SYSTEM_ACCESS_MANAGE_AI_SKILLS) || checkSystemAccessRights(SYSTEM_ACCESS_USE_AI_ASSISTANT))
   {
      FillAISkillsAndToolsMessage(&response);
      response.setField(VID_RCC, RCC_SUCCESS);
   }
   else
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }
   sendMessage(response);
}

/**
 * Modify AI disabled list (add/remove items)
 */
void ClientSession::modifyAiDisabledList(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   if (checkSystemAccessRights(SYSTEM_ACCESS_MANAGE_AI_SKILLS))
   {
      bool add = !request.getFieldAsBoolean(VID_IS_DELETED);
      TCHAR typeStr[2];
      request.getFieldAsString(VID_ITEM_TYPE, typeStr, 2);
      char name[128];
      request.getFieldAsUtf8String(VID_NAME, name, 128);

      bool success;
      if (add)
         success = AddAIDisabledItem(static_cast<char>(typeStr[0]), name);
      else
         success = RemoveAIDisabledItem(static_cast<char>(typeStr[0]), name);

      if (success)
      {
         response.setField(VID_RCC, RCC_SUCCESS);
         writeAuditLog(AUDIT_SYSCFG, true, 0, L"AI %s \"%hs\" %s disabled list",
            (typeStr[0] == 'S') ? L"skill" : L"function", name,
            add ? L"added to" : L"removed from");
      }
      else
      {
         response.setField(VID_RCC, RCC_DB_FAILURE);
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }
   sendMessage(response);
}

/**
 * Get AI tasks
 */
void ClientSession::getAiTasks(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   FillAITaskListMessage(&response, m_userId);
   response.setField(VID_RCC, RCC_SUCCESS);
   sendMessage(response);
}

/**
 * Delete AI task
 */
void ClientSession::deleteAiTask(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   uint32_t taskId = request.getFieldAsUInt32(VID_TASK_ID);
   uint32_t rcc = DeleteAITask(taskId, m_userId);
   response.setField(VID_RCC, rcc);
   if (rcc == RCC_SUCCESS)
   {
      writeAuditLog(AUDIT_SYSCFG, true, 0, L"AI task %u deleted", taskId);
   }
   else if (rcc == RCC_ACCESS_DENIED)
   {
      writeAuditLog(AUDIT_SYSCFG, false, 0, L"Access denied on deleting AI task %u", taskId);
   }
   sendMessage(response);
}

/**
 * Add AI task
 */
void ClientSession::addAiTask(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   if (checkSystemAccessRights(SYSTEM_ACCESS_USE_AI_ASSISTANT) || checkSystemAccessRights(SYSTEM_ACCESS_MANAGE_AI_TASKS))
   {
      wchar_t *description = request.getFieldAsString(VID_DESCRIPTION);
      wchar_t *prompt = request.getFieldAsString(VID_PROMPT);
      if ((description != nullptr) && (prompt != nullptr) && (description[0] != 0) && (prompt[0] != 0))
      {
         uint32_t taskId = RegisterAITask(description, m_userId, prompt);
         response.setField(VID_RCC, RCC_SUCCESS);
         response.setField(VID_TASK_ID, taskId);
         writeAuditLog(AUDIT_SYSCFG, true, 0, L"AI task %u added", taskId);
      }
      else
      {
         response.setField(VID_RCC, RCC_INVALID_ARGUMENT);
      }
      MemFree(description);
      MemFree(prompt);
   }
   else
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
      writeAuditLog(AUDIT_SYSCFG, false, 0, L"Access denied on adding AI task");
   }
   sendMessage(response);
}

/**
 * Handle AI assistant question response from client
 *
 * Called by:
 * CMD_AI_ASSISTANT_RESPONSE
 *
 * Expected input parameters:
 * VID_CHAT_ID              Chat ID
 * VID_AI_QUESTION_ID       Question ID
 * VID_AI_RESPONSE_POSITIVE Response for binary questions (true/false)
 * VID_AI_RESPONSE_OPTION   Selected option index for multiple choice (-1 if not applicable)
 *
 * Return values:
 * VID_RCC                  Request completion code
 */
void ClientSession::handleAiQuestionResponse(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   if (checkSystemAccessRights(SYSTEM_ACCESS_USE_AI_ASSISTANT))
   {
      uint32_t chatId = request.getFieldAsUInt32(VID_CHAT_ID);
      uint32_t rcc;
      shared_ptr<Chat> chat = GetAIAssistantChat(chatId, m_userId, &rcc);
      if (chat != nullptr)
      {
         uint64_t questionId = request.getFieldAsUInt64(VID_AI_QUESTION_ID);
         bool positive = request.getFieldAsBoolean(VID_AI_RESPONSE_POSITIVE);
         int32_t selectedOption = request.getFieldAsInt32(VID_AI_RESPONSE_OPTION);
         chat->handleQuestionResponse(questionId, positive, selectedOption);
         response.setField(VID_RCC, RCC_SUCCESS);
      }
      else
      {
         response.setField(VID_RCC, rcc);
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }

   sendMessage(response);
}

/**
 * Get AI messages for current user
 *
 * Called by:
 * CMD_GET_AI_MESSAGES
 */
void ClientSession::getAIMessages(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   unique_ptr<SharedObjectArray<AIMessage>> messages = GetAIMessagesForUser(m_userId);
   response.setField(VID_NUM_ELEMENTS, static_cast<uint32_t>(messages->size()));
   uint32_t fieldId = VID_ELEMENT_LIST_BASE;
   for (int i = 0; i < messages->size(); i++)
   {
      messages->get(i)->fillMessage(&response, fieldId, m_userId);
      fieldId += 20;
   }
   response.setField(VID_RCC, RCC_SUCCESS);

   sendMessage(response);
}

/**
 * Set AI message status (read, approve, reject)
 *
 * Called by:
 * CMD_SET_AI_MESSAGE_STATUS
 *
 * Expected input parameters:
 * VID_AI_MESSAGE_ID    Message ID
 * VID_AI_MESSAGE_STATUS New status (1=read, 2=approved, 3=rejected)
 */
void ClientSession::setAIMessageStatus(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   uint32_t messageId = request.getFieldAsUInt32(VID_AI_MESSAGE_ID);
   AIMessageStatus newStatus = AIMessageStatusFromInt(request.getFieldAsInt32(VID_AI_MESSAGE_STATUS));

   uint32_t rcc;
   switch (newStatus)
   {
      case AI_MSG_STATUS_READ:
         rcc = MarkAIMessageAsRead(messageId, m_userId);
         break;
      case AI_MSG_STATUS_APPROVED:
         rcc = ApproveAIMessage(messageId, m_userId);
         break;
      case AI_MSG_STATUS_REJECTED:
         rcc = RejectAIMessage(messageId, m_userId);
         break;
      default:
         rcc = RCC_INVALID_ARGUMENT;
         break;
   }

   response.setField(VID_RCC, rcc);
   sendMessage(response);
}

/**
 * Delete AI message
 *
 * Called by:
 * CMD_DELETE_AI_MESSAGE
 *
 * Expected input parameters:
 * VID_AI_MESSAGE_ID    Message ID
 */
void ClientSession::deleteAIMessage(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   uint32_t messageId = request.getFieldAsUInt32(VID_AI_MESSAGE_ID);
   uint32_t rcc = DeleteAIMessage(messageId, m_userId);

   response.setField(VID_RCC, rcc);
   sendMessage(response);
}

/**
 * Get AI memory entries readable by current user
 *
 * Called by:
 * CMD_GET_AI_MEMORY
 */
void ClientSession::getAiMemory(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   FillAIMemoryListMessage(&response, m_userId);
   response.setField(VID_RCC, RCC_SUCCESS);
   sendMessage(response);
}

/**
 * Create or modify AI memory entry. Access is checked by the memory store based on entry scope and user rights.
 *
 * Called by:
 * CMD_MODIFY_AI_MEMORY_ENTRY
 *
 * Expected input parameters:
 * VID_RECORD_ID      Entry ID (0 to create new entry)
 * VID_MEMORY_SCOPE   Scope (create only): 0 = environment, 1 = user, 2 = object
 * VID_SCOPE_ID       Scope ID (create only): user ID or object ID
 * VID_TITLE          Title (optional on modify)
 * VID_MESSAGE        Content (optional on modify)
 * VID_LOCKED         Locked flag (optional on modify)
 */
void ClientSession::modifyAiMemoryEntry(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   uint32_t entryId = request.getFieldAsUInt32(VID_RECORD_ID);
   char *title = request.isFieldExist(VID_TITLE) ? request.getFieldAsUtf8String(VID_TITLE) : nullptr;
   char *content = request.isFieldExist(VID_MESSAGE) ? request.getFieldAsUtf8String(VID_MESSAGE) : nullptr;

   uint32_t rcc;
   std::string errorText;
   if (entryId == 0)
   {
      int scope = request.getFieldAsInt16(VID_MEMORY_SCOPE);
      if ((scope >= 0) && (scope <= 2))
      {
         rcc = CreateAIMemoryEntry(static_cast<AIMemoryScope>(scope), request.getFieldAsUInt32(VID_SCOPE_ID), CHECK_NULL_EX_A(title), CHECK_NULL_EX_A(content),
            request.getFieldAsBoolean(VID_LOCKED), false, m_userId, &entryId, &errorText);
      }
      else
      {
         rcc = RCC_INVALID_ARGUMENT;
      }
   }
   else
   {
      json_t *changes = json_object();
      if (title != nullptr)
         json_object_set_new(changes, "title", json_string(title));
      if (content != nullptr)
         json_object_set_new(changes, "content", json_string(content));
      if (request.isFieldExist(VID_LOCKED))
         json_object_set_new(changes, "locked", json_boolean(request.getFieldAsBoolean(VID_LOCKED)));
      rcc = ModifyAIMemoryEntry(entryId, changes, false, m_userId, &errorText);
      json_decref(changes);
   }

   response.setField(VID_RCC, rcc);
   if (rcc == RCC_SUCCESS)
   {
      response.setField(VID_RECORD_ID, entryId);
      writeAuditLog(AUDIT_AI, true, 0, L"AI memory entry [%u] %s", entryId, (request.getFieldAsUInt32(VID_RECORD_ID) == 0) ? L"created" : L"modified");
   }
   else
   {
      if (!errorText.empty())
         response.setFieldFromUtf8String(VID_ERROR_TEXT, errorText.c_str());
      if (rcc == RCC_ACCESS_DENIED)
         writeAuditLog(AUDIT_AI, false, 0, L"Access denied on changing AI memory entry [%u]", entryId);
   }
   MemFree(title);
   MemFree(content);
   sendMessage(response);
}

/**
 * Delete AI memory entry
 *
 * Called by:
 * CMD_DELETE_AI_MEMORY_ENTRY
 *
 * Expected input parameters:
 * VID_RECORD_ID   Entry ID
 */
void ClientSession::deleteAiMemoryEntry(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   uint32_t entryId = request.getFieldAsUInt32(VID_RECORD_ID);
   uint32_t rcc = DeleteAIMemoryEntry(entryId, false, m_userId);
   response.setField(VID_RCC, rcc);
   if (rcc == RCC_SUCCESS)
      writeAuditLog(AUDIT_AI, true, 0, L"AI memory entry [%u] deleted", entryId);
   else if (rcc == RCC_ACCESS_DENIED)
      writeAuditLog(AUDIT_AI, false, 0, L"Access denied on deleting AI memory entry [%u]", entryId);
   sendMessage(response);
}

/**
 * Get AI operator instances
 *
 * Called by:
 * CMD_GET_AI_OPERATORS
 */
void ClientSession::getAiOperators(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   if (checkSystemAccessRights(SYSTEM_ACCESS_MANAGE_AI_OPERATORS))
   {
      FillAIOperatorListMessage(&response);
      response.setField(VID_RCC, RCC_SUCCESS);
   }
   else
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }
   sendMessage(response);
}

/**
 * Create or modify AI operator instance
 *
 * Called by:
 * CMD_MODIFY_AI_OPERATOR
 *
 * Expected input parameters:
 * VID_AI_OPERATOR_ID   Instance ID (0 to create new instance)
 * VID_NAME             Instance name (optional on modify)
 * VID_DESCRIPTION      Description (optional)
 * VID_ENABLED          Enable flag (optional)
 * VID_FILTER           Scope filter (optional)
 * VID_AI_MODEL_SLOT    Model slot name (optional)
 * VID_MIN_INTERVAL     Minimum execution interval in seconds (optional)
 * VID_MAX_INTERVAL     Maximum execution interval in seconds (optional)
 * VID_AI_TOKEN_BUDGET  Daily LLM token budget, 0 = unlimited (optional)
 * VID_PROMPT           Persona prompt (optional)
 * VID_RETENTION_TIME   Observation retention days, 0 = server default (optional)
 * VID_MAX_RECORDS      Observation record cap, 0 = server default (optional)
 * VID_INSTRUCTIONS     Standing instructions (optional)
 * VID_LOCKED           Standing instructions lock flag (optional)
 * VID_USER_ID          Owner user ID - account the instance executes as (optional, defaults to AI operator account on create)
 *
 * Return values:
 * VID_RCC              Request completion code
 * VID_AI_OPERATOR_ID   Instance ID (on success)
 */
void ClientSession::modifyAiOperator(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   if (checkSystemAccessRights(SYSTEM_ACCESS_MANAGE_AI_OPERATORS))
   {
      json_t *config = json_object();

      static const struct { uint32_t fieldId; const char *tag; } stringFields[] =
      {
         { VID_NAME, "name" },
         { VID_DESCRIPTION, "description" },
         { VID_FILTER, "scopeFilter" },
         { VID_AI_MODEL_SLOT, "modelSlot" },
         { VID_PROMPT, "personaPrompt" },
         { VID_INSTRUCTIONS, "instructions" },
         { 0, nullptr }
      };
      for(int i = 0; stringFields[i].tag != nullptr; i++)
      {
         if (request.isFieldExist(stringFields[i].fieldId))
         {
            char *value = request.getFieldAsUtf8String(stringFields[i].fieldId);
            json_object_set_new(config, stringFields[i].tag, json_string(CHECK_NULL_EX_A(value)));
            MemFree(value);
         }
      }

      if (request.isFieldExist(VID_ENABLED))
         json_object_set_new(config, "enabled", json_boolean(request.getFieldAsBoolean(VID_ENABLED)));
      if (request.isFieldExist(VID_LOCKED))
         json_object_set_new(config, "instructionsLocked", json_boolean(request.getFieldAsBoolean(VID_LOCKED)));
      if (request.isFieldExist(VID_MIN_INTERVAL))
         json_object_set_new(config, "minInterval", json_integer(request.getFieldAsUInt32(VID_MIN_INTERVAL)));
      if (request.isFieldExist(VID_MAX_INTERVAL))
         json_object_set_new(config, "maxInterval", json_integer(request.getFieldAsUInt32(VID_MAX_INTERVAL)));
      if (request.isFieldExist(VID_AI_TOKEN_BUDGET))
         json_object_set_new(config, "dailyTokenBudget", json_integer(request.getFieldAsUInt32(VID_AI_TOKEN_BUDGET)));
      if (request.isFieldExist(VID_RETENTION_TIME))
         json_object_set_new(config, "observationRetentionDays", json_integer(request.getFieldAsUInt32(VID_RETENTION_TIME)));
      if (request.isFieldExist(VID_MAX_RECORDS))
         json_object_set_new(config, "observationMaxRecords", json_integer(request.getFieldAsUInt32(VID_MAX_RECORDS)));
      bool ownerGiven = request.isFieldExist(VID_USER_ID);
      if (ownerGiven)
         json_object_set_new(config, "ownerUserId", json_integer(request.getFieldAsUInt32(VID_USER_ID)));

      uint32_t instanceId = request.getFieldAsUInt32(VID_AI_OPERATOR_ID);
      bool create = (instanceId == 0);
      bool ownerDenied = false;
      uint32_t rcc = create ? CreateAIOperatorInstance(config, m_userId, &instanceId) : ModifyAIOperatorInstance(instanceId, config, m_userId, &ownerDenied);
      json_decref(config);
      response.setField(VID_RCC, rcc);
      if (rcc == RCC_SUCCESS)
      {
         response.setField(VID_AI_OPERATOR_ID, instanceId);
         writeAuditLog(AUDIT_SYSCFG, true, 0, L"AI operator instance [%u] %s", instanceId, create ? L"created" : L"modified");
         if (ownerGiven)
            writeAuditLog(AUDIT_SYSCFG, true, 0, L"AI operator instance [%u] owner set to user [%u]", instanceId, request.getFieldAsUInt32(VID_USER_ID));
      }
      else if (rcc == RCC_ACCESS_DENIED)
      {
         if (create)   // Creation can only be denied because of owner selection
            writeAuditLog(AUDIT_SYSCFG, false, 0, L"Access denied on setting user [%u] as owner of new AI operator instance", request.getFieldAsUInt32(VID_USER_ID));
         else if (ownerDenied)
            writeAuditLog(AUDIT_SYSCFG, false, 0, L"Access denied on setting user [%u] as owner of AI operator instance [%u]", request.getFieldAsUInt32(VID_USER_ID), instanceId);
         else
            writeAuditLog(AUDIT_SYSCFG, false, 0, L"Access denied on changing AI operator instance [%u]", instanceId);
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
      writeAuditLog(AUDIT_SYSCFG, false, 0, L"Access denied on changing AI operator instance");
   }
   sendMessage(response);
}

/**
 * Delete AI operator instance
 *
 * Called by:
 * CMD_DELETE_AI_OPERATOR
 *
 * Expected input parameters:
 * VID_AI_OPERATOR_ID   Instance ID
 */
void ClientSession::deleteAiOperator(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   uint32_t instanceId = request.getFieldAsUInt32(VID_AI_OPERATOR_ID);
   if (checkSystemAccessRights(SYSTEM_ACCESS_MANAGE_AI_OPERATORS))
   {
      uint32_t rcc = DeleteAIOperatorInstance(instanceId, m_userId);
      response.setField(VID_RCC, rcc);
      if (rcc == RCC_SUCCESS)
         writeAuditLog(AUDIT_SYSCFG, true, 0, L"AI operator instance [%u] deleted", instanceId);
      else if (rcc == RCC_ACCESS_DENIED)
         writeAuditLog(AUDIT_SYSCFG, false, 0, L"Access denied on deleting AI operator instance [%u]", instanceId);
   }
   else
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
      writeAuditLog(AUDIT_SYSCFG, false, 0, L"Access denied on deleting AI operator instance [%u]", instanceId);
   }
   sendMessage(response);
}

/**
 * Reset AI operator instance accumulated state (memento, focus, watch list, cycle counter)
 *
 * Called by:
 * CMD_RESET_AI_OPERATOR
 *
 * Expected input parameters:
 * VID_AI_OPERATOR_ID   Instance ID
 */
void ClientSession::resetAiOperator(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   uint32_t instanceId = request.getFieldAsUInt32(VID_AI_OPERATOR_ID);
   if (checkSystemAccessRights(SYSTEM_ACCESS_MANAGE_AI_OPERATORS))
   {
      uint32_t rcc = ResetAIOperatorInstanceMemento(instanceId, m_userId);
      response.setField(VID_RCC, rcc);
      if (rcc == RCC_SUCCESS)
         writeAuditLog(AUDIT_SYSCFG, true, 0, L"AI operator instance [%u] accumulated state reset", instanceId);
      else if (rcc == RCC_ACCESS_DENIED)
         writeAuditLog(AUDIT_SYSCFG, false, 0, L"Access denied on resetting AI operator instance [%u]", instanceId);
   }
   else
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
      writeAuditLog(AUDIT_SYSCFG, false, 0, L"Access denied on resetting AI operator instance [%u]", instanceId);
   }
   sendMessage(response);
}

/**
 * Set AI operator observation state (acknowledge/dismiss)
 *
 * Called by:
 * CMD_SET_AI_OBSERVATION_STATE
 *
 * Expected input parameters:
 * VID_AI_OBSERVATION_ID   Observation ID
 * VID_STATE               New state (0=new, 1=acknowledged, 2=dismissed)
 */
void ClientSession::setAiObservationState(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   int state = request.getFieldAsInt32(VID_STATE);
   if ((state >= 0) && (state <= 2))
   {
      int64_t observationId = request.getFieldAsInt64(VID_AI_OBSERVATION_ID);
      AIObservationState newState = static_cast<AIObservationState>(state);

      // Access control (per-object, or AI operator management right for server-level observations)
      // is enforced inside UpdateAIOperatorObservationState()
      uint32_t objectId = 0;
      uint32_t rcc = UpdateAIOperatorObservationState(observationId, newState, m_userId, &objectId);
      if (rcc == RCC_SUCCESS)
         writeAuditLog(AUDIT_OBJECTS, true, objectId, L"AI operator observation [" INT64_FMT L"] state changed to %s", observationId,
            (newState == AIObservationState::ACKNOWLEDGED) ? L"acknowledged" : ((newState == AIObservationState::DISMISSED) ? L"dismissed" : L"new"));
      else if (rcc == RCC_ACCESS_DENIED)
         writeAuditLog(AUDIT_OBJECTS, false, objectId, L"Access denied on changing state of AI operator observation [" INT64_FMT L"]", observationId);
      response.setField(VID_RCC, rcc);
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_ARGUMENT);
   }
   sendMessage(response);
}

/**
 * Get standing checks of AI operator instance
 *
 * Called by:
 * CMD_GET_AI_OPERATOR_CHECKS
 *
 * Expected input parameters:
 * VID_AI_OPERATOR_ID   Instance ID
 */
void ClientSession::getAiOperatorChecks(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   if (checkSystemAccessRights(SYSTEM_ACCESS_MANAGE_AI_OPERATORS))
   {
      response.setField(VID_RCC, FillAIOperatorCheckListMessage(request.getFieldAsUInt32(VID_AI_OPERATOR_ID), &response));
   }
   else
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }
   sendMessage(response);
}

/**
 * Create or modify standing check of AI operator instance
 *
 * Called by:
 * CMD_MODIFY_AI_OPERATOR_CHECK
 *
 * Expected input parameters:
 * VID_AI_OPERATOR_ID     Instance ID
 * VID_CHECK_ID           Check ID (0 to create new check)
 * VID_NAME               Check name (optional on modify)
 * VID_DESCRIPTION        Description (optional)
 * VID_ENABLED            Enable flag (optional)
 * VID_LOCKED             Lock flag (optional)
 * VID_SCRIPT             NXSL source (optional on modify)
 * VID_POLLING_INTERVAL   Run interval in seconds (optional)
 * VID_OBJECT_ID          Bound object ID, 0 = none (optional)
 * VID_ACTION_TYPE        Action: 0 = wake, 1 = observe (optional)
 * VID_COOLDOWN           Cooldown in seconds (optional)
 * VID_RENOTIFY_INTERVAL  Renotify interval in seconds (optional)
 *
 * Return values:
 * VID_RCC                Request completion code
 * VID_CHECK_ID           Check ID (on success)
 * VID_ERROR_TEXT         Diagnostic message (on validation or compilation failure)
 */
void ClientSession::modifyAiOperatorCheck(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   uint32_t instanceId = request.getFieldAsUInt32(VID_AI_OPERATOR_ID);
   uint32_t checkId = request.getFieldAsUInt32(VID_CHECK_ID);
   if (checkSystemAccessRights(SYSTEM_ACCESS_MANAGE_AI_OPERATORS))
   {
      json_t *config = json_object();

      static const struct { uint32_t fieldId; const char *tag; } stringFields[] =
      {
         { VID_NAME, "name" },
         { VID_DESCRIPTION, "description" },
         { VID_SCRIPT, "source" },
         { 0, nullptr }
      };
      for(int i = 0; stringFields[i].tag != nullptr; i++)
      {
         if (request.isFieldExist(stringFields[i].fieldId))
         {
            char *value = request.getFieldAsUtf8String(stringFields[i].fieldId);
            json_object_set_new(config, stringFields[i].tag, json_string(CHECK_NULL_EX_A(value)));
            MemFree(value);
         }
      }

      static const struct { uint32_t fieldId; const char *tag; } integerFields[] =
      {
         { VID_POLLING_INTERVAL, "interval" },
         { VID_OBJECT_ID, "objectId" },
         { VID_ACTION_TYPE, "action" },
         { VID_COOLDOWN, "cooldown" },
         { VID_RENOTIFY_INTERVAL, "renotifyInterval" },
         { 0, nullptr }
      };
      for(int i = 0; integerFields[i].tag != nullptr; i++)
      {
         if (request.isFieldExist(integerFields[i].fieldId))
            json_object_set_new(config, integerFields[i].tag, json_integer(request.getFieldAsUInt32(integerFields[i].fieldId)));
      }

      if (request.isFieldExist(VID_ENABLED))
         json_object_set_new(config, "enabled", json_boolean(request.getFieldAsBoolean(VID_ENABLED)));
      if (request.isFieldExist(VID_LOCKED))
         json_object_set_new(config, "locked", json_boolean(request.getFieldAsBoolean(VID_LOCKED)));

      bool create = (checkId == 0);
      MutableString errorText;
      uint32_t rcc = create ?
         CreateAIOperatorCheck(instanceId, config, m_userId, &checkId, &errorText) :
         ModifyAIOperatorCheck(instanceId, checkId, config, m_userId, &errorText);
      json_decref(config);
      response.setField(VID_RCC, rcc);
      if (rcc == RCC_SUCCESS)
      {
         response.setField(VID_CHECK_ID, checkId);
         writeAuditLog(AUDIT_SYSCFG, true, 0, L"Standing check [%u] of AI operator instance [%u] %s", checkId, instanceId, create ? L"created" : L"modified");
      }
      else if (rcc == RCC_ACCESS_DENIED)
      {
         writeAuditLog(AUDIT_SYSCFG, false, 0, L"Access denied on changing standing check of AI operator instance [%u]", instanceId);
      }
      else if (!errorText.isEmpty())
      {
         response.setField(VID_ERROR_TEXT, errorText);
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
      writeAuditLog(AUDIT_SYSCFG, false, 0, L"Access denied on changing standing check of AI operator instance [%u]", instanceId);
   }
   sendMessage(response);
}

/**
 * Delete standing check of AI operator instance
 *
 * Called by:
 * CMD_DELETE_AI_OPERATOR_CHECK
 *
 * Expected input parameters:
 * VID_AI_OPERATOR_ID   Instance ID
 * VID_CHECK_ID         Check ID
 */
void ClientSession::deleteAiOperatorCheck(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   uint32_t instanceId = request.getFieldAsUInt32(VID_AI_OPERATOR_ID);
   uint32_t checkId = request.getFieldAsUInt32(VID_CHECK_ID);
   if (checkSystemAccessRights(SYSTEM_ACCESS_MANAGE_AI_OPERATORS))
   {
      uint32_t rcc = DeleteAIOperatorCheck(instanceId, checkId, m_userId);
      response.setField(VID_RCC, rcc);
      if (rcc == RCC_SUCCESS)
         writeAuditLog(AUDIT_SYSCFG, true, 0, L"Standing check [%u] of AI operator instance [%u] deleted", checkId, instanceId);
      else if (rcc == RCC_ACCESS_DENIED)
         writeAuditLog(AUDIT_SYSCFG, false, 0, L"Access denied on deleting standing check [%u] of AI operator instance [%u]", checkId, instanceId);
   }
   else
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
      writeAuditLog(AUDIT_SYSCFG, false, 0, L"Access denied on deleting standing check [%u] of AI operator instance [%u]", checkId, instanceId);
   }
   sendMessage(response);
}

/**
 * Get standing instructions history of AI operator instance
 *
 * Called by:
 * CMD_GET_AI_OPERATOR_INSTR_HISTORY
 *
 * Expected input parameters:
 * VID_AI_OPERATOR_ID   Instance ID
 *
 * Return values:
 * VID_RCC              Request completion code
 * VID_NUM_ELEMENTS     Number of history records
 * Records starting at VID_ELEMENT_LIST_BASE with stride 10: record ID, iteration, timestamp, previous text
 */
void ClientSession::getAiOperatorInstructionsHistory(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   if (checkSystemAccessRights(SYSTEM_ACCESS_MANAGE_AI_OPERATORS))
   {
      response.setField(VID_RCC, FillAIOperatorInstructionsHistoryMessage(request.getFieldAsUInt32(VID_AI_OPERATOR_ID), &response));
   }
   else
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }
   sendMessage(response);
}
