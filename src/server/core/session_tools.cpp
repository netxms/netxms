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
** File: session_tools.cpp
**
**/

#include "nxcore.h"

#define DEBUG_TAG _T("client.session")

/**
 * Send tool list to client
 */
void ClientSession::getObjectTools(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   response.setField(VID_RCC, GetObjectToolsIntoMessage(&response, m_userId, checkSystemAccessRights(SYSTEM_ACCESS_MANAGE_TOOLS), m_language));
   sendMessage(response);
}

/**
 * Send tool list to client
 */
void ClientSession::getObjectToolDetails(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   if (checkSystemAccessRights(SYSTEM_ACCESS_MANAGE_TOOLS))
   {
      response.setField(VID_RCC, GetObjectToolDetailsIntoMessage(request.getFieldAsUInt32(VID_TOOL_ID), &response));
   }
   else
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
      WriteAuditLog(AUDIT_SYSCFG, FALSE, m_userId, m_workstation, m_id, 0, _T("Access denied on reading object tool details"));
   }
   sendMessage(response);
}

/**
 * Update object tool
 */
void ClientSession::updateObjectTool(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   if (m_systemAccessRights & SYSTEM_ACCESS_MANAGE_TOOLS)
   {
      uint32_t rcc = UpdateObjectToolFromMessage(request);
      response.setField(VID_RCC, rcc);
      if (rcc == RCC_SUCCESS)
         writeAuditLog(AUDIT_SYSCFG, true, 0, _T("Object tool [%u] updated"), request.getFieldAsUInt32(VID_TOOL_ID));
   }
   else
   {
      writeAuditLog(AUDIT_SYSCFG, false, 0, _T("Access denied on updating object tool [%u]"), request.getFieldAsUInt32(VID_TOOL_ID));
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }
   sendMessage(response);
}

/**
 * Delete object tool
 */
void ClientSession::deleteObjectTool(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   uint32_t toolId = request.getFieldAsUInt32(VID_TOOL_ID);
   if (m_systemAccessRights & SYSTEM_ACCESS_MANAGE_TOOLS)
   {
      uint32_t rcc = DeleteObjectToolFromDB(toolId);
      response.setField(VID_RCC, rcc);
      if (rcc == RCC_SUCCESS)
         writeAuditLog(AUDIT_SYSCFG, true, 0, _T("Object tool [%u] deleted"), toolId);
   }
   else
   {
      writeAuditLog(AUDIT_SYSCFG, false, 0, _T("Access denied on deleting object tool [%u]"), toolId);
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }
   sendMessage(response);
}

/**
 * Change Object Tool status (enabled/disabled)
 */
void ClientSession::changeObjectToolStatus(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   if (m_systemAccessRights & SYSTEM_ACCESS_MANAGE_TOOLS)
   {
      uint32_t toolID = request.getFieldAsUInt32(VID_TOOL_ID);
      response.setField(VID_RCC, ChangeObjectToolStatus(toolID, request.getFieldAsBoolean(VID_STATE)));
   }
   else
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }
   sendMessage(response);
}

/**
 * Generate ID for new object tool
 */
void ClientSession::generateObjectToolId(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   if (checkSystemAccessRights(SYSTEM_ACCESS_MANAGE_TOOLS))
   {
      response.setField(VID_TOOL_ID, CreateUniqueId(IDG_OBJECT_TOOL));
   }
   else
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }
   sendMessage(response);
}

/**
 * Execute table tool (either SNMP or agent table)
 */
