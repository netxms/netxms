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
** File: session_definitions.cpp
**
**/

#include "nxcore.h"
#include <netxms_mt.h>
#include <nxcore_websvc.h>
#include <nxcore_netconf.h>
#include <asset_management.h>

uint32_t ReadMaintenanceJournal(SharedObjectArray<NetObj>& sources, NXCPMessage* response, uint32_t maxEntries);
uint32_t AddMaintenanceJournalRecord(const NXCPMessage& request, uint32_t userId);
uint32_t UpdateMaintenanceJournalRecord(const NXCPMessage& request, uint32_t userId);

/**
 * Get object queries
 */
void ClientSession::getObjectQueries(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   response.setField(VID_RCC, GetObjectQueries(&response));
   sendMessage(response);
}

/**
 * Create or modify object query
 */
void ClientSession::modifyObjectQuery(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   if (m_systemAccessRights & SYSTEM_ACCESS_MANAGE_OBJECT_QUERIES)
   {
      uint32_t queryId;
      uint32_t rcc = ModifyObjectQuery(request, &queryId);
      response.setField(VID_RCC, rcc);
      if (rcc == RCC_SUCCESS)
      {
         response.setField(VID_QUERY_ID, queryId);
         writeAuditLog(AUDIT_SYSCFG, true, 0, _T("Object query [%u] modified"), queryId);
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
      writeAuditLog(AUDIT_SYSCFG, false, 0, _T("Access denied on modify object query"));
   }
   sendMessage(response);
}

/**
 * Delete object query
 */
void ClientSession::deleteObjectQuery(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   if (m_systemAccessRights & SYSTEM_ACCESS_MANAGE_OBJECT_QUERIES)
   {
      uint32_t queryId = request.getFieldAsUInt32(VID_QUERY_ID);
      uint32_t rcc = DeleteObjectQuery(queryId);
      response.setField(VID_RCC, rcc);
      if (rcc == RCC_SUCCESS)
         writeAuditLog(AUDIT_SYSCFG, true, 0, _T("Object query [%u] deleted"), queryId);
   }
   else
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
      writeAuditLog(AUDIT_SYSCFG, false, 0, _T("Access denied on delete object query"));
   }
   sendMessage(response);
}

/**
 * Get graph
 */
void ClientSession::getGraph(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   uint32_t rcc = CheckGraphAccess(request.getFieldAsUInt32(VID_GRAPH_ID), m_userId, NXGRAPH_ACCESS_READ);
   if (rcc == RCC_SUCCESS)
   {
      FillGraphListMsg(&response, m_userId, false, request.getFieldAsUInt32(VID_GRAPH_ID));
   }
   response.setField(VID_RCC, rcc);
   sendMessage(response);
}

/**
 * Send list of available graphs to client
 */
void ClientSession::getGraphList(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   FillGraphListMsg(&response, m_userId, request.getFieldAsBoolean(VID_GRAPH_TEMPALTE), 0);
   sendMessage(response);
}

/**
 * Save graph
 */
void ClientSession::saveGraph(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   uint32_t graphId = request.getFieldAsUInt32(VID_GRAPH_ID);
   uint32_t rcc = SaveGraph(request, m_userId, &graphId);
   if (rcc == RCC_SUCCESS)
      writeAuditLog(AUDIT_SYSCFG, true, 0, _T("Predefined graph [%u] saved"), graphId);
   else if (rcc == RCC_ACCESS_DENIED)
      writeAuditLog(AUDIT_SYSCFG, false, 0, _T("Access denied on saving predefined graph [%u]"), graphId);
   sendMessage(response);
}

/**
 * Delete graph
 */
void ClientSession::deleteGraph(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   uint32_t graphId = request.getFieldAsUInt32(VID_GRAPH_ID);
   uint32_t rcc = DeleteGraph(graphId, m_userId);
   response.setField(VID_RCC, rcc);
   if (rcc == RCC_SUCCESS)
      writeAuditLog(AUDIT_SYSCFG, true, 0, _T("Predefined graph [%u] deleted"), graphId);
   else if (rcc == RCC_ACCESS_DENIED)
      writeAuditLog(AUDIT_SYSCFG, false, 0, _T("Access denied on predefined graph [%u] deletion"), graphId);
   sendMessage(response);
}

/**
 * Send notification
 */
void ClientSession::sendNotification(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

	if ((m_systemAccessRights & SYSTEM_ACCESS_SEND_NOTIFICATION))
	{
	   TCHAR channelName[MAX_OBJECT_NAME];
	   request.getFieldAsString(VID_CHANNEL_NAME, channelName, MAX_OBJECT_NAME);
	   if (IsNotificationChannelExists(channelName))
	   {
	      TCHAR *phone = request.getFieldAsString(VID_RCPT_ADDR);
	      TCHAR *subject = request.getFieldAsString(VID_EMAIL_SUBJECT);
	      TCHAR *message = request.getFieldAsString(VID_MESSAGE);
	      SendNotification(channelName, phone, subject, message, 0, 0, uuid::NULL_UUID);
	      response.setField(VID_RCC, RCC_SUCCESS);
	      MemFree(phone);
	      MemFree(subject);
	      MemFree(message);
	   }
	   else
	   {
         response.setField(VID_RCC, RCC_NO_CHANNEL_NAME);
	   }
	}
	else
	{
		response.setField(VID_RCC, RCC_ACCESS_DENIED);
	}

	sendMessage(response);
}

/**
 * List configured mapping tables
 */
void ClientSession::listMappingTables(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
	if (m_systemAccessRights & SYSTEM_ACCESS_MANAGE_MAPPING_TBLS)
	{
		response.setField(VID_RCC, ListMappingTables(&response));
	}
	else
	{
		response.setField(VID_RCC, RCC_ACCESS_DENIED);
		writeAuditLog(AUDIT_SYSCFG, false, 0, _T("Access denied on reading mapping table list"));
	}
   sendMessage(response);
}

/**
 * Get content of specific mapping table
 */
void ClientSession::getMappingTable(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
	response.setField(VID_RCC, GetMappingTable(request.getFieldAsUInt32(VID_MAPPING_TABLE_ID), &response));
   sendMessage(response);
}

/**
 * Create or update mapping table
 */
void ClientSession::updateMappingTable(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
	if (m_systemAccessRights & SYSTEM_ACCESS_MANAGE_MAPPING_TBLS)
	{
		uint32_t id;
		response.setField(VID_RCC, UpdateMappingTable(request, &id, this));
		response.setField(VID_MAPPING_TABLE_ID, id);
	}
	else
	{
		response.setField(VID_RCC, RCC_ACCESS_DENIED);
      writeAuditLog(AUDIT_SYSCFG, false, 0, _T("Access denied on updating mapping table [%d]"), request.getFieldAsInt32(VID_MAPPING_TABLE_ID));
	}
   sendMessage(response);
}

