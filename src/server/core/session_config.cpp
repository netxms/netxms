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
** File: session_config.cpp
**
**/

#include "nxcore.h"
#include <netxms_mt.h>
#include <nxcore_websvc.h>
#include <nxcore_netconf.h>
#include <nxcore_logs.h>
#include <nxcore_ps.h>
#include <asset_management.h>
#include <netxms-version.h>
#include <cloud-connector.h>

void ResetDiscoveryPoller();
NXCPMessage *ForwardMessageToReportingServer(NXCPMessage *request, ClientSession *session);

uint32_t StreamFileToReportingServer(const TCHAR *localFilePath, const TCHAR *remoteFileName);
bool UpdateAddressListFromMessage(const NXCPMessage& msg);

bool GetSummaryTableScriptDependencies(uint32_t id, StringSet *dependencies);

uint32_t CompileMibFiles(ClientSession *session, uint32_t requestId);

void ExportSyslogParserRulesJSON(const NXCPMessage& request, long countFieldId, long baseId, json_t *object);
void ExportWinlogParserRulesJSON(const NXCPMessage& request, long countFieldId, long baseId, json_t *object);
void ExportOtelLogParserRulesJSON(const NXCPMessage& request, long countFieldId, long baseId, json_t *object);

/**
 * Send all configuration variables to client
 */
void ClientSession::getConfigurationVariables(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   // Check user rights
   if (checkSystemAccessRights(SYSTEM_ACCESS_SERVER_CONFIG))
   {
      DB_HANDLE hdb = DBConnectionPoolAcquireConnection();

      // Retrieve configuration variables from database
      DB_RESULT hResult = DBSelect(hdb, _T("SELECT var_name,var_value,need_server_restart,data_type,description,default_value,units FROM config WHERE is_visible=1"));
      if (hResult != nullptr)
      {
         // Send events, one per message
         int count = DBGetNumRows(hResult);
         response.setField(VID_NUM_VARIABLES, static_cast<uint32_t>(count));
         uint32_t fieldId = VID_VARLIST_BASE;
         TCHAR buffer[MAX_CONFIG_VALUE_LENGTH];
         for(int i = 0; i < count; i++, fieldId += 10)
         {
            response.setField(fieldId, DBGetField(hResult, i, 0, buffer, MAX_DB_STRING));
            wchar_t dataType[2];
            DBGetField(hResult, i, 3, dataType, 2);
            DBGetField(hResult, i, 1, buffer, MAX_CONFIG_VALUE_LENGTH);
            if (dataType[0] == L'P')
               response.setField(fieldId + 1, (buffer[0] != 0) ? CONFIG_SECRET_PLACEHOLDER : L"");
            else
               response.setField(fieldId + 1, buffer);
            response.setField(fieldId + 2, static_cast<uint16_t>(DBGetFieldLong(hResult, i, 2)));
            response.setField(fieldId + 3, dataType);
            response.setField(fieldId + 4, DBGetField(hResult, i, 4, buffer, MAX_CONFIG_VALUE_LENGTH));
            response.setField(fieldId + 5, DBGetField(hResult, i, 5, buffer, MAX_CONFIG_VALUE_LENGTH));
            response.setField(fieldId + 6, DBGetField(hResult, i, 6, buffer, MAX_CONFIG_VALUE_LENGTH));
         }
         DBFreeResult(hResult);

         hResult = DBSelect(hdb, _T("SELECT var_name,var_value,var_description FROM config_values"));
         if (hResult != nullptr)
         {
            count = DBGetNumRows(hResult);
            response.setField(VID_NUM_VALUES, count);
            for(int i = 0; i < count; i++)
            {
               response.setField(fieldId++, DBGetField(hResult, i, 0, buffer, MAX_DB_STRING));
               response.setField(fieldId++, DBGetField(hResult, i, 1, buffer, MAX_CONFIG_VALUE_LENGTH));
               response.setField(fieldId++, DBGetField(hResult, i, 2, buffer, MAX_DB_STRING));
            }
            DBFreeResult(hResult);

            response.setField(VID_RCC, RCC_SUCCESS);
         }
         else
         {
            response.setField(VID_RCC, RCC_DB_FAILURE);
         }
      }
      else
      {
         response.setField(VID_RCC, RCC_DB_FAILURE);
      }
      DBConnectionPoolReleaseConnection(hdb);
   }
   else
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }

   sendMessage(response);
}

/**
 * Get public configuration variable by name
 */
void ClientSession::getPublicConfigurationVariable(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();

   DB_STATEMENT hStmt = DBPrepare(hdb, L"SELECT var_value FROM config WHERE var_name=? AND is_public='Y' AND data_type<>'P'");
   if (hStmt != nullptr)
   {
      wchar_t name[64];
      request.getFieldAsString(VID_NAME, name, 64);
      DBBind(hStmt, 1, DB_SQLTYPE_VARCHAR, name, DB_BIND_STATIC);

      DB_RESULT hResult = DBSelectPrepared(hStmt);
      if (hResult != nullptr)
      {
         if (DBGetNumRows(hResult) > 0)
         {
            wchar_t value[MAX_CONFIG_VALUE_LENGTH];
            response.setField(VID_VALUE, DBGetField(hResult, 0, 0, value, MAX_CONFIG_VALUE_LENGTH));
            response.setField(VID_RCC, RCC_SUCCESS);
         }
         else
         {
            response.setField(VID_RCC, RCC_UNKNOWN_CONFIG_VARIABLE);
         }
         DBFreeResult(hResult);
      }
      else
      {
         response.setField(VID_RCC, RCC_DB_FAILURE);
      }
      DBFreeStatement(hStmt);
   }
   else
   {
      response.setField(VID_RCC, RCC_DB_FAILURE);
   }

   DBConnectionPoolReleaseConnection(hdb);

   sendMessage(response);
}

/**
 * Set configuration variable's value
 */
void ClientSession::setConfigurationVariable(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   wchar_t name[MAX_OBJECT_NAME];
   request.getFieldAsString(VID_NAME, name, MAX_OBJECT_NAME);

   if (checkSystemAccessRights(SYSTEM_ACCESS_SERVER_CONFIG))
   {
      wchar_t oldValue[MAX_CONFIG_VALUE_LENGTH], newValue[MAX_CONFIG_VALUE_LENGTH];
      request.getFieldAsString(VID_VALUE, newValue, MAX_CONFIG_VALUE_LENGTH);
      uint32_t rcc = ValidateConfigVariableValue(name, newValue);
      if ((rcc == RCC_SUCCESS) && IsSecretConfigVariable(name))
      {
         // Placeholder sent back by client means that secret was not changed
         if (wcscmp(newValue, CONFIG_SECRET_PLACEHOLDER))
         {
            if (ConfigWriteStr(name, newValue, true))
               writeAuditLog(AUDIT_SYSCFG, true, 0, L"Secret server configuration variable \"%s\" changed", name);
            else
               rcc = RCC_DB_FAILURE;
         }
      }
      else if (rcc == RCC_SUCCESS)
      {
         ConfigReadStr(name, oldValue, MAX_CONFIG_VALUE_LENGTH, L"");
         if (ConfigWriteStr(name, newValue, true))
         {
            writeAuditLogWithValues(AUDIT_SYSCFG, true, 0, oldValue, newValue, 'T',
               L"Server configuration variable \"%s\" changed from \"%s\" to \"%s\"", name, oldValue, newValue);
         }
         else
         {
            rcc = RCC_DB_FAILURE;
         }
      }
      response.setField(VID_RCC, rcc);
   }
   else
   {
      writeAuditLog(AUDIT_SYSCFG, false, 0, L"Access denied on setting server configuration variable \"%s\"", name);
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }

   sendMessage(response);
}

/**
 * Set configuration variable's values to default
 */
void ClientSession::setDefaultConfigurationVariableValues(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   if (checkSystemAccessRights(SYSTEM_ACCESS_SERVER_CONFIG))
   {
      DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
      DB_STATEMENT stmt = DBPrepare(hdb, _T("SELECT default_value FROM config WHERE var_name=?"));
      if (stmt != nullptr)
      {
         int numVars = request.getFieldAsInt32(VID_NUM_VARIABLES);
         uint32_t fieldId = VID_VARLIST_BASE;
         wchar_t varName[64], defValue[MAX_CONFIG_VALUE_LENGTH];
         for(int i = 0; i < numVars; i++)
         {
            request.getFieldAsString(fieldId++, varName, 64);
            DBBind(stmt, 1, DB_SQLTYPE_VARCHAR, varName, DB_BIND_STATIC);

            DB_RESULT hResult = DBSelectPrepared(stmt);
            if (hResult == nullptr)
            {
               response.setField(VID_RCC, RCC_DB_FAILURE);
               break;
            }

            if (DBGetNumRows(hResult) == 0)
            {
               DBFreeResult(hResult);
               response.setField(VID_RCC, RCC_UNKNOWN_CONFIG_VARIABLE);
               break;
            }

            DBGetField(hResult, 0, 0, defValue, MAX_CONFIG_VALUE_LENGTH);
            DBFreeResult(hResult);

            if (ConfigWriteStr(varName, defValue, false))
            {
               response.setField(VID_RCC, RCC_SUCCESS);
               writeAuditLog(AUDIT_SYSCFG, true, 0, L"Server configuration variable %s reset to default value", varName);
            }
            else
            {
               response.setField(VID_RCC, RCC_DB_FAILURE);
               break;
            }
         }
         DBFreeStatement(stmt);
      }
      else
      {
         response.setField(VID_RCC, RCC_DB_FAILURE);
      }
      DBConnectionPoolReleaseConnection(hdb);
   }
   else
   {
      writeAuditLog(AUDIT_SYSCFG, false, 0, L"Access denied for setting server configuration variables to default");
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }
   sendMessage(response);
}