void ClientSession::execTableTool(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   // Check if tool exist and has correct type
   uint32_t toolId = request.getFieldAsUInt32(VID_TOOL_ID);
   if (IsTableTool(toolId))
   {
      if (checkSystemAccessRights(SYSTEM_ACCESS_MANAGE_TOOLS) || CheckObjectToolAccess(toolId, m_userId))
      {
         shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID), OBJECT_NODE);
         if (object != nullptr)
         {
            if (object->checkAccessRights(m_userId, OBJECT_ACCESS_READ))
            {
               StringMap inputFields(request, VID_FIELD_LIST_BASE, VID_NUM_FIELDS);
               StringList maskedFields;
               uint32_t rcc = GetObjectToolPasswordFields(toolId, &maskedFields);
               if (rcc == RCC_SUCCESS)
                  rcc = ExecuteTableTool(toolId, static_pointer_cast<Node>(object), request.getId(), this, &inputFields, &maskedFields);
               if (rcc == RCC_SUCCESS)
               {
                  String inputFieldsLog = BuildAuditInputFieldsString(inputFields, &maskedFields);
                  writeAuditLog(AUDIT_OBJECTS, true, object->getId(), L"Executed table tool [%u] on node %s%s", toolId, object->getName(), inputFieldsLog.cstr());
               }
               response.setField(VID_RCC, rcc);
            }
            else
            {
               writeAuditLog(AUDIT_OBJECTS, false, object->getId(), L"Access denied on executing table tool [%u]", toolId);
               response.setField(VID_RCC, RCC_ACCESS_DENIED);
            }
         }
         else
         {
            response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
         }
      }
      else
      {
         writeAuditLog(AUDIT_OBJECTS, false, request.getFieldAsUInt32(VID_OBJECT_ID), _T("Access denied on executing table tool [%u]"), toolId);
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_TOOL_ID);
   }

   sendMessage(response);
}

/**
 * Execute server side command on object
 */