/**
 * Delete mapping table
 */
void ClientSession::deleteMappingTable(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   uint32_t tableId = request.getFieldAsUInt32(VID_MAPPING_TABLE_ID);
	if (m_systemAccessRights & SYSTEM_ACCESS_MANAGE_MAPPING_TBLS)
	{
		response.setField(VID_RCC, DeleteMappingTable(tableId, this));
	}
	else
	{
		response.setField(VID_RCC, RCC_ACCESS_DENIED);
      writeAuditLog(AUDIT_SYSCFG, false, 0, _T("Access denied on deleting mapping table [%d]"), tableId);
	}
   sendMessage(response);
}

/**
 * Get notification channel
 */
void ClientSession::getNotificationChannels(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   if (m_systemAccessRights & SYSTEM_ACCESS_SERVER_CONFIG)
   {
      GetNotificationChannels(&response);
      response.setField(VID_RCC, RCC_SUCCESS);
   }
   else
   {
      writeAuditLog(AUDIT_SYSCFG, false, 0, _T("Access denied on reading notification channel list"));
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }
   sendMessage(response);
}

/**
 * Add notification channel
 */
void ClientSession::addNotificationChannel(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   if (m_systemAccessRights & SYSTEM_ACCESS_SERVER_CONFIG)
   {
      TCHAR name[MAX_OBJECT_NAME];
      request.getFieldAsString(VID_NAME, name, MAX_OBJECT_NAME);
      if (name[0] != 0)
      {
         TCHAR driverName[MAX_OBJECT_NAME];
         request.getFieldAsString(VID_DRIVER_NAME, driverName, MAX_OBJECT_NAME);
         if (driverName[0] != 0)
         {
            if (!IsNotificationChannelExists(name))
            {
               TCHAR description[MAX_NC_DESCRIPTION];
               request.getFieldAsString(VID_DESCRIPTION, description, MAX_NC_DESCRIPTION);
               char *configuration = request.getFieldAsMBString(VID_XML_CONFIG, nullptr, 0);
               CreateNotificationChannel(name, description, driverName, configuration);
               response.setField(VID_RCC, RCC_SUCCESS);
               NotifyClientSessions(NX_NOTIFY_NC_CHANNEL_CHANGED, 0);
               writeAuditLog(AUDIT_SYSCFG, true, 0, _T("Created new notification channel %s"), name);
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
      writeAuditLog(AUDIT_SYSCFG, false, 0, _T("Access denied on new notification channel creation"));
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }
   sendMessage(&response);
}

/**
 * Update notificaiton channel
 */
void ClientSession::updateNotificationChannel(const NXCPMessage& request)
{
   NXCPMessage msg;
   msg.setCode(CMD_REQUEST_COMPLETED);
   msg.setId(request.getId());
   if (m_systemAccessRights & SYSTEM_ACCESS_SERVER_CONFIG)
   {
      TCHAR name[MAX_OBJECT_NAME];
      request.getFieldAsString(VID_NAME, name, MAX_OBJECT_NAME);
      if (name[0] != 0)
      {
         TCHAR driverName[MAX_OBJECT_NAME];
         request.getFieldAsString(VID_DRIVER_NAME, driverName, MAX_OBJECT_NAME);
         if (driverName[0] != 0)
         {
            if (IsNotificationChannelExists(name))
            {
               if (!IsNotificationChannelProvidedByChatBot(name))
               {
                  TCHAR description[MAX_NC_DESCRIPTION];
                  request.getFieldAsString(VID_DESCRIPTION, description, MAX_NC_DESCRIPTION);
                  char *configuration = request.getFieldAsMBString(VID_XML_CONFIG, nullptr, 0);
                  UpdateNotificationChannel(name, description, driverName, configuration);
                  msg.setField(VID_RCC, RCC_SUCCESS);
                  NotifyClientSessions(NX_NOTIFY_NC_CHANNEL_CHANGED, 0);
                  MemFree(configuration);
                  writeAuditLog(AUDIT_SYSCFG, true, 0, _T("Updated configuration of notification channel %s"), name);
               }
               else
               {
                  msg.setField(VID_RCC, RCC_CHANNEL_PROVIDED_BY_CHAT_BOT);
               }
            }
            else
            {
               msg.setField(VID_RCC, RCC_NO_CHANNEL_NAME);
            }
         }
         else
         {
            msg.setField(VID_RCC, RCC_INVALID_DRIVER_NAME);
         }
      }
      else
      {
         msg.setField(VID_RCC, RCC_INVALID_CHANNEL_NAME);
      }
   }
   else
   {
      writeAuditLog(AUDIT_SYSCFG, false, 0, _T("Access denied on notification channel update"));
      msg.setField(VID_RCC, RCC_ACCESS_DENIED);
   }
   sendMessage(&msg);

}

/**
 * Remove notification channel
 */
void ClientSession::removeNotificationChannel(const NXCPMessage& request)
{
   NXCPMessage msg;
   msg.setCode(CMD_REQUEST_COMPLETED);
   msg.setId(request.getId());
   if (m_systemAccessRights & SYSTEM_ACCESS_SERVER_CONFIG)
   {
      TCHAR name[MAX_OBJECT_NAME];
      request.getFieldAsString(VID_NAME, name, MAX_OBJECT_NAME);
      if (IsNotificationChannelProvidedByChatBot(name))
      {
         msg.setField(VID_RCC, RCC_CHANNEL_PROVIDED_BY_CHAT_BOT);
      }
      else if (!CheckChannelIsUsedInAction(name))
      {
         if (DeleteNotificationChannel(name))
         {
            NotifyClientSessions(NX_NOTIFY_NC_CHANNEL_CHANGED, 0);
            msg.setField(VID_RCC, RCC_SUCCESS);
            writeAuditLog(AUDIT_SYSCFG, true, 0, _T("Notification channel %s deleted"), name);
         }
         else
         {
            msg.setField(VID_RCC, RCC_NO_CHANNEL_NAME);
         }
      }
      else
      {
         msg.setField(VID_RCC, RCC_CHANNEL_IN_USE);
      }
   }
   else
   {
      writeAuditLog(AUDIT_SYSCFG, false, 0, _T("Access denied on notification channel deletion"));
      msg.setField(VID_RCC, RCC_ACCESS_DENIED);
   }
   sendMessage(&msg);
}

/**
 * Rename notification channel
 */
void ClientSession::renameNotificationChannel(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   if (m_systemAccessRights & SYSTEM_ACCESS_SERVER_CONFIG)
   {
      TCHAR *name = request.getFieldAsString(VID_NAME);
      if (name[0] != 0)
      {
         if (IsNotificationChannelExists(name))
         {
            if (!IsNotificationChannelProvidedByChatBot(name))
            {
               TCHAR *newName = request.getFieldAsString(VID_NEW_NAME);
               if (!IsNotificationChannelExists(newName))
               {
                  writeAuditLog(AUDIT_SYSCFG, true, 0, _T("Notification channel %s renamed to %s"), name, newName);
                  RenameNotificationChannel(name, newName); //will release names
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
               response.setField(VID_RCC, RCC_CHANNEL_PROVIDED_BY_CHAT_BOT);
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
      writeAuditLog(AUDIT_SYSCFG, false, 0, _T("Access denied on notification channel rename"));
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }
   sendMessage(response);
}

/**
 * Clear notification channel queue
 */
void ClientSession::clearNotificationChannelQueue(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   if (m_systemAccessRights & SYSTEM_ACCESS_SERVER_CONFIG)
   {
      TCHAR name[MAX_OBJECT_NAME];
      request.getFieldAsString(VID_NAME, name, MAX_OBJECT_NAME);
      if (IsNotificationChannelExists(name))
      {
         response.setField(VID_RCC, ClearNotificationChannelQueue(name) ? RCC_SUCCESS : RCC_INVALID_CHANNEL_NAME);
         writeAuditLog(AUDIT_SYSCFG, true, 0, _T("Cleared notification channel \"%s\" queue"), name);
      }
      else
      {
         response.setField(VID_RCC, RCC_NO_CHANNEL_NAME);
      }
   }
   else
   {
      writeAuditLog(AUDIT_SYSCFG, false, 0, _T("Access denied on clearing notification channel queue"));
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }
   sendMessage(response);
}

/**
 * Get list of available notification drivers
 */
void ClientSession::getNotificationDrivers(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   if (m_systemAccessRights & SYSTEM_ACCESS_SERVER_CONFIG)
   {
      GetNotificationDrivers(&response);
      response.setField(VID_RCC, RCC_SUCCESS);
   }
   else
   {
      writeAuditLog(AUDIT_SYSCFG, false, 0, _T("Access denied on reading notification driver list"));
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }
   sendMessage(response);
}

/**
 * Read chat bot user mappings from request message
 */
static void ReadChatBotUserMappings(const NXCPMessage& request, StructArray<ChatBotUserMapping> *mappings)
{
   int count = request.getFieldAsInt32(VID_NUM_RECORDS);
   uint32_t fieldId = VID_ELEMENT_LIST_BASE;
   for(int i = 0; i < count; i++)
   {
      ChatBotUserMapping *m = mappings->addPlaceholder();
      memset(m, 0, sizeof(ChatBotUserMapping));
      request.getFieldAsUtf8String(fieldId++, m->peerId, sizeof(m->peerId));
      m->userId = request.getFieldAsUInt32(fieldId++);
   }
}

/**
 * Get list of configured chat bots
 */
void ClientSession::getChatBots(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   if (m_systemAccessRights & SYSTEM_ACCESS_SERVER_CONFIG)
   {
      GetChatBots(&response);
      response.setField(VID_RCC, RCC_SUCCESS);
   }
   else
   {
      writeAuditLog(AUDIT_SYSCFG, false, 0, L"Access denied on reading chat bot list");
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }
   sendMessage(response);
}

/**
 * Create chat bot
 */
void ClientSession::createChatBot(const NXCPMessage& request)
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
            wchar_t description[MAX_NC_DESCRIPTION];
            request.getFieldAsString(VID_DESCRIPTION, description, MAX_NC_DESCRIPTION);
            char *configuration = request.getFieldAsUtf8String(VID_XML_CONFIG);
            uint32_t idleTimeout = request.getFieldAsUInt32(VID_TIMEOUT);
            char providerSlot[32];
            providerSlot[0] = 0;
            request.getFieldAsUtf8String(VID_AI_MODEL_SLOT, providerSlot, sizeof(providerSlot));
            StructArray<ChatBotUserMapping> mappings;
            ReadChatBotUserMappings(request, &mappings);
            uint32_t rcc = CreateChatBot(name, description, driverName, configuration, idleTimeout, providerSlot, mappings);
            response.setField(VID_RCC, rcc);
            if (rcc == RCC_SUCCESS)
               writeAuditLog(AUDIT_SYSCFG, true, 0, L"Created new chat bot %s", name);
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
      writeAuditLog(AUDIT_SYSCFG, false, 0, L"Access denied on new chat bot creation");
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }
   sendMessage(response);
}

/**
 * Update chat bot
 */
void ClientSession::updateChatBot(const NXCPMessage& request)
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
            wchar_t description[MAX_NC_DESCRIPTION];
            request.getFieldAsString(VID_DESCRIPTION, description, MAX_NC_DESCRIPTION);
            char *configuration = request.getFieldAsUtf8String(VID_XML_CONFIG);
            uint32_t idleTimeout = request.getFieldAsUInt32(VID_TIMEOUT);
            char providerSlot[32];
            providerSlot[0] = 0;
            request.getFieldAsUtf8String(VID_AI_MODEL_SLOT, providerSlot, sizeof(providerSlot));
            StructArray<ChatBotUserMapping> mappings;
            ReadChatBotUserMappings(request, &mappings);
            uint32_t rcc = UpdateChatBot(name, description, driverName, configuration, idleTimeout, providerSlot, mappings);
            response.setField(VID_RCC, rcc);
            if (rcc == RCC_SUCCESS)
               writeAuditLog(AUDIT_SYSCFG, true, 0, L"Updated configuration of chat bot %s", name);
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
      writeAuditLog(AUDIT_SYSCFG, false, 0, L"Access denied on chat bot update");
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }
   sendMessage(response);
}

/**
 * Delete chat bot
 */
void ClientSession::deleteChatBot(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   if (m_systemAccessRights & SYSTEM_ACCESS_SERVER_CONFIG)
   {
      wchar_t name[MAX_OBJECT_NAME];
      request.getFieldAsString(VID_NAME, name, MAX_OBJECT_NAME);
      uint32_t rcc = DeleteChatBot(name);
      response.setField(VID_RCC, rcc);
      if (rcc == RCC_SUCCESS)
         writeAuditLog(AUDIT_SYSCFG, true, 0, L"Chat bot %s deleted", name);
   }
   else
   {
      writeAuditLog(AUDIT_SYSCFG, false, 0, L"Access denied on chat bot deletion");
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }
   sendMessage(response);
}

/**
 * Rename chat bot
 */
void ClientSession::renameChatBot(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   if (m_systemAccessRights & SYSTEM_ACCESS_SERVER_CONFIG)
   {
      wchar_t name[MAX_OBJECT_NAME], newName[MAX_OBJECT_NAME];
      request.getFieldAsString(VID_NAME, name, MAX_OBJECT_NAME);
      request.getFieldAsString(VID_NEW_NAME, newName, MAX_OBJECT_NAME);
      if ((name[0] != 0) && (newName[0] != 0))
      {
         uint32_t rcc = RenameChatBot(name, newName);
         response.setField(VID_RCC, rcc);
         if (rcc == RCC_SUCCESS)
            writeAuditLog(AUDIT_SYSCFG, true, 0, L"Chat bot %s renamed to %s", name, newName);
      }
      else
      {
         response.setField(VID_RCC, RCC_INVALID_CHANNEL_NAME);
      }
   }
   else
   {
      writeAuditLog(AUDIT_SYSCFG, false, 0, L"Access denied on chat bot rename");
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }
   sendMessage(response);
}

/**
 * Get list of available chat bot drivers
 */
void ClientSession::getChatBotDrivers(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   if (m_systemAccessRights & SYSTEM_ACCESS_SERVER_CONFIG)
   {
      GetChatBotDrivers(&response);
      response.setField(VID_RCC, RCC_SUCCESS);
   }
   else
   {
      writeAuditLog(AUDIT_SYSCFG, false, 0, L"Access denied on reading chat bot driver list");
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }
   sendMessage(response);
}

/**
 * Get configured web service definitions
 */
void ClientSession::getWebServices(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   if (m_systemAccessRights & SYSTEM_ACCESS_WEB_SERVICE_DEFINITIONS)
   {
      SharedObjectArray<WebServiceDefinition> *definitions = GetWebServiceDefinitions();

      response.setField(VID_RCC, RCC_SUCCESS);
      response.setField(VID_NUM_ELEMENTS, definitions->size());
      sendMessage(&response);

      response.setCode(CMD_WEB_SERVICE_DEFINITION);
      for(int i = 0; i < definitions->size(); i++)
      {
         response.deleteAllFields();
         definitions->get(i)->fillMessage(&response);
         sendMessage(&response);
      }

      delete definitions;
   }
   else
   {
      WriteAuditLog(AUDIT_SYSCFG, false, m_userId, m_workstation, m_id, 0, _T("Access denied on reading configured web service definitions"));
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
      sendMessage(&response);
   }
}

/**
 * Modify web service definition
 */
void ClientSession::modifyWebService(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   if (m_systemAccessRights & SYSTEM_ACCESS_WEB_SERVICE_DEFINITIONS)
   {
      SharedString name = request.getFieldAsSharedString(VID_NAME);
      uint32_t rcc;
      auto existing = FindWebServiceDefinition(name);
      if (existing != nullptr && request.getFieldAsUInt32(VID_WEBSVC_ID) != existing->getId()) //Prevent new web service definition creation with the same name
      {
         rcc = RCC_NAME_ALEARDY_EXISTS;
      }
      else
      {
         auto definition = make_shared<WebServiceDefinition>(request);
         rcc = ModifyWebServiceDefinition(definition);
         if (rcc == RCC_SUCCESS)
         {
            response.setField(VID_WEBSVC_ID, definition->getId());
            WriteAuditLog(AUDIT_SYSCFG, true, m_userId, m_workstation, m_id, 0, _T("Web service definition \"%s\" [%u] modified"),
                     definition->getName(), definition->getId());
         }
      }
      response.setField(VID_RCC, rcc);
   }
   else
   {
      WriteAuditLog(AUDIT_SYSCFG, false, m_userId, m_workstation, m_id, 0, _T("Access denied on changing web service definition"));
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }

   sendMessage(&response);
}

/**
 * Delete web service definition
 */
void ClientSession::deleteWebService(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   if (m_systemAccessRights & SYSTEM_ACCESS_WEB_SERVICE_DEFINITIONS)
   {
      uint32_t id = request.getFieldAsUInt32(VID_WEBSVC_ID);
      uint32_t rcc = DeleteWebServiceDefinition(id);
      response.setField(VID_RCC, rcc);
      if (rcc == RCC_SUCCESS)
         WriteAuditLog(AUDIT_SYSCFG, true, m_userId, m_workstation, m_id, 0, _T("Web service definition [%u] deleted"), id);
   }
   else
   {
      WriteAuditLog(AUDIT_SYSCFG, false, m_userId, m_workstation, m_id, 0, _T("Access denied on deleting web service definition"));
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }

   sendMessage(response);
}

/**
 * Get NETCONF query definitions
 */
void ClientSession::getNetconfQueries(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   if (m_systemAccessRights & SYSTEM_ACCESS_WEB_SERVICE_DEFINITIONS)
   {
      SharedObjectArray<NetconfQueryDefinition> *definitions = GetNetconfQueryDefinitions();

      response.setField(VID_RCC, RCC_SUCCESS);
      response.setField(VID_NUM_ELEMENTS, definitions->size());
      sendMessage(&response);

      response.setCode(CMD_NETCONF_QUERY_DEFINITION);
      for(int i = 0; i < definitions->size(); i++)
      {
         response.deleteAllFields();
         definitions->get(i)->fillMessage(&response);
         sendMessage(&response);
      }

      delete definitions;
   }
   else
   {
      WriteAuditLog(AUDIT_SYSCFG, false, m_userId, m_workstation, m_id, 0, L"Access denied on reading configured NETCONF query definitions");
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
      sendMessage(&response);
   }
}

/**
 * Modify NETCONF query definition
 */
void ClientSession::modifyNetconfQuery(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   if (m_systemAccessRights & SYSTEM_ACCESS_WEB_SERVICE_DEFINITIONS)
   {
      SharedString name = request.getFieldAsSharedString(VID_NAME);
      uint32_t rcc;
      auto existing = FindNetconfQueryDefinition(name);
      if ((existing != nullptr) && (request.getFieldAsUInt32(VID_QUERY_ID) != existing->getId()))   // Prevent creation of query definition with duplicate name
      {
         rcc = RCC_NAME_ALEARDY_EXISTS;
      }
      else
      {
         auto definition = make_shared<NetconfQueryDefinition>(request);
         rcc = ModifyNetconfQueryDefinition(definition);
         if (rcc == RCC_SUCCESS)
         {
            response.setField(VID_QUERY_ID, definition->getId());
            WriteAuditLog(AUDIT_SYSCFG, true, m_userId, m_workstation, m_id, 0, L"NETCONF query definition \"%s\" [%u] modified",
                     definition->getName(), definition->getId());
         }
      }
      response.setField(VID_RCC, rcc);
   }
   else
   {
      WriteAuditLog(AUDIT_SYSCFG, false, m_userId, m_workstation, m_id, 0, L"Access denied on changing NETCONF query definition");
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }

   sendMessage(&response);
}

/**
 * Delete NETCONF query definition
 */
void ClientSession::deleteNetconfQuery(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   if (m_systemAccessRights & SYSTEM_ACCESS_WEB_SERVICE_DEFINITIONS)
   {
      uint32_t id = request.getFieldAsUInt32(VID_QUERY_ID);
      uint32_t rcc = DeleteNetconfQueryDefinition(id);
      response.setField(VID_RCC, rcc);
      if (rcc == RCC_SUCCESS)
         WriteAuditLog(AUDIT_SYSCFG, true, m_userId, m_workstation, m_id, 0, L"NETCONF query definition [%u] deleted", id);
   }
   else
   {
      WriteAuditLog(AUDIT_SYSCFG, false, m_userId, m_workstation, m_id, 0, L"Access denied on deleting NETCONF query definition");
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }

   sendMessage(response);
}

/**
 * Get configured object categories
 */
void ClientSession::getObjectCategories(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   ObjectCategoriesToMessage(&response);
   response.setField(VID_RCC, RCC_SUCCESS);
   sendMessage(&response);
}

/**
 * Modify object category
 */
void ClientSession::modifyObjectCategory(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   if (m_systemAccessRights & SYSTEM_ACCESS_OBJECT_CATEGORIES)
   {
      uint32_t categoryId;
      uint32_t rcc = ModifyObjectCategory(request, &categoryId);
      if (rcc == RCC_SUCCESS)
      {
         response.setField(VID_CATEGORY_ID, categoryId);
         shared_ptr<ObjectCategory> category = GetObjectCategory(categoryId);
         writeAuditLog(AUDIT_SYSCFG, true, 0, L"Object category \"%s\" [%u] modified",
                  (category != nullptr) ? category->getName() : L"<unknown>", categoryId);
      }
      response.setField(VID_RCC, rcc);
   }
   else
   {
      writeAuditLog(AUDIT_SYSCFG, false, 0, L"Access denied on changing object category");
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }

   sendMessage(&response);
}

/**
 * Delete object category
 */
void ClientSession::deleteObjectCategory(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   if (m_systemAccessRights & SYSTEM_ACCESS_OBJECT_CATEGORIES)
   {
      uint32_t id = request.getFieldAsUInt32(VID_CATEGORY_ID);
      uint32_t rcc = DeleteObjectCategory(id, request.getFieldAsBoolean(VID_FORCE_DELETE));
      response.setField(VID_RCC, rcc);
      if (rcc == RCC_SUCCESS)
         writeAuditLog(AUDIT_SYSCFG, true, 0, L"Object category [%u] deleted", id);
   }
   else
   {
      writeAuditLog(AUDIT_SYSCFG, false, 0, L"Access denied on deleting object category");
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }

   sendMessage(&response);
}

/**
 * Get configured geo areas
 */
void ClientSession::getGeoAreas(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   GeoAreasToMessage(&response);
   response.setField(VID_RCC, RCC_SUCCESS);
   sendMessage(&response);
}

/**
 * Modify geo area
 */
void ClientSession::modifyGeoArea(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   if (m_systemAccessRights & SYSTEM_ACCESS_MANAGE_GEO_AREAS)
   {
      uint32_t areaId;
      uint32_t rcc = ModifyGeoArea(request, &areaId);
      if (rcc == RCC_SUCCESS)
      {
         response.setField(VID_AREA_ID, areaId);
         shared_ptr<GeoArea> area = GetGeoArea(areaId);
         writeAuditLog(AUDIT_SYSCFG, true, 0, L"Geo area \"%s\" [%u] modified",
                  (area != nullptr) ? area->getName() : L"<unknown>", areaId);
      }
      response.setField(VID_RCC, rcc);
   }
   else
   {
      writeAuditLog(AUDIT_SYSCFG, false, 0, L"Access denied on changing geo area");
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }

   sendMessage(&response);
}

/**
 * Delete geo area
 */
void ClientSession::deleteGeoArea(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   if (m_systemAccessRights & SYSTEM_ACCESS_MANAGE_GEO_AREAS)
   {
      uint32_t id = request.getFieldAsUInt32(VID_AREA_ID);
      uint32_t rcc = DeleteGeoArea(id, request.getFieldAsBoolean(VID_FORCE_DELETE));
      response.setField(VID_RCC, rcc);
      if (rcc == RCC_SUCCESS)
         writeAuditLog(AUDIT_SYSCFG, true, 0, L"Geo area [%u] deleted", id);
   }
   else
   {
      writeAuditLog(AUDIT_SYSCFG, false, 0, L"Access denied on deleting geo area");
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }

   sendMessage(&response);
}

/**
 * Get all maintenance journal entries for the given object
 *
 * Called by:
 * CMD_READ_MAINTENANCE_JOURNAL
 *
 * Expected input parameters:
 * VID_OBJECT_ID               Journal owner (source) ID
 * VID_MAX_RECORDS             Maximum numer of entries to get
 *
 * Return values:
 * VID_NUM_ELEMENTS            Number of maintenance entries
 * VID_RCC                     Request completion code
 * VID_ELEMENT_LIST_BASE - 1   Flag for the case that not all available entries are sent back bun only last 1000
 * VID_ELEMENT_LIST_BASE       Base for maintenance entry list. Also first maintenance entry ID
 * VID_ELEMENT_LIST_BASE + 1   Journal ID = journal owner (source) ID
 * VID_ELEMENT_LIST_BASE + 2   author
 * VID_ELEMENT_LIST_BASE + 3   lastEditedBy
 * VID_ELEMENT_LIST_BASE + 4   description
 * VID_ELEMENT_LIST_BASE + 5   creationTime
 * VID_ELEMENT_LIST_BASE + 6   modificationTime
 *
 * Second maintenance entry starts from VID_ELEMENT_LIST_BASE + 10
 */
void ClientSession::readMaintenanceJournal(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID));
   if (object != nullptr)
   {
      if (object->checkAccessRights(m_userId, OBJECT_ACCESS_READ))
      {
         unique_ptr<SharedObjectArray<NetObj>> sources = object->getAllChildren(false);
         SharedPtrIterator<NetObj> it = sources->begin();
         while (it.hasNext())
         {
            if (!it.next()->checkAccessRights(m_userId, OBJECT_ACCESS_READ))
               it.remove();
         }
         sources->add(object);

         uint32_t rcc = ReadMaintenanceJournal(*sources, &response, request.getFieldAsUInt32(VID_MAX_RECORDS));
         if (rcc == RCC_SUCCESS)
         {
            writeAuditLog(AUDIT_OBJECTS, true, object->getId(), L"Maintenance journal read successfully");
            debugPrintf(6, L"Maintenance journal for object %s [%u] read successfully", object->getName(), object->getId());
         }
         response.setField(VID_RCC, rcc);
      }
      else
      {
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
         writeAuditLog(AUDIT_OBJECTS, false, object->getId(), L"Maintenance journal read failed: access denied");
         debugPrintf(6, L"Maintenance journal read for object %s [%u] failed: access denied", object->getName(), object->getId());
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
      debugPrintf(6, L"Maintenance journal read for object [%u] failed: invalid object ID", request.getFieldAsUInt32(VID_OBJECT_ID));
   }

   sendMessage(response);
}

/**
 * Create new entry in the maintenance journal
 *
 * Called by:
 * CMD_WRITE_MAINTENANCE_JOURNAL
 *
 * Expected input parameters:
 * VID_OBJECT_ID     Journal owner (source) ID
 * VID_DESCRIPTION   Maintenance entry description
 *
 * Return values:
 * VID_RCC                          Request completion code
 *
 * NX_NOTIFY_MAINTENANCE_JOURNAL_CHANGED notification with source object ID is generated
 */
void ClientSession::writeMaintenanceJournal(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID));
   if (object != nullptr)
   {
      if (object->checkAccessRights(m_userId, OBJECT_ACCESS_WRITE_MJOURNAL))
      {
         uint32_t rcc = AddMaintenanceJournalRecord(request, m_userId);
         if (rcc == RCC_SUCCESS)
         {
            writeAuditLog(AUDIT_OBJECTS, true, object->getId(), L"New maintenance journal entry created successfully");
            debugPrintf(6, L"New maintenance journal entry for object %d created successfully for object %d", object->getId());
         }
         response.setField(VID_RCC, rcc);
      }
      else
      {
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
         writeAuditLog(AUDIT_OBJECTS, false, object->getId(), L"New maintenance journal entry create failed: access denied");
         debugPrintf(6, L"New maintenance journal entry create for object %d failed: access denied", object->getId());
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
      debugPrintf(6, L"New maintenance journal entry create for object %d failed: invalid object ID", request.getFieldAsUInt32(VID_OBJECT_ID));
   }

   sendMessage(response);
}

/**
 * Update given maintenance journal entry
 *
 * Called by:
 * CMD_UPDATE_MAINTENANCE_JOURNAL
 *
 * Expected input parameters:
 * VID_OBJECT_ID     Journal owner (source) ID
 * VID_RECORD_ID      Maintenance entry ID
 * VID_DESCRIPTION   Maintenance entry description
 *
 * Return values:
 * VID_RCC                          Request completion code
 *
 * NX_NOTIFY_MAINTENANCE_JOURNAL_CHANGED notification with source object ID is generated
 */
void ClientSession::updateMaintenanceJournal(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   uint32_t entryId = request.getFieldAsUInt32(VID_RECORD_ID);
   shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID));
   if (object != nullptr)
   {
      if (object->checkAccessRights(m_userId, OBJECT_ACCESS_WRITE_MJOURNAL))
      {
         uint32_t rcc = UpdateMaintenanceJournalRecord(request, m_userId);
         if (rcc == RCC_SUCCESS)
         {
            writeAuditLog(AUDIT_OBJECTS, true, object->getId(), L"Maintenance journal entry %d edited successfully", entryId);
            debugPrintf(6, L"Maintenance journal entry %d edited succsessfully for object %d", entryId, object->getId());
         }
         response.setField(VID_RCC, rcc);
      }
      else
      {
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
         writeAuditLog(AUDIT_OBJECTS, false, object->getId(), L"Access denied on update of maintenance journal entry %u", entryId);
         debugPrintf(6, L"Maintenance journal entry %u for object %s [%u] failed: access denied", entryId, object->getName(), object->getId());
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
      debugPrintf(6, L"Maintenance journal entry %u edit failed: invalid object ID %u", entryId, request.getFieldAsUInt32(VID_OBJECT_ID));
   }

   sendMessage(response);
}