/**
 * Delete configuration variable
 */
void ClientSession::deleteConfigurationVariable(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   TCHAR name[MAX_OBJECT_NAME];
   request.getFieldAsString(VID_NAME, name, MAX_OBJECT_NAME);

   if (checkSystemAccessRights(SYSTEM_ACCESS_SERVER_CONFIG))
   {
      if (ConfigDelete(name))
		{
         response.setField(VID_RCC, RCC_SUCCESS);
			writeAuditLog(AUDIT_SYSCFG, true, 0, _T("Server configuration variable \"%s\" deleted"), name);
		}
      else
		{
         response.setField(VID_RCC, RCC_DB_FAILURE);
		}
   }
   else
   {
      writeAuditLog(AUDIT_SYSCFG, false, 0, _T("Access denied on delete server configuration variable \"%s\""), name);
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }

   sendMessage(response);
}

/**
 * Set configuration clob
 */
void ClientSession::setConfigCLOB(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   TCHAR name[MAX_OBJECT_NAME];
   request.getFieldAsString(VID_NAME, name, MAX_OBJECT_NAME);
	if (m_systemAccessRights & SYSTEM_ACCESS_SERVER_CONFIG)
	{
		TCHAR *newValue = request.getFieldAsString(VID_VALUE);
		if (newValue != nullptr)
		{
		   TCHAR *oldValue = ConfigReadCLOB(name, _T(""));
			if (ConfigWriteCLOB(name, newValue, TRUE))
			{
				response.setField(VID_RCC, RCC_SUCCESS);
				writeAuditLogWithValues(AUDIT_SYSCFG, true, 0, oldValue, newValue, 'T',
								            _T("Server configuration variable (long) \"%s\" changed"), name);
			}
			else
			{
				response.setField(VID_RCC, RCC_DB_FAILURE);
			}
			MemFree(oldValue);
			MemFree(newValue);
		}
		else
		{
			response.setField(VID_RCC, RCC_INVALID_REQUEST);
		}
	}
	else
	{
	   writeAuditLog(AUDIT_SYSCFG, false, 0, _T("Access denied on setting server configuration variable \"%s\""), name);
		response.setField(VID_RCC, RCC_ACCESS_DENIED);
	}

	sendMessage(response);
}

/**
 * Get value of configuration clob
 */
void ClientSession::getConfigCLOB(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

	if (m_systemAccessRights & SYSTEM_ACCESS_SERVER_CONFIG)
	{
	   TCHAR name[MAX_OBJECT_NAME];
      request.getFieldAsString(VID_NAME, name, MAX_OBJECT_NAME);
		TCHAR *value = ConfigReadCLOB(name, nullptr);
		if (value != nullptr)
		{
			response.setField(VID_VALUE, value);
			response.setField(VID_RCC, RCC_SUCCESS);
			MemFree(value);
		}
		else
		{
			response.setField(VID_RCC, RCC_UNKNOWN_VARIABLE);
		}
	}
	else
	{
		response.setField(VID_RCC, RCC_ACCESS_DENIED);
	}

	sendMessage(response);
}

/**
 * Get compiled MIB file
 */
void ClientSession::getMIBFile(const NXCPMessage& request)
{
   wchar_t mibFile[MAX_PATH];
   wcscpy(mibFile, g_netxmsdDataDir);
   wcslcat(mibFile, DFILE_COMPILED_MIB, MAX_PATH);
	sendFile(mibFile, request.getId(), 0);
}

/**
 * Get timestamp of compiled MIB file
 */
void ClientSession::getMIBTimestamp(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   wchar_t mibFileName[MAX_PATH];
   wcscpy(mibFileName, g_netxmsdDataDir);
   wcslcat(mibFileName, DFILE_COMPILED_MIB, MAX_PATH);

   uint32_t timestamp;
   uint32_t rc = SnmpGetMIBTreeTimestamp(mibFileName, &timestamp);
   if (rc == SNMP_ERR_SUCCESS)
   {
      response.setField(VID_RCC, RCC_SUCCESS);
      response.setField(VID_TIMESTAMP, timestamp);
		response.setField(VID_FILE_SIZE, FileSize(mibFileName));
   }
   else
   {
      switch(rc)
      {
         case SNMP_ERR_FILE_IO:
            response.setField(VID_RCC, RCC_FILE_IO_ERROR);
            break;
         case SNMP_ERR_BAD_FILE_HEADER:
            response.setField(VID_RCC, RCC_CORRUPTED_MIB_FILE);
            break;
         default:
            response.setField(VID_RCC, RCC_INTERNAL_ERROR);
            break;
      }
   }

   sendMessage(response);
}

/**
 * Get address list
 */