void ClientSession::executeServerCommand(const NXCPMessage& request)
{
	NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

	uint32_t nodeId = request.getFieldAsUInt32(VID_OBJECT_ID);
	shared_ptr<NetObj> object = FindObjectById(nodeId);
	if (object != nullptr)
	{
		if (object->checkAccessRights(m_userId, OBJECT_ACCESS_CONTROL))
		{
			if ((object->getObjectClass() == OBJECT_NODE) || (object->getObjectClass() == OBJECT_CONTAINER) ||
			         (object->getObjectClass() == OBJECT_COLLECTOR) || (object->getObjectClass() == OBJECT_SERVICEROOT) ||
			         (object->getObjectClass() == OBJECT_FACILITY) || (object->getObjectClass() == OBJECT_POWERDOMAIN) ||
			         (object->getObjectClass() == OBJECT_COOLINGZONE) || (object->getObjectClass() == OBJECT_ROOM) ||
			         (object->getObjectClass() == OBJECT_SUBNET) || (object->getObjectClass() == OBJECT_CLUSTER) ||
			         (object->getObjectClass() == OBJECT_ZONE))
			{
		      unique_ptr<Alarm> alarm(FindAlarmById(request.getFieldAsUInt32(VID_ALARM_ID)));
		      if ((alarm != nullptr) && !object->checkAccessRights(m_userId, OBJECT_ACCESS_READ_ALARMS) && !alarm->checkCategoryAccess(this))
		      {
		         response.setField(VID_RCC, RCC_ACCESS_DENIED);
		         sendMessage(response);
		         return;
		      }
			   shared_ptr<ServerCommandExecutor> commandExecutor = ServerCommandExecutor::createFromMessage(request, alarm.get(), this);
            uint32_t taskId = commandExecutor->getId();
			   m_serverCommands.put(taskId, commandExecutor);
			   if (commandExecutor->execute())
			   {
			      debugPrintf(5, _T("Started process executor %u for command %s, node id %d"), taskId, commandExecutor->getMaskedCommand(), nodeId);
               StringMap inputFields(request, VID_FIELD_LIST_BASE, VID_NUM_FIELDS);
               StringList maskedFields(request, VID_MASKED_FIELD_LIST_BASE, VID_NUM_MASKED_FIELDS);
               String inputFieldsLog = BuildAuditInputFieldsString(inputFields, &maskedFields);
               writeAuditLog(AUDIT_OBJECTS, true, nodeId, _T("Server command executed: %s%s"),
                     commandExecutor->getMaskedCommand(), inputFieldsLog.cstr());
               response.setField(VID_COMMAND_ID, taskId);
               response.setField(VID_RCC, RCC_SUCCESS);
			   }
			   else
			   {
	            m_serverCommands.remove(taskId);
               response.setField(VID_RCC, RCC_INTERNAL_ERROR);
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
			writeAuditLog(AUDIT_OBJECTS, false, nodeId, _T("Access denied on server command execution"));
		}
	}
	else
	{
		response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
	}

	sendMessage(response);
}

/**
 * Stop server command
 */
void ClientSession::stopServerCommand(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   shared_ptr<ProcessExecutor> cmd = m_serverCommands.get(static_cast<pid_t>(request.getFieldAsUInt64(VID_COMMAND_ID)));
   if (cmd != nullptr)
   {
      cmd->stop();
      response.setField(VID_RCC, RCC_SUCCESS);
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_REQUEST);
   }

   sendMessage(response);
}

/**
 * Wait for process executor completion
 */
static void WaitForExecutorCompletion(const shared_ptr<ProcessExecutor>& executor)
{
   executor->waitForCompletion(INFINITE);
   nxlog_debug_tag(DEBUG_TAG, 5, _T("Process executor %u completed"), executor->getId());
}

/**
 * Unregister server command (expected to be called from executor itself)
 */
void ClientSession::unregisterServerCommand(pid_t taskId)
{
   shared_ptr<ProcessExecutor> executor = m_serverCommands.get(taskId);
   if (executor != nullptr)
   {
      m_serverCommands.remove(taskId);
      ThreadPoolExecuteSerialized(g_clientThreadPool, _T("UnregisterCmd"), WaitForExecutorCompletion, executor);
   }
}

/**
 * Expand event processing macros
 */
void ClientSession::expandMacros(const NXCPMessage& request)
{
   NXCPMessage msg(CMD_REQUEST_COMPLETED, request.getId());

   StringMap inputFields(request, VID_INPUT_FIELD_BASE, VID_INPUT_FIELD_COUNT);

   int fieldCount = request.getFieldAsUInt32(VID_STRING_COUNT);
   uint32_t inFieldId = VID_EXPAND_STRING_BASE;
   uint32_t outFieldId = VID_EXPAND_STRING_BASE;
   for(int i = 0; i < fieldCount; i++, inFieldId += 2, outFieldId++)
   {
      TCHAR *textToExpand = request.getFieldAsString(inFieldId++);
      shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(inFieldId++));
      if (object == nullptr)
      {
         msg.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
         sendMessage(&msg);
         MemFree(textToExpand);
         return;
      }
      Alarm *alarm = FindAlarmById(request.getFieldAsUInt32(inFieldId++));
      if (!object->checkAccessRights(m_userId, OBJECT_ACCESS_READ) ||
          ((alarm != nullptr) && !object->checkAccessRights(m_userId, OBJECT_ACCESS_READ_ALARMS) && !alarm->checkCategoryAccess(this)))
      {
         msg.setField(VID_RCC, RCC_ACCESS_DENIED);
         sendMessage(&msg);
         MemFree(textToExpand);
         delete alarm;
         return;
      }

      String result = object->expandText(textToExpand, alarm, nullptr, shared_ptr<DCObjectInfo>(), m_loginName, nullptr, nullptr, &inputFields, nullptr);
      msg.setField(outFieldId, result);
      debugPrintf(7, _T("ClientSession::expandMacros(): template=\"%s\", result=\"%s\""), textToExpand, (const TCHAR *)result);
      MemFree(textToExpand);
      delete alarm;
   }

   msg.setField(VID_RCC, RCC_SUCCESS);
   sendMessage(&msg);
}