/**
 * Get asset management schema
 *
 * Called by:
 * CMD_GET_ASSET_MANAGEMENT_SCHEMA
 *
 * Return values:
 * VID_RCC                             Request completion code
 * VID_NUM_ASSET_ATTRIBUTES            Number of attributes
 * VID_AM_ATTRIBUTES_BASE              Base for assert management entries entry list. Also first assert management entries name
 * VID_AM_ATTRIBUTES_BASE + 1          Display name
 * VID_AM_ATTRIBUTES_BASE + 2          Data type
 * VID_AM_ATTRIBUTES_BASE + 3          If it is mandatory
 * VID_AM_ATTRIBUTES_BASE + 4          If it should be uinque
 * VID_AM_ATTRIBUTES_BASE + 5          Auto fill script
 * VID_AM_ATTRIBUTES_BASE + 6          Minimal range
 * VID_AM_ATTRIBUTES_BASE + 7          Maximal range
 * VID_AM_ATTRIBUTES_BASE + 8          System tag
 * VID_AM_ATTRIBUTES_BASE + 9          Enum mapping count
 * VID_AM_ATTRIBUTES_BASE + 10 + n*2   n enum key
 * VID_AM_ATTRIBUTES_BASE + 11 + n*2   n enum value
 *
 * Second attribute starts at VID_AM_ATTRIBUTES_BASE + 256
 */