void ClientSession::getAddrList(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   if (m_systemAccessRights & SYSTEM_ACCESS_SERVER_CONFIG)
   {
      ObjectArray<InetAddressListElement> *list = LoadServerAddressList(request.getFieldAsInt32(VID_ADDR_LIST_TYPE));
      if (list != nullptr)
      {
         response.setField(VID_NUM_RECORDS, list->size());

         uint32_t fieldId = VID_ADDR_LIST_BASE;
         for(int i = 0; i < list->size(); i++)
         {
            list->get(i)->fillMessage(&response, fieldId);
            fieldId += 10;
         }
         response.setField(VID_RCC, RCC_SUCCESS);
         delete list;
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
 * Set address list
 */
void ClientSession::setAddrList(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   int listType = request.getFieldAsInt32(VID_ADDR_LIST_TYPE);
   if (m_systemAccessRights & SYSTEM_ACCESS_SERVER_CONFIG)
   {
      if (UpdateAddressListFromMessage(request))
      {
         response.setField(VID_RCC, RCC_SUCCESS);
         WriteAuditLog(AUDIT_SYSCFG, true, m_userId, m_workstation, m_id, 0, _T("Address list %d modified"), listType);
         if (listType == ADDR_LIST_TOPOLOGY_EXCLUDED_SUBNETS)
            ReloadTopologyExcludedSubnets();
      }
      else
      {
         response.setField(VID_RCC, RCC_DB_FAILURE);
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
      WriteAuditLog(AUDIT_SYSCFG, false, m_userId, m_workstation, m_id, 0, _T("Access denied on modify address list %d"), listType);
   }

   sendMessage(response);
}

/**
 * Reset server component
 */
void ClientSession::resetComponent(const NXCPMessage& request)
{
   NXCPMessage msg;
   UINT32 dwCode;

   msg.setCode(CMD_REQUEST_COMPLETED);
   msg.setId(request.getId());

   if (m_systemAccessRights & SYSTEM_ACCESS_SERVER_CONFIG)
   {
      dwCode = request.getFieldAsUInt32(VID_COMPONENT_ID);
      switch(dwCode)
      {
         case SRV_COMPONENT_DISCOVERY_MGR:
            ResetDiscoveryPoller();
            msg.setField(VID_RCC, RCC_SUCCESS);
            break;
         default:
            msg.setField(VID_RCC, RCC_INVALID_ARGUMENT);
            break;
      }
   }
   else
   {
      msg.setField(VID_RCC, RCC_ACCESS_DENIED);
   }

   sendMessage(msg);
}

/**
 * Get list of events used by template's or node's DCIs
 */
void ClientSession::getRelatedEventList(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID));
   if (object != nullptr)
   {
      if (object->checkAccessRights(m_userId, OBJECT_ACCESS_READ))
      {
         if (object->isDataCollectionTarget() || (object->getObjectClass() == OBJECT_TEMPLATE))
         {
            HashSet<uint32_t> *eventList = static_cast<DataCollectionOwner&>(*object).getRelatedEventsList();
            response.setField(VID_NUM_EVENTS, (UINT32)eventList->size());
            response.setFieldFromInt32Array(VID_EVENT_LIST, eventList);
            delete eventList;
            response.setField(VID_RCC, RCC_SUCCESS);
         }
         else
         {
            response.setField(VID_RCC, RCC_INCOMPATIBLE_OPERATION);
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
 * Get list of scripts used by template's or node's DCIs
 */
void ClientSession::getDCIScriptList(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID));
   if (object != nullptr)
   {
      if (object->checkAccessRights(m_userId, OBJECT_ACCESS_READ | OBJECT_ACCESS_READ_DC_CONFIG))
      {
         if (object->isDataCollectionTarget() || (object->getObjectClass() == OBJECT_TEMPLATE))
         {
            unique_ptr<StringSet> scripts = static_cast<DataCollectionOwner&>(*object).getDCIScriptList();

            // Also include auto-bind filter dependencies for templates
            if (object->getObjectClass() == OBJECT_TEMPLATE)
            {
               static_cast<Template&>(*object).getAutoBindScriptDependencies(scripts.get());
            }

            response.setField(VID_NUM_SCRIPTS, static_cast<uint32_t>(scripts->size()));
            uint32_t fieldId = VID_SCRIPT_LIST_BASE;
            scripts->forEach(
               [&response, &fieldId] (const TCHAR *name) -> bool
               {
                  response.setField(fieldId++, ResolveScriptName(name));
                  response.setField(fieldId++, name);
                  return true;
               });
            response.setField(VID_RCC, RCC_SUCCESS);
         }
         else
         {
            response.setField(VID_RCC, RCC_INCOMPATIBLE_OPERATION);
         }
      }
      else
      {
         writeAuditLog(AUDIT_OBJECTS, false, object->getId(), L"Access denied on reading data collection configuration for object %s", object->getName());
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
 * Get list of scripts used by event processing policy rules
 */
void ClientSession::getEPPScriptList(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   if (checkSystemAccessRights(SYSTEM_ACCESS_EPP))
   {
      StringSet scripts;
      uint32_t count = request.getFieldAsUInt32(VID_NUM_RULES);
      if (count > 0)
      {
         auto guids = MemAllocArray<uuid>(count);
         uint32_t fieldId = VID_RULE_LIST_BASE;
         for (uint32_t i = 0; i < count; i++)
         {
            guids[i] = request.getFieldAsGUID(fieldId++);
         }
         GetEventProcessingPolicy()->getScriptDependencies(count, guids, &scripts);
         MemFree(guids);
      }
      response.setField(VID_NUM_SCRIPTS, static_cast<uint32_t>(scripts.size()));
      uint32_t fieldId = VID_SCRIPT_LIST_BASE;
      scripts.forEach(
         [&response, &fieldId](const TCHAR *name) -> bool
         {
            response.setField(fieldId++, ResolveScriptName(name));
            response.setField(fieldId++, name);
            return true;
         });
      response.setField(VID_RCC, RCC_SUCCESS);
   }
   else
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }

   sendMessage(response);
}

/**
 * Get list of scripts used by DCI summary table filters
 */
void ClientSession::getSummaryTableScriptList(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   if (checkSystemAccessRights(SYSTEM_ACCESS_MANAGE_SUMMARY_TBLS))
   {
      StringSet scripts;
      uint32_t count = request.getFieldAsUInt32(VID_NUM_ITEMS);
      uint32_t fieldId = VID_ITEM_LIST;
      for (uint32_t i = 0; i < count; i++)
      {
         uint32_t tableId = request.getFieldAsUInt32(fieldId++);
         GetSummaryTableScriptDependencies(tableId, &scripts);
      }
      response.setField(VID_NUM_SCRIPTS, static_cast<uint32_t>(scripts.size()));
      fieldId = VID_SCRIPT_LIST_BASE;
      scripts.forEach(
         [&response, &fieldId](const TCHAR *name) -> bool
         {
            response.setField(fieldId++, ResolveScriptName(name));
            response.setField(fieldId++, name);
            return true;
         });
      response.setField(VID_RCC, RCC_SUCCESS);
   }
   else
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }

   sendMessage(response);
}

/**
 * Find configuration export section requested in given message that cannot be exported with given system access rights.
 * Sections require same rights as reading their elements with dedicated calls. Returns section name or nullptr if all
 * requested sections can be exported.
 */
static const wchar_t *FindDeniedExportSection(const NXCPMessage& request, uint64_t systemAccessRights)
{
   static const struct
   {
      uint32_t fieldId;
      uint64_t accessRights;
      const wchar_t *name;
   } sections[] =
   {
      { VID_SCRIPT_LIST, SYSTEM_ACCESS_MANAGE_SCRIPTS, L"scripts" },
      { VID_TOOL_LIST, SYSTEM_ACCESS_MANAGE_TOOLS, L"object tools" },
      { VID_SUMMARY_TABLE_LIST, SYSTEM_ACCESS_MANAGE_SUMMARY_TBLS, L"DCI summary tables" },
      { VID_WEB_SERVICE_DEF_LIST, SYSTEM_ACCESS_WEB_SERVICE_DEFINITIONS, L"web service definitions" },
      { VID_NETCONF_QUERY_LIST, SYSTEM_ACCESS_WEB_SERVICE_DEFINITIONS, L"NETCONF queries" }
   };

   for(size_t i = 0; i < sizeof(sections) / sizeof(sections[0]); i++)
   {
      if (systemAccessRights & sections[i].accessRights)
         continue;
      IntegerArray<uint32_t> idList;
      request.getFieldAsInt32Array(sections[i].fieldId, &idList);
      if (!idList.isEmpty())
         return sections[i].name;
   }
   return nullptr;
}

/**
 * Export server configuration (event, templates, etc.)
 */
void ClientSession::exportConfiguration(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   wchar_t exportFileName[MAX_PATH];
   bool success = false;

   if (checkSystemAccessRights(SYSTEM_ACCESS_CONFIGURE_TRAPS | SYSTEM_ACCESS_VIEW_EVENT_DB | SYSTEM_ACCESS_EPP | SYSTEM_ACCESS_SERVER_CONFIG))
   {
      const wchar_t *deniedSection = FindDeniedExportSection(request, m_systemAccessRights);
      if (deniedSection != nullptr)
      {
         writeAuditLog(AUDIT_SYSCFG, false, 0, L"Access denied on exporting %s", deniedSection);
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
         sendMessage(response);
         return;
      }

      IntegerArray<uint32_t> templateList;
      request.getFieldAsInt32Array(VID_OBJECT_LIST, &templateList);

      int i;
      for(i = 0; i < templateList.size(); i++)
      {
         shared_ptr<NetObj> object = FindObjectById(templateList.get(i));
         if (object != nullptr)
         {
            if (object->getObjectClass() == OBJECT_TEMPLATE)
            {
               if (!object->checkAccessRights(m_userId, OBJECT_ACCESS_READ | OBJECT_ACCESS_READ_DC_CONFIG))
               {
                  writeAuditLog(AUDIT_OBJECTS, false, object->getId(), L"Access denied on reading data collection configuration for object %s", object->getName());
                  response.setField(VID_RCC, RCC_ACCESS_DENIED);
                  break;
               }
            }
            else
            {
               response.setField(VID_RCC, RCC_INCOMPATIBLE_OPERATION);
               break;
            }
         }
         else
         {
            response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
            break;
         }
      }

      if (i == templateList.size())   // All objects passed test
      {
         GetNetXMSDirectory(nxDirData, exportFileName);
         wcslcat(exportFileName, FS_PATH_SEPARATOR L"export-", MAX_PATH);
         IntegerToString(GetCurrentTimeMs(), &exportFileName[wcslen(exportFileName)]);
         wcslcat(exportFileName, L".json", MAX_PATH);

         FILE *out = _wfopen(exportFileName, L"w");
         if (out != nullptr)
         {
            json_t *root = json_object();

            // Set format version to 6 (JSON format)
            json_object_set_new(root, "formatVersion", json_integer(6));
            json_object_set_new(root, "nxslVersionV5", json_boolean(true));

            // Server information
            json_t *server = json_object();
            json_object_set_new(server, "version", json_string(NETXMS_VERSION_STRING_A));
            json_object_set_new(server, "buildTag", json_string(NETXMS_BUILD_TAG_A));

            wchar_t osVersion[256];
            GetOSVersionString(osVersion, 256);
#ifdef UNICODE
            json_object_set_new(server, "operatingSystem", json_string_t(osVersion));
#else
            json_object_set_new(server, "operatingSystem", json_string(osVersion));
#endif
            json_object_set_new(root, "server", server);

            // Description
            wchar_t *description = request.getFieldAsString(VID_DESCRIPTION);
            json_object_set_new(root, "description", description ? json_string_t(description) : json_string(""));
            MemFree(description);

            // Export events
            json_t *events = json_array();
            IntegerArray<uint32_t> idList;
            request.getFieldAsInt32Array(VID_EVENT_LIST, &idList);
            for(int i = 0; i < idList.size(); i++)
            {
               CreateEventTemplateExportRecord(events, idList.get(i));
            }
            json_object_set_new(root, "events", events);

            // Export templates and non-default retention policies referenced by their data collection objects
            json_t *templates = json_array();
            StringList exportErrors;
            IntegerArray<uint32_t> retentionPolicyList;
            for(int i = 0; i < templateList.size(); i++)
            {
               shared_ptr<NetObj> object = FindObjectById(templateList.get(i));
               if ((object != nullptr) && (object->getObjectClass() == OBJECT_TEMPLATE))
               {
                  static_cast<Template*>(object.get())->createExportRecord(templates, &exportErrors);
                  SharedObjectArray<DCObject> dcObjects = static_cast<Template*>(object.get())->getDCObjectsByFilter(
                     [] (DCObject *dco) -> bool { return (dco->getRetentionType() == DC_RETENTION_POLICY) && (dco->getRetentionPolicyId() != DEFAULT_RETENTION_POLICY_ID); });
                  for(int j = 0; j < dcObjects.size(); j++)
                  {
                     if (!retentionPolicyList.contains(dcObjects.get(j)->getRetentionPolicyId()))
                        retentionPolicyList.add(dcObjects.get(j)->getRetentionPolicyId());
                  }
               }
            }
            json_object_set_new(root, "templates", templates);

            json_t *retentionPolicies = json_array();
            for(int i = 0; i < retentionPolicyList.size(); i++)
            {
               unique_ptr<RetentionPolicy> policy = FindRetentionPolicyById(retentionPolicyList.get(i));
               if (policy != nullptr)
                  json_array_append_new(retentionPolicies, policy->toJson());
            }
            json_object_set_new(root, "retentionPolicies", retentionPolicies);

            // Export traps
            json_t *traps = json_array();
            idList.clear();
            request.getFieldAsInt32Array(VID_TRAP_LIST, &idList);
            for(int i = 0; i < idList.size(); i++)
            {
               json_t *trap = CreateTrapMappingExportRecord(idList.get(i));
               if (trap != nullptr)
               {
                  json_array_append_new(traps, trap);
               }
            }
            json_object_set_new(root, "traps", traps);

            // Export rules using request UUIDs
            json_t *rules = json_array();
            EventProcessingPolicy *epp = GetEventProcessingPolicy();
            uint32_t count = request.getFieldAsUInt32(VID_NUM_RULES);
            if (count > 0)
            {
               uint32_t fieldId = VID_RULE_LIST_BASE;
               for(uint32_t i = 0; i < count; i++)
               {
                  uuid_t guid;
                  request.getFieldAsBinary(fieldId++, guid, UUID_LENGTH);

                  // Use new JSON export method
                  json_t *ruleObj = epp->exportRule(uuid(guid));
                  if (ruleObj != nullptr)
                  {
                     json_array_append_new(rules, ruleObj);
                  }
               }
            }
            json_object_set_new(root, "rules", rules);

            // Export rule ordering and referenced chain registry entries only if there are rules to export
            if (json_array_size(rules) > 0)
            {
               json_t *ruleOrdering = epp->exportRuleOrdering();
               if (ruleOrdering != nullptr)
               {
                  json_object_set_new(root, "ruleOrdering", ruleOrdering);
               }
               else
               {
                  json_object_set_new(root, "ruleOrdering", json_array());
               }
               json_object_set_new(root, "chains", epp->exportChains(rules));
            }

            // Export scripts
            json_t *scripts = json_array();
            idList.clear();
            request.getFieldAsInt32Array(VID_SCRIPT_LIST, &idList);
            for(int i = 0; i < idList.size(); i++)
            {
               json_t *script = CreateScriptExportRecord(idList.get(i));
               if (script != nullptr)
               {
                  json_array_append_new(scripts, script);
               }
            }
            json_object_set_new(root, "scripts", scripts);

            // Export object tools
            json_t *objectTools = json_array();
            idList.clear();
            request.getFieldAsInt32Array(VID_TOOL_LIST, &idList);
            for(int i = 0; i < idList.size(); i++)
            {
               json_t *tool = CreateObjectToolExportRecord(idList.get(i));
               if (tool != nullptr)
               {
                  json_array_append_new(objectTools, tool);
               }
            }
            json_object_set_new(root, "objectTools", objectTools);

            // Export DCI summary tables
            json_t *dciSummaryTables = json_array();
            idList.clear();
            request.getFieldAsInt32Array(VID_SUMMARY_TABLE_LIST, &idList);
            for(int i = 0; i < idList.size(); i++)
            {
               CreateSummaryTableExportRecord(idList.get(i), dciSummaryTables);
            }
            json_object_set_new(root, "dciSummaryTables", dciSummaryTables);

            // Export mapping tables
            json_t *mappingTables = json_array();
            idList.clear();
            request.getFieldAsInt32Array(VID_MAPPING_TABLE_LIST, &idList);
            for(int i = 0; i < idList.size(); i++)
            {
               CreateMappingTableExportRecord(mappingTables, idList.get(i));
            }
            json_object_set_new(root, "mappingTables", mappingTables);

            // Export actions
            json_t *actions = json_array();
            idList.clear();
            request.getFieldAsInt32Array(VID_ACTION_LIST, &idList);
            for(int i = 0; i < idList.size(); i++)
            {
               json_t *action = CreateActionExportRecord(idList.get(i));
               if (action != nullptr)
               {
                  json_array_append_new(actions, action);
               }
            }
            json_object_set_new(root, "actions", actions);

            // Export web service definitions
            json_t *webServiceDefinitions = json_array();
            idList.clear();
            request.getFieldAsInt32Array(VID_WEB_SERVICE_DEF_LIST, &idList);
            CreateWebServiceDefinitionExportRecord(webServiceDefinitions, idList.size(), idList.getBuffer());
            json_object_set_new(root, "webServiceDefinitions", webServiceDefinitions);

            // Export NETCONF query definitions
            json_t *netconfQueries = json_array();
            idList.clear();
            request.getFieldAsInt32Array(VID_NETCONF_QUERY_LIST, &idList);
            CreateNetconfQueryDefinitionExportRecords(netconfQueries, idList.size(), idList.getBuffer());
            json_object_set_new(root, "netconfQueries", netconfQueries);

            // Export asset management schema
            json_t *assetManagementSchema = json_array();
            StringList assetAttributeNames(request, VID_ASSET_ATTRIBUTE_NAMES);
            ExportAssetManagementSchema(assetManagementSchema, assetAttributeNames);
            json_object_set_new(root, "assetManagementSchema", assetManagementSchema);

            // Export log parser rules - separate sections like XML
            json_t *syslog = json_object();
            ExportSyslogParserRulesJSON(request, VID_SYSLOG_NUM_RECORDS, VID_SYSLOG_RULES_LIST_BASE, syslog);
            json_object_set_new(root, "syslog", syslog);

            json_t *winlog = json_object();
            ExportWinlogParserRulesJSON(request, VID_WIN_LOG_NUM_RECORDS, VID_WIN_EVENT_RULES_LIST_BASE, winlog);
            json_object_set_new(root, "winlog", winlog);

            json_t *opentelemetry = json_object();
            ExportOtelLogParserRulesJSON(request, VID_OTEL_LOG_NUM_RECORDS, VID_OTEL_LOG_RULES_LIST_BASE, opentelemetry);
            json_object_set_new(root, "opentelemetry", opentelemetry);

            // Write JSON to file unless some parts could not be exported and caller did not allow to skip them
            if (!exportErrors.isEmpty() && !(request.getFieldAsUInt32(VID_FLAGS) & CFG_EXPORT_SKIP_UNEXPORTABLE_FILES))
            {
               response.setField(VID_RCC, RCC_POLICY_FILES_NOT_EXPORTABLE);
               wchar_t *errorText = exportErrors.join(L"\n");
               response.setField(VID_ERROR_TEXT, errorText);
               MemFree(errorText);
            }
            else
            {
               char *jsonString = json_dumps(root, JSON_INDENT(2) | JSON_PRESERVE_ORDER);
               if (jsonString != nullptr)
               {
                  fputs(jsonString, out);
                  MemFree(jsonString);
                  response.setField(VID_RCC, RCC_SUCCESS);
                  success = true;
               }
               else
               {
                  response.setField(VID_RCC, RCC_INTERNAL_ERROR);
               }
            }
            json_decref(root);
            fclose(out);
            if (!success)
               _wremove(exportFileName);
         }
         else
         {
            debugPrintf(4, L"Cannot open configuration export file \"%s\" (%s)", exportFileName, _wcserror(errno));
            response.setField(VID_RCC, RCC_FILE_IO_ERROR);
         }
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }

   sendMessage(response);

   if (success)
   {
      sendFile(exportFileName, request.getId(), 0, true);
      _wremove(exportFileName);
   }
}

/**
 * Import server configuration (events, templates, etc.)
 */
void ClientSession::importConfiguration(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   if (checkSystemAccessRights(SYSTEM_ACCESS_IMPORT_CONFIGURATION))
   {
      char *content = request.getFieldAsUtf8String(VID_NXMP_CONTENT);
      if (content != nullptr)
      {
         uint32_t flags = request.getFieldAsUInt32(VID_FLAGS);

         finalizeConfigurationImport(content, flags, &response);

         MemFree(content);
      }
      else
      {
         response.setField(VID_RCC, RCC_INVALID_ARGUMENT);
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }

   sendMessage(response);
}

/**
 * Import server configuration (events, templates, etc.)
 */
void ClientSession::importConfigurationFromFile(const NXCPMessage& request)
{
   uint32_t requestId = request.getId();
   NXCPMessage response(CMD_REQUEST_COMPLETED, requestId);

   if (checkSystemAccessRights(SYSTEM_ACCESS_IMPORT_CONFIGURATION))
   {
      TCHAR fileName[MAX_PATH];
      _sntprintf(fileName, MAX_PATH, _T("%s") FS_PATH_SEPARATOR _T("import-%s"), g_netxmsdDataDir, uuid::generate().toString().cstr());
      debugPrintf(5, _T("importConfigurationFromFile: fileName=%s"), fileName);

      ServerDownloadFileInfo *dInfo = new ServerDownloadFileInfo(fileName,
         [this, requestId] (const TCHAR *fileName, uint32_t uploadData, bool success) -> void
         {
            if (!success)
               return;

            NXCPMessage response2(CMD_REQUEST_COMPLETED, requestId);

            // Read file content
            FILE *file = _tfopen(fileName, _T("r"));
            if (file != nullptr)
            {
               fseek(file, 0, SEEK_END);
               long size = ftell(file);
               fseek(file, 0, SEEK_SET);

               char *content = (char*)malloc(size + 1);
               if (content != nullptr)
               {
                  size_t bytesRead = fread(content, 1, size, file);
                  content[bytesRead] = 0;

                  finalizeConfigurationImport(content, uploadData, &response2);

                  MemFree(content);
               }
               else
               {
                  response2.setField(VID_RCC, RCC_OUT_OF_MEMORY);
               }
               fclose(file);
            }
            else
            {
               response2.setField(VID_RCC, RCC_IO_ERROR);
            }

            sendMessage(response2);

            _tremove(fileName);
         });
      if (dInfo->open())
      {
         dInfo->setUploadData(request.getFieldAsUInt32(VID_FLAGS));
         m_downloadFileMap.set(request.getId(), dInfo);
      }
      else
      {
         response.setField(VID_RCC, RCC_IO_ERROR);
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }

   sendMessage(response);
}

/**
 * Finalize configuration import after successful transfer - supports both JSON and XML formats
 */
void ClientSession::finalizeConfigurationImport(const char* content, uint32_t flags, NXCPMessage *response)
{
   // Use ImportConfigFromContent which auto-detects format (JSON vs XML)
   StringBuffer *log;
   uint32_t result = ImportConfigFromContent(content, flags, &log);

   if (result == RCC_SUCCESS)
      response->setField(VID_EXECUTION_RESULT, log->cstr());
   else
      response->setField(VID_ERROR_TEXT, log->cstr());
   response->setField(VID_RCC, result);
   delete log;
}

/**
 * Send persistent storage entries to client
 */
void ClientSession::getPersistantStorage(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
	if (m_systemAccessRights & SYSTEM_ACCESS_PERSISTENT_STORAGE)
	{
		GetPersistentStorageList(&response);
	}
	else
	{
		response.setField(VID_RCC, RCC_ACCESS_DENIED);
	}
   sendMessage(response);
}

/**
 * Set persistent storage value
 */
void ClientSession::setPstorageValue(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   wchar_t key[256];
   request.getFieldAsString(VID_PSTORAGE_KEY, key, 256);
	if (m_systemAccessRights & SYSTEM_ACCESS_PERSISTENT_STORAGE)
	{
		wchar_t *value = request.getFieldAsString(VID_PSTORAGE_VALUE);
		SharedString oldValue = GetPersistentStorageValue(key);
		SetPersistentStorageValue(key, value);
		writeAuditLogWithValues(AUDIT_SYSCFG, true, 0, oldValue.isNull() ? nullptr : oldValue.cstr(), value, 'T', L"Persistent storage entry \"%s\" set", key);
		MemFree(value);
      response.setField(VID_RCC, RCC_SUCCESS);
	}
	else
	{
		response.setField(VID_RCC, RCC_ACCESS_DENIED);
		writeAuditLog(AUDIT_SYSCFG, false, 0, L"Access denied on setting persistent storage entry \"%s\"", key);
	}

	sendMessage(response);
}

/**
 * Delete persistent storage value
 */
void ClientSession::deletePstorageValue(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   wchar_t key[256];
   request.getFieldAsString(VID_PSTORAGE_KEY, key, 256);
	if (m_systemAccessRights & SYSTEM_ACCESS_PERSISTENT_STORAGE)
	{
		SharedString oldValue = GetPersistentStorageValue(key);
		bool success = DeletePersistentStorageValue(key);
		if (success)
		   writeAuditLogWithValues(AUDIT_SYSCFG, true, 0, oldValue.cstr(), nullptr, 'T', L"Persistent storage entry \"%s\" deleted", key);
		response.setField(VID_RCC, success ? RCC_SUCCESS : RCC_INVALID_PSTORAGE_KEY);
	}
	else
	{
	   response.setField(VID_RCC, RCC_ACCESS_DENIED);
	   writeAuditLog(AUDIT_SYSCFG, false, 0, L"Access denied on deleting persistent storage entry \"%s\"", key);
	}

   sendMessage(response);
}

/**
 * Open server log
 */
void ClientSession::openServerLog(const NXCPMessage& request)
{
	NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

	TCHAR name[256];
	request.getFieldAsString(VID_LOG_NAME, name, 256);

	uint32_t rcc;
	int32_t handle = OpenLog(name, this, &rcc);
	if (handle != -1)
	{
		response.setField(VID_RCC, RCC_SUCCESS);
		response.setField(VID_LOG_HANDLE, handle);

		shared_ptr<LogHandle> log = AcquireLogHandleObject(this, handle);
		log->getColumnInfo(&response);
		log->release();
	}
	else
	{
		response.setField(VID_RCC, rcc);
	}

	sendMessage(response);
}

/**
 * Close server log
 */
void ClientSession::closeServerLog(const NXCPMessage& request)
{
	NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

	int handle = request.getFieldAsInt32(VID_LOG_HANDLE);
	response.setField(VID_RCC, CloseLog(this, handle));

	sendMessage(response);
}

/**
 * Query server log
 */
void ClientSession::queryServerLog(const NXCPMessage& request)
{
	NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

	int32_t handle = request.getFieldAsInt32(VID_LOG_HANDLE);
	shared_ptr<LogHandle> log = AcquireLogHandleObject(this, handle);
	if (log != nullptr)
	{
		auto filter = new LogFilter(request, log.get());
		if (filter->isValid())
		{
		   int64_t rowCount = 0;
		   response.setField(VID_RCC, log->query(filter, &rowCount, getUserId()) ? RCC_SUCCESS : RCC_DB_FAILURE);
		   response.setField(VID_NUM_ROWS, rowCount);
		}
		else
		{
		   delete filter;
		   response.setField(VID_RCC, RCC_INVALID_ARGUMENT);
		}
		log->release();
	}
	else
	{
		response.setField(VID_RCC, RCC_INVALID_LOG_HANDLE);
	}

	sendMessage(response);
}

/**
 * Get log data from query result
 */
void ClientSession::getServerLogQueryData(const NXCPMessage& request)
{
	NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
	Table *data = nullptr;

	int32_t handle = (int)request.getFieldAsUInt32(VID_LOG_HANDLE);
	shared_ptr<LogHandle> log = AcquireLogHandleObject(this, handle);
	if (log != nullptr)
	{
	   int64_t startRow = request.getFieldAsUInt64(VID_START_ROW);
	   int64_t numRows = request.getFieldAsUInt64(VID_NUM_ROWS);
		bool refresh = request.getFieldAsUInt16(VID_FORCE_RELOAD) ? true : false;
		data = log->getData(startRow, numRows, refresh, m_userId); // pass user id from session
		log->release();
		if (data != nullptr)
		{
			response.setField(VID_RCC, RCC_SUCCESS);
		}
		else
		{
			response.setField(VID_RCC, RCC_DB_FAILURE);
		}
	}
	else
	{
		response.setField(VID_RCC, RCC_INVALID_LOG_HANDLE);
	}

	sendMessage(response);

	if (data != nullptr)
	{
		response.setCode(CMD_LOG_DATA);
		int offset = 0;
		do
		{
			response.deleteAllFields();
			offset = data->fillMessage(&response, offset, 200);
			sendMessage(response);
		} while(offset < data->getNumRows());
		delete data;
	}
}

/**
 * Get details for server log record
 */
void ClientSession::getServerLogRecordDetails(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   int32_t handle = request.getFieldAsInt32(VID_LOG_HANDLE);
   shared_ptr<LogHandle> log = AcquireLogHandleObject(this, handle);
   if (log != nullptr)
   {
      log->getRecordDetails(request.getFieldAsInt64(VID_RECORD_ID), m_userId, &response);
      log->release();
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_LOG_HANDLE);
   }

   sendMessage(response);
}

/**
 * Get SQL query for server log
 */
void ClientSession::getServerLogQuerySql(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   int32_t handle = request.getFieldAsInt32(VID_LOG_HANDLE);
   shared_ptr<LogHandle> log = AcquireLogHandleObject(this, handle);
   if (log != nullptr)
   {
      LogFilter filter(request, log.get());
      StringBuffer sql = log->buildQuerySql(&filter, -1, 0);
      response.setField(VID_RCC, RCC_SUCCESS);
      response.setField(VID_QUERY_SQL, sql);
      log->release();
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_LOG_HANDLE);
   }

   sendMessage(response);
}

/**
 * Upload report definition package to reporting server
 */
void ClientSession::uploadReportDefinition(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   if (m_systemAccessRights & SYSTEM_ACCESS_REPORTING_SERVER)
   {
      TCHAR fileName[MAX_PATH];
      request.getFieldAsString(VID_FILE_NAME, fileName, MAX_PATH);
      const TCHAR *cleanFileName = GetCleanFileName(fileName);

      // Validate file extension
      size_t len = _tcslen(cleanFileName);
      if (len < 5 || (_tcsicmp(&cleanFileName[len - 4], L".jar") && _tcsicmp(&cleanFileName[len - 4], L".zip")))
      {
         response.setField(VID_RCC, RCC_INVALID_ARGUMENT);
         sendMessage(response);
         return;
      }

      // Create temp file path
      TCHAR tempPath[MAX_PATH];
      _sntprintf(tempPath, MAX_PATH, L"%s" DDIR_FILES FS_PATH_SEPARATOR L"_rpt_%u.tmp", g_netxmsdDataDir, request.getId());

      String originalName(cleanFileName);
      ServerDownloadFileInfo *fInfo = new ServerDownloadFileInfo(tempPath,
         [originalName] (const TCHAR *name, uint32_t uploadData, bool success) -> void
         {
            if (success)
            {
               String localPath(name);
               ThreadPoolExecute(g_mainThreadPool,
                  [localPath, originalName] () -> void
                  {
                     uint32_t rcc = StreamFileToReportingServer(localPath, originalName);
                     if (rcc != RCC_SUCCESS)
                        nxlog_debug_tag(L"reporting", 4, L"Failed to stream report definition \"%s\" to reporting server (RCC=%u)", originalName.cstr(), rcc);
                     else
                        nxlog_debug_tag(L"reporting", 4, L"Report definition \"%s\" successfully deployed to reporting server", originalName.cstr());
                     _tremove(localPath);
                  });
            }
            else
            {
               _tremove(name);
            }
         },
         request.getFieldAsTime(VID_MODIFICATION_TIME));

      if (fInfo->open())
      {
         m_downloadFileMap.set(request.getId(), fInfo);
         response.setField(VID_RCC, RCC_SUCCESS);
         writeAuditLog(AUDIT_SYSCFG, true, 0, L"Started upload of report definition \"%s\"", cleanFileName);
      }
      else
      {
         delete fInfo;
         response.setField(VID_RCC, RCC_IO_ERROR);
      }
   }
   else
   {
      writeAuditLog(AUDIT_SYSCFG, false, 0, L"Access denied on upload report definition");
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }

   sendMessage(response);
}

/**
 * Get firmware platform registry (built-in platforms and platforms of imported advisory data)
 */
void ClientSession::getFirmwarePlatforms(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   StructArray<FirmwarePlatform> platforms = GetFirmwarePlatforms();
   uint32_t fieldId = VID_ELEMENT_LIST_BASE;
   for(int i = 0; i < platforms.size(); i++, fieldId += 10)
   {
      const FirmwarePlatform *p = platforms.get(i);
      response.setField(fieldId, p->id);
      response.setField(fieldId + 1, p->vendor);
      response.setField(fieldId + 2, p->name);
      response.setField(fieldId + 3, static_cast<int16_t>(p->scheme));
      response.setField(fieldId + 4, static_cast<int16_t>(p->configDialect));
   }
   response.setField(VID_NUM_ELEMENTS, static_cast<uint32_t>(platforms.size()));
   response.setField(VID_RCC, RCC_SUCCESS);
   sendMessage(response);
}

/**
 * Forward event to Reporting Server
 */
void ClientSession::forwardToReportingServer(NXCPMessage *request)
{
   NXCPMessage *msg = nullptr;

   if (checkSystemAccessRights(SYSTEM_ACCESS_REPORTING_SERVER))
   {
      TCHAR buffer[256];
	   debugPrintf(7, _T("RS: Forwarding message %s"), NXCPMessageCodeName(request->getCode(), buffer));

      request->setField(VID_USER_ID, m_userId);
	   request->setField(VID_USER_NAME, m_loginName);
	   msg = ForwardMessageToReportingServer(request, this);
	   if (msg == nullptr)
	   {
		  msg = new NXCPMessage();
		  msg->setCode(CMD_REQUEST_COMPLETED);
		  msg->setId(request->getId());
		  msg->setField(VID_RCC, RCC_COMM_FAILURE);
	   }
   }
   else
   {
	   writeAuditLog(AUDIT_SECURITY, false, 0, _T("Reporting server access denied"));
	   msg = new NXCPMessage();
	   msg->setCode(CMD_REQUEST_COMPLETED);
	   msg->setId(request->getId());
	   msg->setField(VID_RCC, RCC_ACCESS_DENIED);
   }

   sendMessage(msg);
   delete msg;
}

/**
 * List all possible Schedule ID's
 */
void ClientSession::getSchedulerTaskHandlers(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   GetSchedulerTaskHandlers(&response, m_systemAccessRights);
   response.setField(VID_RCC, RCC_SUCCESS);
   sendMessage(response);
}

/**
 * List all existing schedules
 */
void ClientSession::getScheduledTasks(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   GetScheduledTasks(&response, m_userId, m_systemAccessRights);
   response.setField(VID_RCC, RCC_SUCCESS);
   sendMessage(response);
}

/**
 * Build scheduled task description for audit log from task handler ID and object ID
 */
static StringBuffer ScheduledTaskAuditDescription(const wchar_t *taskHandlerId, uint32_t objectId)
{
   StringBuffer description(L"with handler ");
   description.append(CHECK_NULL_EX(taskHandlerId));
   if (objectId != 0)
   {
      shared_ptr<NetObj> object = FindObjectById(objectId);
      description.append(L" for object ");
      description.append((object != nullptr) ? object->getName() : L"<unknown>");
      description.append(L" [");
      description.append(objectId);
      description.append(L"]");
   }
   return description;
}

/**
 * Build scheduled task description for audit log from create/update request
 */
static StringBuffer ScheduledTaskAuditDescription(const NXCPMessage& request)
{
   wchar_t taskHandlerId[256];
   request.getFieldAsString(VID_TASK_HANDLER, taskHandlerId, 256);
   StringBuffer description = ScheduledTaskAuditDescription(taskHandlerId, request.getFieldAsUInt32(VID_OBJECT_ID));
   if (request.isFieldExist(VID_SCHEDULE))
   {
      description.append(L" (schedule \"");
      description.appendPreallocated(request.getFieldAsString(VID_SCHEDULE));
      description.append(L"\")");
   }
   else
   {
      wchar_t timeText[64];
      description.append(L" (execution time ");
      description.append(FormatTimestamp(request.getFieldAsTime(VID_EXECUTION_TIME), timeText));
      description.append(L")");
   }
   return description;
}

/**
 * Add new schedule
 */
void ClientSession::addScheduledTask(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   uint32_t result = CreateScheduledTaskFromMsg(request, m_userId, m_systemAccessRights);
   if (result == RCC_SUCCESS)
      writeAuditLog(AUDIT_SYSCFG, true, request.getFieldAsUInt32(VID_OBJECT_ID), L"Created scheduled task %s", ScheduledTaskAuditDescription(request).cstr());
   else if (result == RCC_ACCESS_DENIED)
      writeAuditLog(AUDIT_SYSCFG, false, request.getFieldAsUInt32(VID_OBJECT_ID), L"Access denied on creating scheduled task %s", ScheduledTaskAuditDescription(request).cstr());
   response.setField(VID_RCC, result);
   sendMessage(response);
}

/**
 * Update existing schedule
 */
void ClientSession::updateScheduledTask(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   uint32_t result = UpdateScheduledTaskFromMsg(request, m_userId, m_systemAccessRights);
   if (result == RCC_SUCCESS)
      writeAuditLog(AUDIT_SYSCFG, true, request.getFieldAsUInt32(VID_OBJECT_ID), L"Updated scheduled task [" UINT64_FMT L"] %s",
            request.getFieldAsUInt64(VID_SCHEDULED_TASK_ID), ScheduledTaskAuditDescription(request).cstr());
   else if (result == RCC_ACCESS_DENIED)
      writeAuditLog(AUDIT_SYSCFG, false, request.getFieldAsUInt32(VID_OBJECT_ID), L"Access denied on updating scheduled task [" UINT64_FMT L"] %s",
            request.getFieldAsUInt64(VID_SCHEDULED_TASK_ID), ScheduledTaskAuditDescription(request).cstr());
   response.setField(VID_RCC, result);
   sendMessage(response);
}

/**
 * Remove/delete schedule
 */
void ClientSession::removeScheduledTask(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   uint64_t taskId = request.getFieldAsUInt64(VID_SCHEDULED_TASK_ID);
   SharedString taskHandlerId;
   uint32_t objectId = 0;
   uint32_t result = DeleteScheduledTask(taskId, m_userId, m_systemAccessRights, &taskHandlerId, &objectId);
   if (result == RCC_SUCCESS)
      writeAuditLog(AUDIT_SYSCFG, true, objectId, L"Deleted scheduled task [" UINT64_FMT L"] %s", taskId, ScheduledTaskAuditDescription(taskHandlerId, objectId).cstr());
   else if (result == RCC_ACCESS_DENIED)
      writeAuditLog(AUDIT_SYSCFG, false, objectId, L"Access denied on deleting scheduled task [" UINT64_FMT L"] %s", taskId, ScheduledTaskAuditDescription(taskHandlerId, objectId).cstr());
   response.setField(VID_RCC, result);
   sendMessage(response);
}

/**
 * Filter by report ID for schedule task enumeration
 */
static bool ReportingScheduledTaskFilter(const ScheduledTask *task, void *context)
{
   if (_tcscmp(task->getTaskHandlerId(), EXECUTE_REPORT_TASK_ID))
      return false;

   String data = task->getPersistentData();
   ssize_t indexStart = data.find(_T("<reportId>"));
   if (indexStart == String::npos)
      return false;

   ssize_t indexEnd = data.find(_T("</reportId>"), indexStart + 10);
   if (indexEnd == String::npos)
      return false;

   uuid reportId = uuid::parse(data.substring(indexStart + 10, indexEnd - indexStart - 10));
   return reportId.equals(*static_cast<uuid*>(context));
}

/**
 *
 * Get list of scheduled executions for given report
 */
void ClientSession::getScheduledReportingTasks(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   uuid reportId = request.getFieldAsGUID(VID_REPORT_DEFINITION);
   GetScheduledTasks(&response, m_userId, m_systemAccessRights, ReportingScheduledTaskFilter, &reportId);
   response.setField(VID_RCC, RCC_SUCCESS);
   sendMessage(response);
}

/**
 * Get configured network credentials
 */
void ClientSession::getNetworkCredentials(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   if (request.isFieldExist(VID_ZONE_UIN)) // specific zone
   {
      int32_t zoneUIN = request.getFieldAsInt32(VID_ZONE_UIN);
      shared_ptr<Zone> zone;
      if (zoneUIN != ALL_ZONES)
         zone = FindZoneByUIN(zoneUIN);
      if ((zoneUIN == ALL_ZONES) || (zone != nullptr))
      {
         // Credentials can be read only by users who can change them; well known ports are not secret
         uint64_t requiredAccess = (request.getCode() == CMD_GET_WELL_KNOWN_PORT_LIST) ? OBJECT_ACCESS_READ : OBJECT_ACCESS_MODIFY;
         if (((zoneUIN == ALL_ZONES) && (m_systemAccessRights & SYSTEM_ACCESS_SERVER_CONFIG)) ||
             ((zone != nullptr) && zone->checkAccessRights(m_userId, requiredAccess)))
         {
            TCHAR tag[16];
            switch(request.getCode())
            {
               case CMD_GET_COMMUNITY_LIST:
                  ZoneCommunityListToMessage(zoneUIN, &response);
                  break;
               case CMD_GET_USM_CREDENTIALS:
                  ZoneUsmCredentialsListToMessage(zoneUIN, &response);
                  break;
               case CMD_GET_WELL_KNOWN_PORT_LIST:
                  request.getFieldAsString(VID_TAG, tag, 16);
                  ZoneWellKnownPortListToMessage(tag, zoneUIN, &response);
                  break;
               case CMD_GET_SHARED_SECRET_LIST:
                  ZoneAgentSecretListToMessage(zoneUIN, &response);
                  break;
               case CMD_GET_SSH_CREDENTIALS:
                  ZoneSSHCredentialsListToMessage(zoneUIN, &response);
                  break;
            }
         }
         else
         {
            response.setField(VID_RCC, RCC_ACCESS_DENIED);
            if (zone != nullptr)
               writeAuditLog(AUDIT_OBJECTS, false, zone->getId(), L"Access denied on reading network credentials of zone %s", zone->getName());
         }
      }
      else
      {
         response.setField(VID_RCC, RCC_INVALID_ZONE_ID);
      }
   }
   else  // All zones
   {
      if (m_systemAccessRights & SYSTEM_ACCESS_SERVER_CONFIG)
      {
         TCHAR tag[16];
         switch (request.getCode())
         {
            case CMD_GET_SHARED_SECRET_LIST:
               FullAgentSecretListToMessage(m_userId, &response);
               break;
            case CMD_GET_SSH_CREDENTIALS:
               FullSSHCredentialsListToMessage(m_userId, &response);
               break;
            case CMD_GET_COMMUNITY_LIST:
               FullCommunityListToMessage(m_userId, &response);
               break;
            case CMD_GET_USM_CREDENTIALS:
               FullUsmCredentialsListToMessage(m_userId, &response);
               break;
            case CMD_GET_WELL_KNOWN_PORT_LIST:
               request.getFieldAsString(VID_TAG, tag, 16);
               FullWellKnownPortListToMessage(tag, m_userId, &response);
               break;
         }
      }
      else
      {
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
      }
   }

   sendMessage(response);
}

/**
 * Update SNMP community list
 */
void ClientSession::updateCommunityList(const NXCPMessage& request)
{
   int32_t zoneUIN = request.getFieldAsInt32(VID_ZONE_UIN);
   shared_ptr<Zone> zone;
   if (zoneUIN != ALL_ZONES)
      zone = FindZoneByUIN(zoneUIN);

   uint32_t rcc;
   if ((zoneUIN == ALL_ZONES) || (zone != nullptr))
   {
      if (((zoneUIN == ALL_ZONES) && (m_systemAccessRights & SYSTEM_ACCESS_SERVER_CONFIG)) ||
          ((zone != nullptr) && zone->checkAccessRights(m_userId, OBJECT_ACCESS_MODIFY)))
      {
         rcc = UpdateCommunityList(request, zoneUIN);
         if (rcc == RCC_SUCCESS)
            writeAuditLog(AUDIT_SYSCFG, true, (zone != nullptr) ? zone->getId() : 0, L"Updated list of well-known SNMP community strings");
      }
      else
      {
         writeAuditLog(AUDIT_SYSCFG, false, (zone != nullptr) ? zone->getId() : 0, L"Access denied on updating list of well-known SNMP community strings");
         rcc = RCC_ACCESS_DENIED;
      }
   }
   else
   {
      rcc = RCC_INVALID_ZONE_ID;
   }

   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   response.setField(VID_RCC, rcc);
   sendMessage(response);
}

/**
 * Update SNMP v3 USM credentials
 */
void ClientSession::updateUsmCredentials(const NXCPMessage& request)
{
   int32_t zoneUIN = request.getFieldAsInt32(VID_ZONE_UIN);
   shared_ptr<Zone> zone;
   if (zoneUIN != ALL_ZONES)
      zone = FindZoneByUIN(zoneUIN);

   uint32_t rcc;
   if ((zoneUIN == ALL_ZONES) || (zone != nullptr))
   {
      if (((zoneUIN == ALL_ZONES) && (m_systemAccessRights & SYSTEM_ACCESS_SERVER_CONFIG)) ||
          ((zone != nullptr) && zone->checkAccessRights(m_userId, OBJECT_ACCESS_MODIFY)))
      {
         rcc = UpdateUsmCredentialsList(request, zoneUIN);
         if (rcc == RCC_SUCCESS)
            writeAuditLog(AUDIT_SYSCFG, true, (zone != nullptr) ? zone->getId() : 0, L"Updated list of well-known SNMPv3 USM credentials");
      }
      else
      {
         writeAuditLog(AUDIT_SYSCFG, false, (zone != nullptr) ? zone->getId() : 0, L"Access denied on updating list of well-known SNMPv3 USM credentials");
         rcc = RCC_ACCESS_DENIED;
      }
   }
   else
   {
      rcc = RCC_INVALID_ZONE_ID;
   }

   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   response.setField(VID_RCC, rcc);
   sendMessage(response);
}

/**
 * Update shared secret list
 */
void ClientSession::updateSharedSecretList(const NXCPMessage& request)
{
   int32_t zoneUIN = request.getFieldAsInt32(VID_ZONE_UIN);
   shared_ptr<Zone> zone;
   if (zoneUIN != ALL_ZONES)
      zone = FindZoneByUIN(zoneUIN);

   uint32_t rcc;
   if ((zoneUIN == ALL_ZONES) || (zone != nullptr))
   {
      if (((zoneUIN == ALL_ZONES) && (m_systemAccessRights & SYSTEM_ACCESS_SERVER_CONFIG)) ||
          ((zone != nullptr) && zone->checkAccessRights(m_userId, OBJECT_ACCESS_MODIFY)))
      {
         rcc = UpdateAgentSecretList(request, zoneUIN);
         if (rcc == RCC_SUCCESS)
            writeAuditLog(AUDIT_SYSCFG, true, (zone != nullptr) ? zone->getId() : 0, L"Updated list of well-known agent shared secrets");
      }
      else
      {
         writeAuditLog(AUDIT_SYSCFG, false, (zone != nullptr) ? zone->getId() : 0, L"Access denied on updating list of well-known agent shared secrets");
         rcc = RCC_ACCESS_DENIED;
      }
   }
   else
   {
      rcc = RCC_INVALID_ZONE_ID;
   }

   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   response.setField(VID_RCC, rcc);
   sendMessage(response);
}

/**
 * Update list of well-known SSH credentials. Existing list will be replaced by provided one.
 *
 * Called by:
 * CMD_UPDATE_SSH_CREDENTIALS
 *
 * Expected input parameters:
 * VID_ZONE_UIN            Zone UIN (unique identification number)
 * VID_NUM_RECORDS         Number of SSH credentials
 * VID_ELEMENT_LIST_BASE   Base element of SSH credentials list
 *
 * Return values:
 * VID_RCC                          Request completion code
 */
void ClientSession::updateSshCredentials(const NXCPMessage& request)
{
   int32_t zoneUIN = request.getFieldAsInt32(VID_ZONE_UIN);
   shared_ptr<Zone> zone;
   if (zoneUIN != ALL_ZONES)
      zone = FindZoneByUIN(zoneUIN);

   uint32_t rcc;
   if ((zoneUIN == ALL_ZONES) || (zone != nullptr))
   {
      if (((zoneUIN == ALL_ZONES) && (m_systemAccessRights & SYSTEM_ACCESS_SERVER_CONFIG)) ||
          ((zone != nullptr) && zone->checkAccessRights(m_userId, OBJECT_ACCESS_MODIFY)))
      {
         rcc = UpdateSSHCredentials(request, zoneUIN);
         if (rcc == RCC_SUCCESS)
            writeAuditLog(AUDIT_SYSCFG, true, (zone != nullptr) ? zone->getId() : 0, L"Updated list of well-known SSH credentials");
      }
      else
      {
         writeAuditLog(AUDIT_SYSCFG, false, (zone != nullptr) ? zone->getId() : 0, L"Access denied on updating list of well-known SSH credentials");
         rcc = RCC_ACCESS_DENIED;
      }
   }
   else
   {
      rcc = RCC_INVALID_ZONE_ID;
   }

   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   response.setField(VID_RCC, rcc);
   sendMessage(response);
}

/**
 * Update SNMP port list
 */
void ClientSession::updateWellKnownPortList(const NXCPMessage& request)
{
   int32_t zoneUIN = request.getFieldAsInt32(VID_ZONE_UIN);
   shared_ptr<Zone> zone;
   if (zoneUIN != ALL_ZONES)
      zone = FindZoneByUIN(zoneUIN);

   uint32_t rcc;
   if ((zoneUIN == ALL_ZONES) || (zone != nullptr))
   {
      if (((zoneUIN == ALL_ZONES) && (m_systemAccessRights & SYSTEM_ACCESS_SERVER_CONFIG)) ||
          ((zone != nullptr) && zone->checkAccessRights(m_userId, OBJECT_ACCESS_MODIFY)))
      {
         TCHAR tag[16];
         request.getFieldAsString(VID_TAG, tag, 16);
         rcc = UpdateWellKnownPortList(request, tag, zoneUIN);
         if (rcc == RCC_SUCCESS)
            writeAuditLog(AUDIT_SYSCFG, true, (zone != nullptr) ? zone->getId() : 0, L"Updated list of well-known ports");
      }
      else
      {
         writeAuditLog(AUDIT_SYSCFG, false, (zone != nullptr) ? zone->getId() : 0, L"Access denied on updating list of well-known ports");
         rcc = RCC_ACCESS_DENIED;
      }
   }
   else
   {
      rcc = RCC_INVALID_ZONE_ID;
   }

   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   response.setField(VID_RCC, rcc);
   sendMessage(response);
}

/**
 * Get SSH key list
 */
void ClientSession::getSshKeys(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   FillMessageWithSshKeys(&response, request.getFieldAsBoolean(VID_INCLUDE_PUBLIC_KEY));
   response.setField(VID_RCC, RCC_SUCCESS);
   sendMessage(response);
}

/**
 * Delete ssh key data
 */
void ClientSession::deleteSshKey(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   uint32_t keyId = request.getFieldAsInt32(VID_SSH_KEY_ID);
   if (m_systemAccessRights & SYSTEM_ACCESS_SSH_KEY_CONFIGURATION)
   {
      SharedObjectArray<NetObj> *references = nullptr;
      uint32_t rcc = DeleteSshKey(keyId, request.getFieldAsBoolean(VID_FORCE_DELETE), &references);
      response.setField(VID_RCC, rcc);
      if (rcc == RCC_SUCCESS)
      {
         writeAuditLog(AUDIT_SYSCFG, true, 0, L"SSH key [%u] deleted", keyId);
      }
      else if ((rcc == RCC_SSH_KEY_IN_USE) && (references != nullptr))
      {
         IntegerArray<uint32_t> ids;
         for (int i = 0; i < references->size(); i ++)
            ids.add(references->get(i)->getId());
         response.setFieldFromInt32Array(VID_OBJECT_LIST, ids);
      }
      delete references;
   }
   else
   {
      writeAuditLog(AUDIT_SYSCFG, false, 0, L"Access denied on delete SSH key [%u]", keyId);
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }
   sendMessage(response);
}

/**
 * Update or create ssh key data entry
 */
void ClientSession::updateSshKey(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   if (m_systemAccessRights & SYSTEM_ACCESS_SSH_KEY_CONFIGURATION)
   {
      uint32_t keyId = 0;
      uint32_t rcc = CreateOrEditSshKey(request, &keyId);
      response.setField(VID_RCC, rcc);
      if (rcc == RCC_SUCCESS)
      {
         writeAuditLog(AUDIT_SYSCFG, true, 0, (request.getFieldAsUInt32(VID_SSH_KEY_ID) == 0) ? L"SSH key [%u] created" : L"SSH key [%u] updated", keyId);
      }
   }
   else
   {
      writeAuditLog(AUDIT_SYSCFG, false, 0, L"Access denied on update SSH key");
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }
   sendMessage(response);
}

/**
 * Generate new SSH key
 */
void ClientSession::generateSshKey(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   if (m_systemAccessRights & SYSTEM_ACCESS_SSH_KEY_CONFIGURATION)
   {
      String name = request.getFieldAsSharedString(VID_NAME);
      uint32_t keyId = 0;
      uint32_t rcc = GenerateSshKey(name, &keyId);
      response.setField(VID_RCC, rcc);
      if (rcc == RCC_SUCCESS)
      {
         writeAuditLog(AUDIT_SYSCFG, true, 0, L"SSH key [%u] created", keyId);
      }
   }
   else
   {
      writeAuditLog(AUDIT_SYSCFG, false, 0, L"Access denied on generate SSH key");
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }
   sendMessage(response);
}

/**
 * Compile mib files
 */
void ClientSession::compileMibs(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   if (checkSystemAccessRights(SYSTEM_ACCESS_MANAGE_SERVER_FILES))
   {
      uint32_t result = CompileMibFiles(this, request.getId());
      if (result == RCC_SUCCESS)
      {
         writeAuditLog(AUDIT_SYSCFG, true, 0, L"MIB compilation started");
      }
      else
      {
         response.setField(VID_RCC, result);
         sendMessage(response);
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
      writeAuditLog(AUDIT_SYSCFG, false, 0, L"Access denied on compiling MIB files");
      sendMessage(response);
   }
}

/**
 * Get names of available cloud connectors
 *
 * Called by:
 * CMD_GET_CLOUD_CONNECTOR_NAMES
 */
void ClientSession::getCloudConnectorNames(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   GetCloudConnectorNames().fillMessage(&response, VID_ELEMENT_LIST_BASE, VID_NUM_ELEMENTS);
   response.setField(VID_RCC, RCC_SUCCESS);
   sendMessage(response);
}