void ClientSession::getAssetManagementSchema(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   AssetManagementSchemaToMessage(&response);
   response.setField(VID_RCC, RCC_SUCCESS);
   sendMessage(response);
}

/**
 * Create new assert attribute
 *
 * Called by:
 * CMD_CREATE_ASSET_ATTRIBUTE
 *
 * Expected input parameters:
 * VID_NAME             attribute name
 * VID_DISPLAY_NAME     display name
 * VID_DATA_TYPE        data type AMDataType
 * VID_IS_MANDATORY     if this attribute is mandatory for filling
 * VID_IS_UNIQUE        if this attribute should be unique
 * VID_SCRIPT           auto fill script
 * VID_RANGE_MIN        min range
 * VID_RANGE_MAX        max range
 * VID_SYSTEM_TYPE      system type AMSystemType
 * VID_ENUM_COUNT       number of items in enum list
 * VID_AM_ENUM_MAP_BASE enum list base (key, value) one by one
 *
 * Return values:
 * VID_RCC                          Request completion code
 */
void ClientSession::createAssetAttribute(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   if (checkSystemAccessRights(SYSTEM_ACCESS_MANAGE_AM_SCHEMA))
   {
      response.setField(VID_RCC, CreateAssetAttribute(request, *this));
   }
   else
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
      writeAuditLog(AUDIT_SYSCFG, false, 0, L"Access denied on creating asset attribute");
   }
   sendMessage(response);
}

/**
 * Update existing asset attribute
 *
 * Called by:
 * CMD_UPDATE_ASSET_ATTRIBUTE
 *
 * Expected input parameters:
 * VID_NAME             assert management attribute name
 * VID_DISPLAY_NAME     display name
 * VID_DATA_TYPE        data type AMDataType
 * VID_IS_MANDATORY     if this attribute is mandatory for filling
 * VID_IS_UNIQUE        if this attribute should be unique
 * VID_SCRIPT           auto fill script
 * VID_RANGE_MIN        min range
 * VID_RANGE_MAX        max range
 * VID_SYSTEM_TYPE      system type AMSystemType
 * VID_ENUM_COUNT       number of items in enum list
 * VID_AM_ENUM_MAP_BASE enum list base (key, value) one by one
 *
 * Return values:
 * VID_RCC                          Request completion code
 */
void ClientSession::updateAssetAttribute(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   if (checkSystemAccessRights(SYSTEM_ACCESS_MANAGE_AM_SCHEMA))
   {
      response.setField(VID_RCC, UpdateAssetAttribute(request, *this));
   }
   else
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
      writeAuditLog(AUDIT_SYSCFG, false, 0, L"Access denied on updating asset attribute");
   }
   sendMessage(response);
}

/**
 * Delete asset attribute
 *
 * Called by:
 * CMD_DELETE_ASSET_ATTRIBUTE
 *
 * Expected input parameters:
 * VID_NAME     attribute name
 *
 * Return values:
 * VID_RCC                          Request completion code
 */
void ClientSession::deleteAssetAttribute(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   if (checkSystemAccessRights(SYSTEM_ACCESS_MANAGE_AM_SCHEMA))
   {
      response.setField(VID_RCC, DeleteAssetAttribute(request, *this));
   }
   else
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
      writeAuditLog(AUDIT_SYSCFG, false, 0, L"Access denied on deleting asset attribute");
   }
   sendMessage(response);
}

/**
 * Set asset property
 *
 * Called by:
 * CMD_SET_ASSET_PROPERTY
 *
 * Expected input parameters:
 * VID_OBJECT_ID     object id
 * VID_NAME          attribute name
 * VID_VALUE         value
 *
 * Return values:
 * VID_RCC                          Request completion code
 * VID_ERROR_TEXT                   Error text if result is not success
 */
void ClientSession::setAssetProperty(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID));
   if (object != nullptr)
   {
      SharedString name = request.getFieldAsSharedString(VID_NAME);
      if (object->checkAccessRights(m_userId, OBJECT_ACCESS_MODIFY))
      {
         if (object->getObjectClass() == OBJECT_ASSET)
         {
            json_t *oldObjectValues = object->toJson(OBJECT_JSON_SERVER_SIDE_ATTRIBUTES);
            SharedString value = request.getFieldAsSharedString(VID_VALUE);
            SharedString oldValue = static_cast<Asset&>(*object).getProperty(name);
            std::pair<uint32_t, String> result = static_cast<Asset&>(*object).setProperty(name, value, m_userId);
            if (result.first == RCC_SUCCESS)
            {
               json_t *newObjectValues = object->toJson(OBJECT_JSON_SERVER_SIDE_ATTRIBUTES);
               writeAuditLogWithValues(AUDIT_OBJECTS, true, object->getId(), oldObjectValues, newObjectValues, L"Asset property %s changed", name.cstr());
               json_decref(newObjectValues);
            }
            else
            {
               response.setField(VID_ERROR_TEXT, result.second);
            }
            json_decref(oldObjectValues);
            response.setField(VID_RCC, result.first);
         }
         else
         {
            response.setField(VID_RCC, RCC_INCOMPATIBLE_OPERATION);
         }
      }
      else
      {
         writeAuditLog(AUDIT_OBJECTS, false, object->getId(), L"Access denied on setting asset property %s", name.cstr());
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
 * Delete asset property
 *
 * Called by:
 * CMD_DELETE_ASSET_PROPERTY
 *
 * Expected input parameters:
 * VID_OBJECT_ID     object id
 * VID_NAME          attribute name
 *
 * Return values:
 * VID_RCC                          Request completion code
 */
void ClientSession::deleteAssetProperty(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID));
   if (object != nullptr)
   {
      SharedString name = request.getFieldAsSharedString(VID_NAME);
      if (object->checkAccessRights(m_userId, OBJECT_ACCESS_MODIFY))
      {
         if (object->getObjectClass() == OBJECT_ASSET)
         {
            json_t *oldValue = object->toJson(OBJECT_JSON_SERVER_SIDE_ATTRIBUTES);
            uint32_t result = static_cast<Asset&>(*object).deleteProperty(name, m_userId);
            if (result == RCC_SUCCESS)
            {
               json_t *newValue = object->toJson(OBJECT_JSON_SERVER_SIDE_ATTRIBUTES);
               writeAuditLogWithValues(AUDIT_OBJECTS, true, object->getId(), oldValue, newValue, L"Asset property %s deleted", name.cstr());
               json_decref(newValue);
            }
            else
            {
               response.setField(VID_ERROR_TEXT, L"Attribute is mandatory");
            }
            json_decref(oldValue);
            response.setField(VID_RCC, result);
         }
         else
         {
            response.setField(VID_RCC, RCC_INCOMPATIBLE_OPERATION);
         }
      }
      else
      {
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
         writeAuditLog(AUDIT_OBJECTS, false, object->getId(), L"Access denied on deleting asset property %s", name.cstr());
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   sendMessage(response);
}

/**
 * Link asset with another object
 *
 * Called by:
 * CMD_LINK_ASSET
 *
 * Expected input parameters:
 * VID_ASSET_ID               asset object id
 * VID_OBJECT_ID              other object id
 * VID_SERIAL_NUMBER          optional serial number of object's component to link asset to (object must be a node)
 * VID_UPDATE_IDENTIFICATION  if set, asset identification properties (serial number or MAC address) will be updated from object
 *
 * Return values:
 * VID_RCC                          Request completion code
 * VID_ERROR_TEXT                   Error details (optional)
 */
void ClientSession::linkAsset(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   shared_ptr<Asset> asset = static_pointer_cast<Asset>(FindObjectById(request.getFieldAsUInt32(VID_ASSET_ID), OBJECT_ASSET));
   shared_ptr<NetObj> newTarget = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID));
   if ((asset != nullptr) && (newTarget != nullptr))
   {
      TCHAR componentSerial[64];
      request.getFieldAsString(VID_SERIAL_NUMBER, componentSerial, 64);
      bool componentLink = (componentSerial[0] != 0);

      shared_ptr<NetObj> oldTarget = FindObjectById(asset->getLinkedObjectId());
      // Asset currently linked to new target will be unlinked unless this is a component link
      shared_ptr<Asset> oldAsset = (!componentLink && (newTarget->getAssetId() != 0)) ? static_pointer_cast<Asset>(FindObjectById(newTarget->getAssetId(), OBJECT_ASSET)) : shared_ptr<Asset>();
      if ((asset->getLinkedObjectId() == 0) || (oldTarget != nullptr))
      {
         if (asset->checkAccessRights(m_userId, OBJECT_ACCESS_MODIFY) && newTarget->checkAccessRights(m_userId, OBJECT_ACCESS_MODIFY) &&
             ((oldTarget == nullptr) || oldTarget->checkAccessRights(m_userId, OBJECT_ACCESS_MODIFY)) &&
             ((oldAsset == nullptr) || oldAsset->checkAccessRights(m_userId, OBJECT_ACCESS_MODIFY)))
         {
            if (componentLink)
            {
               if (newTarget->getObjectClass() != OBJECT_NODE)
               {
                  response.setField(VID_RCC, RCC_INCOMPATIBLE_OPERATION);
               }
               else if (!static_cast<Node&>(*newTarget).hasComponent(componentSerial))
               {
                  response.setField(VID_RCC, RCC_INVALID_ARGUMENT);
                  response.setField(VID_ERROR_TEXT, StringBuffer(L"Component with serial number ").append(componentSerial).append(L" not found in node inventory"));
               }
               else
               {
                  // Component serial number is asset's identity, so it is always written into asset properties
                  std::pair<uint32_t, String> result = UpdateAssetIdentification(asset.get(), newTarget.get(), componentSerial, m_userId);
                  if (result.first == RCC_SUCCESS)
                  {
                     LinkAsset(asset.get(), newTarget.get(), componentSerial, this);
                     asset->autoFillProperties();
                  }
                  else
                  {
                     response.setField(VID_ERROR_TEXT, result.second);
                  }
                  response.setField(VID_RCC, result.first);
               }
            }
            else if (IsValidAssetLinkTargetClass(newTarget->getObjectClass()))
            {
               if (request.getFieldAsBoolean(VID_UPDATE_IDENTIFICATION))
               {
                  std::pair<uint32_t, String> result = UpdateAssetIdentification(asset.get(), newTarget.get(), nullptr, m_userId);
                  if (result.first == RCC_SUCCESS)
                  {
                     LinkAsset(asset.get(), newTarget.get(), nullptr, this);
                     asset->autoFillProperties();
                  }
                  else
                  {
                     response.setField(VID_ERROR_TEXT, result.second);
                  }
                  response.setField(VID_RCC, result.first);
               }
               else
               {
                  LinkAsset(asset.get(), newTarget.get(), nullptr, this);
                  response.setField(VID_RCC, RCC_SUCCESS);
               }
            }
            else
            {
               response.setField(VID_RCC, RCC_INCOMPATIBLE_OPERATION);
            }
         }
         else
         {
            writeAuditLog(AUDIT_OBJECTS, false, asset->getId(), L"Access denied on linking this asset to object \"%s\" [%u]", newTarget->getName(), newTarget->getId());
            writeAuditLog(AUDIT_OBJECTS, false, newTarget->getId(), L"Access denied on linking this object to asset \"%s\" [%u]", asset->getName(), asset->getId());
            if (oldTarget != nullptr)
               writeAuditLog(AUDIT_OBJECTS, false, oldTarget->getId(), L"Access denied on unlinking this object from asset \"%s\" [%u]", asset->getName(), asset->getId());
            response.setField(VID_RCC, RCC_ACCESS_DENIED);
         }
      }
      else
      {
         response.setField(VID_RCC, RCC_INTERNAL_ERROR);
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   sendMessage(response);
}

/**
 * Remove asset's with another object
 *
 * Called by:
 * CMD_UNLINK_ASSET
 *
 * Expected input parameters:
 * VID_ASSET_ID      asset object id
 *
 * Return values:
 * VID_RCC                          Request completion code
 */
void ClientSession::unlinkAsset(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   shared_ptr<Asset> asset = static_pointer_cast<Asset>(FindObjectById(request.getFieldAsUInt32(VID_ASSET_ID), OBJECT_ASSET));
   if (asset != nullptr)
   {
      if (asset->getLinkedObjectId() != 0)
      {
         shared_ptr<NetObj> target = FindObjectById(asset->getLinkedObjectId());
         if (target != nullptr)
         {
            if (asset->checkAccessRights(m_userId, OBJECT_ACCESS_MODIFY) && target->checkAccessRights(m_userId, OBJECT_ACCESS_MODIFY))
            {
               UnlinkAsset(asset.get(), this);
               response.setField(VID_RCC, RCC_SUCCESS);
            }
            else
            {
               writeAuditLog(AUDIT_OBJECTS, false, asset->getId(), L"Access denied on unlinking this asset from object \"%s\" [%u]", target->getName(), target->getId());
               writeAuditLog(AUDIT_OBJECTS, false, target->getId(), L"Access denied on unlinking this object from asset \"%s\" [%u]", asset->getName(), asset->getId());
               response.setField(VID_RCC, RCC_ACCESS_DENIED);
            }
         }
         else
         {
            response.setField(VID_RCC, RCC_INTERNAL_ERROR);
         }
      }
      else
      {
         response.setField(VID_RCC, RCC_SUCCESS);
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   sendMessage(response);
}
