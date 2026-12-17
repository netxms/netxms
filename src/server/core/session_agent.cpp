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
** File: session_agent.cpp
**
**/

#include "nxcore.h"
#include <atomic>
#include <nxbacnet.h>
#include <nxcore_websvc.h>
#include <nxcore_discovery.h>
#include <nxcore_agent_tunnel.h>

#define DEBUG_TAG _T("client.session")

/**
 * Query specific parameter from node
 */
void ClientSession::queryMetric(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   // Find node object
   shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID));
   if (object != nullptr)
   {
      if (object->isDataCollectionTarget())
      {
         TCHAR value[256], name[MAX_PARAM_NAME];
         request.getFieldAsString(VID_NAME, name, MAX_PARAM_NAME);
         uint32_t rcc = static_cast<DataCollectionTarget&>(*object).getMetricForClient(request.getFieldAsUInt16(VID_DCI_SOURCE_TYPE), m_userId, name, value, 256);
         response.setField(VID_RCC, rcc);
         if (rcc == RCC_SUCCESS)
            response.setField(VID_VALUE, value);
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
 * Query specific list from data collection target
 */
void ClientSession::queryList(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID));
   if (object != nullptr)
   {
      if (object->isDataCollectionTarget())
      {
         wchar_t name[MAX_PARAM_NAME];
         request.getFieldAsString(VID_NAME, name, MAX_PARAM_NAME);
         StringList *value = nullptr;
         uint32_t rcc = static_cast<DataCollectionTarget&>(*object).getListForClient(request.getFieldAsUInt16(VID_DCI_SOURCE_TYPE), m_userId, name, &value);
         response.setField(VID_RCC, rcc);
         if (rcc == RCC_SUCCESS)
            value->fillMessage(&response, VID_STRING_LIST_BASE, VID_STRING_COUNT);
         delete value;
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
 * Query specific table from node
 */
void ClientSession::queryTable(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   // Find node object
   shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID));
   if (object != nullptr)
   {
      if (object->isDataCollectionTarget())
      {
         TCHAR name[MAX_PARAM_NAME];
         request.getFieldAsString(VID_NAME, name, MAX_PARAM_NAME);

         shared_ptr<Table> table;
         uint32_t rcc = static_cast<DataCollectionTarget&>(*object).getTableForClient(request.getFieldAsUInt16(VID_DCI_SOURCE_TYPE), m_userId, name, &table);
         response.setField(VID_RCC, rcc);
         if (rcc == RCC_SUCCESS)
         {
            table->fillMessage(&response, 0, -1);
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
 * Get list of parameters supported by given node
 */
void ClientSession::getParametersList(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID));
   if (object != nullptr)
   {
      if (object->checkAccessRights(m_userId, OBJECT_ACCESS_READ))
      {
         int origin = request.isFieldExist(VID_DCI_SOURCE_TYPE) ? request.getFieldAsInt16(VID_DCI_SOURCE_TYPE) : DS_NATIVE_AGENT;
         uint16_t flags = request.getFieldAsUInt16(VID_FLAGS);
         shared_ptr<Node> node;
         switch(GetMetricListSource(*object, &node))
         {
            case MetricListSource::NODE:
               response.setField(VID_RCC, RCC_SUCCESS);
               if (node != nullptr)
                  node->writeParamListToMessage(&response, origin, flags);
               break;
            case MetricListSource::ALL_NODES:
               response.setField(VID_RCC, RCC_SUCCESS);
               WriteFullParamListToMessage(&response, origin, flags);
               break;
            default:
               response.setField(VID_RCC, RCC_INCOMPATIBLE_OPERATION);
               break;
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
 * Get list of supported lists for given node
 */
void ClientSession::getListsList(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID));
   if (object != nullptr)
   {
      if (object->checkAccessRights(m_userId, OBJECT_ACCESS_READ))
      {
         shared_ptr<Node> node;
         switch(GetMetricListSource(*object, &node))
         {
            case MetricListSource::NODE:
               response.setField(VID_RCC, RCC_SUCCESS);
               if (node != nullptr)
                  node->writeListListToMessage(&response);
               break;
            case MetricListSource::ALL_NODES:
               response.setField(VID_RCC, RCC_SUCCESS);
               WriteFullListListToMessage(&response);
               break;
            default:
               response.setField(VID_RCC, RCC_INCOMPATIBLE_OPERATION);
               break;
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
 * Get agent's configuration (master file or effective configuration). Cached copy is returned
 * with VID_READ_ONLY set and VID_TIMESTAMP holding cache time when agent is not reachable.
 */
void ClientSession::readAgentConfiguration(const NXCPMessage& request, AgentConfigType type)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   // Get object id and check prerequisites
   shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID));
   if (object != nullptr)
   {
      if (object->getObjectClass() == OBJECT_NODE)
      {
         if (object->checkAccessRights(m_userId, OBJECT_ACCESS_READ_AGENT))
         {
            char *content;
            time_t cacheTime;
            uint32_t rcc = static_cast<Node&>(*object).readAgentConfiguration(type, &content, &cacheTime);
            switch(rcc)
            {
               case ERR_SUCCESS:
                  response.setField(VID_RCC, RCC_SUCCESS);
                  response.setFieldFromUtf8String(VID_CONFIG_FILE, content);
                  response.setField(VID_READ_ONLY, cacheTime != 0);
                  if (cacheTime != 0)
                     response.setFieldFromTime(VID_TIMESTAMP, cacheTime);
                  MemFree(content);
                  break;
               case ERR_ACCESS_DENIED:
                  response.setField(VID_RCC, RCC_ACCESS_DENIED);
                  break;
               case ERR_UNKNOWN_COMMAND:   // agent too old to support requested configuration type
                  response.setField(VID_RCC, RCC_NOT_IMPLEMENTED);
                  break;
               default:
                  response.setField(VID_RCC, RCC_COMM_FAILURE);
                  break;
            }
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
 * Write agent's configuration file
 */
void ClientSession::writeAgentConfigFile(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   // Get object id and check prerequisites
   shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID));
   if (object != nullptr)
   {
      if (object->getObjectClass() == OBJECT_NODE)
      {
         char *content = request.getFieldAsUtf8String(VID_CONFIG_FILE);
         if (content == nullptr)
         {
            response.setField(VID_RCC, RCC_INVALID_ARGUMENT);
         }
         else if (object->checkAccessRights(m_userId, OBJECT_ACCESS_CONFIGURE_AGENT))
         {
            shared_ptr<AgentConnectionEx> pConn = static_cast<Node&>(*object).createAgentConnection();
            if (pConn != nullptr)
            {
               uint32_t agentRCC = pConn->writeConfigFile(content);
               if (agentRCC == ERR_SUCCESS)
               {
                  wchar_t *wcontent = WideStringFromUTF8String(content);
                  writeAuditLogWithValues(AUDIT_SYSCFG, true, object->getId(), nullptr, wcontent, 'T', _T("New agent configuration file successfully uploaded to \"%s\""), object->getName());
                  MemFree(wcontent);
                  static_cast<Node&>(*object).updateAgentConfigCache(AgentConfigType::MASTER_FILE, content);
               }

               if ((request.getFieldAsUInt16(VID_APPLY_FLAG) != 0) && (agentRCC == ERR_SUCCESS))
               {
                  StringList list;
                  agentRCC = pConn->executeCommand(_T("Agent.Restart"), list);
                  writeAuditLog(AUDIT_SYSCFG, true, object->getId(), _T("Agent on \"%s\" restarted"), object->getName());
               }

               switch(agentRCC)
               {
                  case ERR_SUCCESS:
                     response.setField(VID_RCC, RCC_SUCCESS);
                     break;
                  case ERR_ACCESS_DENIED:
                     response.setField(VID_RCC, RCC_ACCESS_DENIED);
                     break;
                  case ERR_IO_FAILURE:
                     response.setField(VID_RCC, RCC_IO_ERROR);
                     break;
                  case ERR_MALFORMED_COMMAND:
                     response.setField(VID_RCC, RCC_INTERNAL_ERROR);
                     break;
                  default:
                     response.setField(VID_RCC, RCC_COMM_FAILURE);
                     break;
               }
            }
            else
            {
               response.setField(VID_RCC, RCC_COMM_FAILURE);
            }
         }
         else
         {
            wchar_t *wcontent = WideStringFromUTF8String(content);
            writeAuditLogWithValues(AUDIT_SYSCFG, false, object->getId(), nullptr, wcontent, 'T', _T("Access denied on uploading agent configuration file to \"%s\""), object->getName());
            MemFree(wcontent);
            response.setField(VID_RCC, RCC_ACCESS_DENIED);
         }
         MemFree(content);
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
 * Action execution data
 */
class ActionExecutionData
{
public:
   ClientSession *m_session;
   NXCPMessage m_msg;
   bool m_streamStarted;

   ActionExecutionData(ClientSession *session, uint32_t requestId) : m_msg(CMD_COMMAND_OUTPUT, requestId)
   {
      m_session = session;
      m_streamStarted = false;
   }

   /**
    * Send end of output marker with command execution result
    */
   void sendEndOfOutputMarker(uint32_t agentErrorCode)
   {
      NXCPMessage msg(CMD_COMMAND_OUTPUT, m_msg.getId());
      msg.setEndOfSequence();
      msg.setField(VID_RCC, AgentErrorToRCC(agentErrorCode));
      m_session->sendMessage(msg);
   }
};

/**
 * Action execution callback. End of output marker is not sent here, but by caller after execution
 * completes, so that actual execution result can be reported to client.
 */
static void ActionExecuteCallback(ActionCallbackEvent e, const void *text, void *arg)
{
   ActionExecutionData *data = static_cast<ActionExecutionData*>(arg);
   switch(e)
   {
      case ACE_CONNECTED:
         data->m_streamStarted = true;
         data->m_msg.setCode(CMD_REQUEST_COMPLETED);
         data->m_msg.setField(VID_RCC, RCC_SUCCESS);
         break;
      case ACE_DISCONNECTED:
         return;
      case ACE_DATA:
         data->m_msg.deleteAllFields();
         data->m_msg.setCode(CMD_COMMAND_OUTPUT);
         data->m_msg.setFieldFromUtf8String(VID_MESSAGE, static_cast<const char*>(text));
         break;
   }
   data->m_session->sendMessage(data->m_msg);
}

/**
 * Execute action on agent
 */
void ClientSession::executeAction(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   // Get object id and check prerequisites
   shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID));
   if (object != nullptr)
   {
      if (object->getObjectClass() == OBJECT_NODE)
      {
         TCHAR action[MAX_PARAM_NAME];
         TCHAR originalActionString[MAX_PARAM_NAME];
         request.getFieldAsString(VID_ACTION_NAME, action, MAX_PARAM_NAME);
         _tcsncpy(originalActionString, action, MAX_PARAM_NAME);
         bool expandString = request.getFieldAsBoolean(VID_EXPAND_STRING);

         if (object->checkAccessRights(m_userId, OBJECT_ACCESS_CONTROL))
         {
            shared_ptr<AgentConnectionEx> pConn = static_cast<Node&>(*object).createAgentConnection();
            if (pConn != nullptr)
            {
               StringList list;
               StringMap inputFields;
               Alarm *alarm = nullptr;
               if (expandString)
               {
                  inputFields.addAllFromMessage(request, VID_INPUT_FIELD_BASE, VID_INPUT_FIELD_COUNT);
                  alarm = FindAlarmById(request.getFieldAsUInt32(VID_ALARM_ID));
                  if ((alarm != nullptr) && !alarm->checkContextAccess(*object, this))
                  {
                     response.setField(VID_RCC, RCC_ACCESS_DENIED);
                     sendMessage(response);
                     delete alarm;
                     return;
                  }
                  list = SplitCommandLine(object->expandText(action, alarm, nullptr, shared_ptr<DCObjectInfo>(), m_loginName, nullptr, nullptr, &inputFields, nullptr));
                  _tcslcpy(action, list.get(0), MAX_PARAM_NAME);
                  list.remove(0);
               }
               else
               {
                  int argc = request.getFieldAsInt16(VID_NUM_ARGS);
                  if (argc > 64)
                  {
                     debugPrintf(4, _T("executeAction: too many arguments (%d)"), argc);
                     argc = 64;
                  }

                  uint32_t fieldId = VID_ACTION_ARG_BASE;
                  for(int i = 0; i < argc; i++)
                     list.addPreallocated(request.getFieldAsString(fieldId++));
               }

               uint32_t rcc;
               bool withOutput = request.getFieldAsBoolean(VID_RECEIVE_OUTPUT);
               if (withOutput)
               {
                  ActionExecutionData data(this, request.getId());
                  rcc = pConn->executeCommand(action, list, true, ActionExecuteCallback, &data, true);
                  if (data.m_streamStarted)
                     data.sendEndOfOutputMarker(rcc);
               }
               else
               {
                  rcc = pConn->executeCommand(action, list);
               }
               debugPrintf(4, _T("executeAction: rcc=%d"), rcc);

               if (expandString && (request.getFieldAsInt32(VID_NUM_MASKED_FIELDS) > 0))
               {
                  StringList maskedFields(request, VID_MASKED_FIELD_LIST_BASE, VID_NUM_MASKED_FIELDS);
                  for (int i = 0; i < maskedFields.size(); i++)
                  {
                     inputFields.set(maskedFields.get(i), _T("******"));
                  }
                  list = SplitCommandLine(object->expandText(originalActionString, alarm, nullptr, shared_ptr<DCObjectInfo>(), m_loginName, nullptr, nullptr, &inputFields, nullptr));
                  list.remove(0);
               }

               StringBuffer argsSuffix;
               StringBuffer joinedArgs;
               joinedArgs.appendPreallocated(list.join(_T(", ")));
               if (joinedArgs.length() > 0)
               {
                  argsSuffix.append(_T(", with arguments: "));
                  argsSuffix.append(joinedArgs);
               }
               // inputFields was already overwritten with ****** for masked entries above (when expandString is set),
               // so we don't need to pass a separate masked-fields list to BuildAuditInputFieldsString here.
               String inputFieldsLog = BuildAuditInputFieldsString(inputFields, nullptr);

               switch(rcc)
               {
                  case ERR_SUCCESS:
                     response.setField(VID_RCC, RCC_SUCCESS);
                     writeAuditLog(AUDIT_OBJECTS, true, object->getId(), _T("Executed agent action %s%s%s"),
                           action, argsSuffix.cstr(), inputFieldsLog.cstr());
                     break;
                  case ERR_EXEC_TIMEOUT:   // Action was started, but terminated by agent before completion
                     response.setField(VID_RCC, RCC_EXEC_TIMEOUT);
                     writeAuditLog(AUDIT_OBJECTS, true, object->getId(), _T("Executed agent action %s%s%s (terminated after exceeding execution time limit)"),
                           action, argsSuffix.cstr(), inputFieldsLog.cstr());
                     break;
                  case ERR_ACCESS_DENIED:
                     response.setField(VID_RCC, RCC_ACCESS_DENIED);
                     break;
                  case ERR_IO_FAILURE:
                     response.setField(VID_RCC, RCC_IO_ERROR);
                     break;
                  case ERR_EXEC_FAILED:
                     response.setField(VID_RCC, RCC_EXEC_FAILED);
                     break;
                  default:
                     response.setField(VID_RCC, RCC_COMM_FAILURE);
                     break;
               }
               delete alarm;
            }
            else
            {
               response.setField(VID_RCC, RCC_COMM_FAILURE);
            }
         }
         else
         {
            response.setField(VID_RCC, RCC_ACCESS_DENIED);
            writeAuditLog(AUDIT_OBJECTS, false, object->getId(), _T("Access denied on executing agent action %s"), action);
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
 * SNMP walker thread's startup parameters
 */
struct SNMP_WalkerThreadArgs
{
   ClientSession *session;
   uint32_t requestId;
   shared_ptr<Node> node;
   TCHAR *baseOID;
   SharedString snmpAgentName;

   SNMP_WalkerThreadArgs(ClientSession *_session, uint32_t _requestId, const shared_ptr<Node>& _node) : node(_node)
   {
      session = _session;
      requestId = _requestId;
      baseOID = nullptr;
   }

   ~SNMP_WalkerThreadArgs()
   {
      session->decRefCount();
      MemFree(baseOID);
   }
};

/**
 * Arguments for SnmpEnumerate callback
 */
struct SNMP_WalkerContext
{
   NXCPMessage *msg;
   uint32_t fieldId;
   uint32_t varbindCount;
   ClientSession *session;
};

/**
 * SNMP walker enumeration callback
 */
static uint32_t WalkerCallback(SNMP_Variable *var, SNMP_Transport *transport, SNMP_WalkerContext *context)
{
   NXCPMessage *msg = context->msg;
   TCHAR buffer[4096];
	bool convertToHex = false;

   msg->setField(context->fieldId++, var->getName().toString(buffer, 4096));
   var->getValueAsPrintableString(buffer, 4096, &convertToHex);
   msg->setField(context->fieldId++, var->getType());
   msg->setField(context->fieldId++, buffer);
   msg->setField(context->fieldId++, var->getValue(), var->getValueLength());
   context->varbindCount++;
   if (context->varbindCount == 50)
   {
      msg->setField(VID_NUM_VARIABLES, context->varbindCount);
      context->session->sendMessage(msg);
      context->varbindCount = 0;
      context->fieldId = VID_SNMP_WALKER_DATA_BASE;
      msg->deleteAllFields();
   }
   return SNMP_ERR_SUCCESS;
}

/**
 * SNMP walker thread
 */
static void SNMP_WalkerThread(SNMP_WalkerThreadArgs *args)
{
   NXCPMessage msg(CMD_SNMP_WALK_DATA, args->requestId);

   SNMP_WalkerContext context;
   context.msg = &msg;
   context.fieldId = VID_SNMP_WALKER_DATA_BASE;
   context.varbindCount = 0;
   context.session = args->session;
   if (args->snmpAgentName.isEmpty())
      args->node->callSnmpEnumerate(args->baseOID, WalkerCallback, &context);
   else
      args->node->callSnmpEnumerate(args->snmpAgentName, args->baseOID, WalkerCallback, &context);
   msg.setField(VID_NUM_VARIABLES, context.varbindCount);
   msg.setEndOfSequence();
   args->session->sendMessage(msg);
   delete args;
}

/**
 * Start SNMP walk
 */
void ClientSession::startSnmpWalk(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID));
   if (object != nullptr)
   {
      if (object->getObjectClass() == OBJECT_NODE)
      {
         if (object->checkAccessRights(m_userId, OBJECT_ACCESS_READ_SNMP))
         {
            SharedString snmpAgentName = request.getFieldAsSharedString(VID_SNMP_AGENT_NAME);
            AdditionalSnmpAgent *agent = !snmpAgentName.isEmpty() ? static_cast<Node&>(*object).getAdditionalSnmpAgent(snmpAgentName) : nullptr;
            wchar_t *baseOID = request.getFieldAsString(VID_SNMP_OID);
            if ((baseOID != nullptr) && (snmpAgentName.isEmpty() || (agent != nullptr)))
            {
               delete agent;
               response.setField(VID_RCC, RCC_SUCCESS);

               incRefCount();

               SNMP_WalkerThreadArgs *args = new SNMP_WalkerThreadArgs(this, request.getId(), static_pointer_cast<Node>(object));
               args->baseOID = baseOID;
               args->snmpAgentName = snmpAgentName;
               ThreadPoolExecute(g_clientThreadPool, SNMP_WalkerThread, args);
            }
            else
            {
               delete agent;
               MemFree(baseOID);
               response.setField(VID_RCC, RCC_INVALID_ARGUMENT);
            }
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
 * Arguments for ad-hoc web service query thread
 */
struct WebServiceQueryArgs
{
   ClientSession *session;
   uint32_t requestId;
   shared_ptr<Node> proxyNode;
   HttpRequestMethod requestMethod;
   WebServiceAuthType authType;
   uint32_t requestTimeout;
   SharedString url;
   SharedString login;
   SharedString password;
   SharedString data;
   StringMap headers;
   bool verifyCert;
   bool verifyHost;
   bool followLocation;

   WebServiceQueryArgs(ClientSession *session, uint32_t requestId, const shared_ptr<Node>& proxyNode) : proxyNode(proxyNode)
   {
      this->session = session;
      this->requestId = requestId;
      requestMethod = HttpRequestMethod::_GET;
      authType = WebServiceAuthType::NONE;
      requestTimeout = 30000;
      verifyCert = false;
      verifyHost = false;
      followLocation = false;
   }
};

/**
 * Worker thread for ad-hoc web service query
 */
static void WebServiceQueryThread(WebServiceQueryArgs *args)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, args->requestId);

   shared_ptr<AgentConnectionEx> conn = args->proxyNode->acquireProxyConnection(WEB_SERVICE_PROXY);
   if (conn != nullptr)
   {
      // Use cache retention time 0 so test queries always hit the live service
      WebServiceCallResult result = conn->webServiceCustomRequest(args->requestMethod, args->url.cstr(), args->requestTimeout,
               args->login.cstr(), args->password.cstr(), args->authType, args->headers, args->verifyCert, args->verifyHost,
               args->followLocation, 0, args->data.cstr());
      if (result.success)
      {
         response.setField(VID_RCC, RCC_SUCCESS);
         response.setField(VID_WEBSVC_RESPONSE_CODE, result.httpResponseCode);
         response.setFieldFromUtf8String(VID_WEBSVC_RESPONSE, CHECK_NULL_EX_A(result.document));
      }
      else
      {
         response.setField(VID_RCC, RCC_COMM_FAILURE);
         response.setField(VID_WEBSVC_ERROR_TEXT, result.errorMessage);
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_COMM_FAILURE);
   }

   args->session->sendMessage(response);
   args->session->decRefCount();
   delete args;
}

/**
 * Execute ad-hoc web service query on a node's web service proxy
 */
void ClientSession::queryWebService(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID));
   if (object != nullptr)
   {
      if (object->isDataCollectionTarget())
      {
         if (object->checkAccessRights(m_userId, OBJECT_ACCESS_QUERY_WEBSVC))
         {
            uint32_t proxyId = static_cast<DataCollectionTarget&>(*object).getEffectiveWebServiceProxy();
            shared_ptr<Node> proxyNode = static_pointer_cast<Node>(FindObjectById(proxyId, OBJECT_NODE));
            if (proxyNode != nullptr)
            {
               auto& target = static_cast<DataCollectionTarget&>(*object);
               auto args = new WebServiceQueryArgs(this, request.getId(), proxyNode);
               args->requestMethod = HttpRequestMethodFromInt(request.getFieldAsInt16(VID_HTTP_REQUEST_METHOD));
               args->authType = WebServiceAuthTypeFromInt(request.getFieldAsInt16(VID_AUTH_TYPE));
               args->requestTimeout = request.getFieldAsUInt32(VID_TIMEOUT);
               args->url = target.expandText(request.getFieldAsSharedString(VID_URL), nullptr, nullptr, shared_ptr<DCObjectInfo>(), m_loginName, nullptr, nullptr, nullptr, nullptr);
               args->login = request.getFieldAsSharedString(VID_LOGIN_NAME);
               args->password = request.getFieldAsSharedString(VID_PASSWORD);
               args->data = request.getFieldAsSharedString(VID_REQUEST_DATA);

               StringMap rawHeaders;
               rawHeaders.addAllFromMessage(request, VID_HEADERS_BASE, VID_NUM_HEADERS);
               auto it = rawHeaders.begin();
               while(it.hasNext())
               {
                  auto h = it.next();
                  args->headers.set(h->key, target.expandText(h->value, nullptr, nullptr, shared_ptr<DCObjectInfo>(), m_loginName, nullptr, nullptr, nullptr, nullptr));
               }
               uint32_t flags = request.getFieldAsUInt32(VID_FLAGS);
               args->verifyCert = (flags & WSF_VERIFY_CERTIFICATE) != 0;
               args->verifyHost = (flags & WSF_VERIFY_HOST) != 0;
               args->followLocation = (flags & WSF_FOLLOW_LOCATION) != 0;

               incRefCount();
               ThreadPoolExecute(g_clientThreadPool, WebServiceQueryThread, args);
               return;  // response will be sent by worker thread
            }
            else
            {
               response.setField(VID_RCC, RCC_COMM_FAILURE);
            }
         }
         else
         {
            writeAuditLog(AUDIT_OBJECTS, false, object->getId(), _T("Access denied on web service query"));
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
 * Get list of available agent configurations
 */
void ClientSession::getAgentConfigurationList(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   if (m_systemAccessRights & SYSTEM_ACCESS_MANAGE_AGENT_CFG)
   {
      DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
      DB_RESULT hResult = DBSelect(hdb, _T("SELECT config_id,config_name,sequence_number FROM agent_configs"));
      if (hResult != nullptr)
      {
         int count = DBGetNumRows(hResult);
         response.setField(VID_RCC, RCC_SUCCESS);
         response.setField(VID_NUM_RECORDS, count);
         uint32_t fieldId = VID_AGENT_CFG_LIST_BASE;
         for(int i = 0; i < count; i++, fieldId += 7)
         {
            response.setField(fieldId++, DBGetFieldULong(hResult, i, 0));
            TCHAR name[MAX_DB_STRING];
            response.setField(fieldId++, DBGetField(hResult, i, 1, name, MAX_DB_STRING));
            response.setField(fieldId++, DBGetFieldULong(hResult, i, 2));
         }
         DBFreeResult(hResult);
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
 *  Get server-stored agent's configuration file
 */
void ClientSession::getAgentConfiguration(const NXCPMessage& request)
{
   NXCPMessage msg(CMD_REQUEST_COMPLETED, request.getId());

   if (m_systemAccessRights & SYSTEM_ACCESS_MANAGE_AGENT_CFG)
   {
      DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
      uint32_t configId = request.getFieldAsUInt32(VID_CONFIG_ID);
      TCHAR query[256];
      _sntprintf(query, 256, _T("SELECT config_name,config_file,config_filter,sequence_number FROM agent_configs WHERE config_id=%u"), configId);
      DB_RESULT hResult = DBSelect(hdb, query);
      if (hResult != nullptr)
      {
         if (DBGetNumRows(hResult) > 0)
         {
            msg.setField(VID_RCC, RCC_SUCCESS);
            msg.setField(VID_CONFIG_ID, configId);

            TCHAR name[MAX_DB_STRING];
            msg.setField(VID_NAME, DBGetField(hResult, 0, 0, name, MAX_DB_STRING));

            TCHAR *text = DBGetField(hResult, 0, 1, nullptr, 0);
            msg.setField(VID_CONFIG_FILE, text);
            MemFree(text);

            text = DBGetField(hResult, 0, 2, nullptr, 0);
            msg.setField(VID_FILTER, text);
            MemFree(text);

            msg.setField(VID_SEQUENCE_NUMBER, DBGetFieldULong(hResult, 0, 3));
         }
         else
         {
            msg.setField(VID_RCC, RCC_INVALID_CONFIG_ID);
         }
         DBFreeResult(hResult);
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
   }

   sendMessage(&msg);
}

/**
 * Update server-stored agent's configuration
 */
void ClientSession::updateAgentConfiguration(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   if (m_systemAccessRights & SYSTEM_ACCESS_MANAGE_AGENT_CFG)
   {
      DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
      uint32_t configId = request.getFieldAsUInt32(VID_CONFIG_ID);

      uint32_t sequence;
      DB_STATEMENT hStmt;
      if ((configId != 0) && IsDatabaseRecordExist(hdb, _T("agent_configs"), _T("config_id"), configId))
      {
         sequence = request.getFieldAsUInt32(VID_SEQUENCE_NUMBER);
         hStmt = DBPrepare(hdb, _T("UPDATE agent_configs SET config_name=?,config_filter=?,config_file=?,sequence_number=? WHERE config_id=?"));
      }
      else
      {
         if (configId == 0)
         {
            // Request for new ID creation
            configId = CreateUniqueId(IDG_AGENT_CONFIG);
            response.setField(VID_CONFIG_ID, configId);

            // Request sequence number
            DB_RESULT hResult = DBSelect(hdb, _T("SELECT max(sequence_number) FROM agent_configs"));
            if (hResult != nullptr)
            {
               if (DBGetNumRows(hResult) > 0)
                  sequence = DBGetFieldULong(hResult, 0, 0) + 1;
               else
                  sequence = 1;
               DBFreeResult(hResult);
            }
            else
            {
               sequence = 1;
            }
            response.setField(VID_SEQUENCE_NUMBER, sequence);
         }
         else
         {
            sequence = request.getFieldAsUInt32(VID_SEQUENCE_NUMBER);
         }
         hStmt = DBPrepare(hdb, _T("INSERT INTO agent_configs (config_name,config_filter,config_file,sequence_number,config_id) VALUES (?,?,?,?,?)"));
      }
      if (hStmt != nullptr)
      {
         DBBind(hStmt, 1, DB_SQLTYPE_VARCHAR, request.getFieldAsString(VID_NAME), DB_BIND_DYNAMIC);
         DBBind(hStmt, 2, DB_SQLTYPE_TEXT, request.getFieldAsString(VID_FILTER), DB_BIND_DYNAMIC);
         DBBind(hStmt, 3, DB_SQLTYPE_TEXT, request.getFieldAsString(VID_CONFIG_FILE), DB_BIND_DYNAMIC);
         DBBind(hStmt, 4, DB_SQLTYPE_INTEGER, sequence);
         DBBind(hStmt, 5, DB_SQLTYPE_INTEGER, configId);
         if (DBExecute(hStmt))
         {
            response.setField(VID_RCC, RCC_SUCCESS);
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
   }
   else
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }

   sendMessage(response);
}

/**
 * Delete agent's configuration
 */
void ClientSession::deleteAgentConfiguration(const NXCPMessage& request)
{
   NXCPMessage msg(CMD_REQUEST_COMPLETED, request.getId());

   if (m_systemAccessRights & SYSTEM_ACCESS_MANAGE_AGENT_CFG)
   {
      DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
      uint32_t configId = request.getFieldAsUInt32(VID_CONFIG_ID);
      if (IsDatabaseRecordExist(hdb, _T("agent_configs"), _T("config_id"), configId))
      {
         if (ExecuteQueryOnObject(hdb, configId, _T("DELETE FROM agent_configs WHERE config_id=?")))
         {
            msg.setField(VID_RCC, RCC_SUCCESS);
         }
         else
         {
            msg.setField(VID_RCC, RCC_DB_FAILURE);
         }
      }
      else
      {
         msg.setField(VID_RCC, RCC_INVALID_CONFIG_ID);
      }
      DBConnectionPoolReleaseConnection(hdb);
   }
   else
   {
      msg.setField(VID_RCC, RCC_ACCESS_DENIED);
   }

   sendMessage(&msg);
}

/**
 * Swap sequence numbers of two agent configs
 */
void ClientSession::swapAgentConfigurations(const NXCPMessage& request)
{
   NXCPMessage msg(CMD_REQUEST_COMPLETED, request.getId());

   if (m_systemAccessRights & SYSTEM_ACCESS_MANAGE_AGENT_CFG)
   {
      DB_HANDLE hdb = DBConnectionPoolAcquireConnection();

      TCHAR query[256];
      _sntprintf(query, 256, _T("SELECT config_id,sequence_number FROM agent_configs WHERE config_id=%d OR config_id=%d"),
                 request.getFieldAsUInt32(VID_CONFIG_ID), request.getFieldAsUInt32(VID_CONFIG_ID_2));
      DB_RESULT hResult = DBSelect(hdb, query);
      if (hResult != nullptr)
      {
         if (DBGetNumRows(hResult) >= 2)
         {
            if (DBBegin(hdb))
            {
               _sntprintf(query, 256, _T("UPDATE agent_configs SET sequence_number=%d WHERE config_id=%d"),
                          DBGetFieldULong(hResult, 1, 1), DBGetFieldULong(hResult, 0, 0));
               bool success = DBQuery(hdb, query);
               if (success)
               {
                  _sntprintf(query, 256, _T("UPDATE agent_configs SET sequence_number=%d WHERE config_id=%d"),
                             DBGetFieldULong(hResult, 0, 1), DBGetFieldULong(hResult, 1, 0));
                  success = DBQuery(hdb, query);
               }

               if (success)
               {
                  DBCommit(hdb);
                  msg.setField(VID_RCC, RCC_SUCCESS);
               }
               else
               {
                  DBRollback(hdb);
                  msg.setField(VID_RCC, RCC_DB_FAILURE);
               }
            }
            else
            {
               msg.setField(VID_RCC, RCC_DB_FAILURE);
            }
         }
         else
         {
            msg.setField(VID_RCC, RCC_INVALID_CONFIG_ID);
         }
         DBFreeResult(hResult);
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
   }

   sendMessage(&msg);
}

/**
 * Send config to agent on request
 */
void ClientSession::sendConfigForAgent(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   if (!ConfigReadBoolean(L"Agent.EnableConfigDownload", false))
   {
      debugPrintf(4, L"Agent configuration request from %s rejected: configuration download is disabled", m_clientAddr.toString().cstr());
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
      sendMessage(response);
      return;
   }

   TCHAR platform[MAX_DB_STRING];
   request.getFieldAsString(VID_PLATFORM_NAME, platform, MAX_DB_STRING);
   uint16_t versionMajor = request.getFieldAsUInt16(VID_VERSION_MAJOR);
   uint16_t versionMinor = request.getFieldAsUInt16(VID_VERSION_MINOR);
   uint16_t versionRelease = request.getFieldAsUInt16(VID_VERSION_RELEASE);
   debugPrintf(3, _T("Finding config for agent at %s: platform=\"%s\", version=\"%d.%d.%d\""),
            m_clientAddr.toString().cstr(), platform, (int)versionMajor, (int)versionMinor, (int)versionRelease);

   DB_HANDLE hdb = DBConnectionPoolAcquireConnection();
   DB_RESULT hResult = DBSelect(hdb, _T("SELECT config_id,config_file,config_filter FROM agent_configs ORDER BY sequence_number"));
   if (hResult != nullptr)
   {
      int nNumRows = DBGetNumRows(hResult);
      int i;
      for(i = 0; i < nNumRows; i++)
      {
         uint32_t configId = DBGetFieldULong(hResult, i, 0);

         // Compile script
         TCHAR *filterSource = DBGetField(hResult, i, 2, nullptr, 0);
         NXSL_CompilationDiagnostic diag;
         NXSL_VM *filter = NXSLCompileAndCreateVM(filterSource, new NXSL_ServerEnv(), &diag);
         MemFree(filterSource);

         if (filter != nullptr)
         {
            // Set arguments:
            // $1 - IP address
            // $2 - platform
            // $3 - major version number
            // $4 - minor version number
            // $5 - release number
            NXSL_Value *args[5];
            args[0] = filter->createValue(m_clientAddr.toString());
            args[1] = filter->createValue(platform);
            args[2] = filter->createValue(versionMajor);
            args[3] = filter->createValue(versionMinor);
            args[4] = filter->createValue(versionRelease);

            // Run script
            debugPrintf(3, _T("Running configuration matching script %d"), configId);
            if (filter->run(5, args))
            {
               NXSL_Value *pValue = filter->getResult();
               if (pValue->isTrue())
               {
                  debugPrintf(3, _T("Configuration script %d matched for agent %s, sending config"), configId, m_clientAddr.toString().cstr());
                  response.setField(VID_RCC, (WORD)0);
                  TCHAR *content = DBGetField(hResult, i, 1, nullptr, 0);
                  response.setField(VID_CONFIG_FILE, content);
                  response.setField(VID_CONFIG_ID, configId);
                  MemFree(content);
                  delete filter;
                  break;
               }
               else
               {
                  debugPrintf(3, _T("Configuration script %d not matched for agent %s"), configId, m_clientAddr.toString().cstr());
               }
            }
            else
            {
               ReportScriptError(SCRIPT_CONTEXT_AGENT_CFG, nullptr, 0, filter->getErrorText(), _T("AgentCfg::%d"), configId);
            }
            delete filter;
         }
         else
         {
            ReportScriptError(SCRIPT_CONTEXT_AGENT_CFG, nullptr, 0, diag.errorText, _T("AgentCfg::%d"), configId);
         }
      }
      DBFreeResult(hResult);

      if (i == nNumRows)
         response.setField(VID_RCC, (uint16_t)1);  // No matching configs found
   }
   else
   {
      response.setField(VID_RCC, (uint16_t)1);  // DB Failure
   }
   DBConnectionPoolReleaseConnection(hdb);

   sendMessage(response);
}

/**
 * Time of last warning about rejected agent registration request
 */
static std::atomic<int64_t> s_agentRegistrationWarningTime(0);

/**
 * Register agent
 */
void ClientSession::registerAgent(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

	if (ConfigReadBoolean(_T("Agent.EnableRegistration"), false))
	{
	   int32_t zoneUIN = request.getFieldAsUInt32(VID_ZONE_UIN);
      shared_ptr<Node> node = FindNodeByIP(zoneUIN, m_clientAddr);
      if (node != nullptr)
      {
         // Node already exist, force configuration poll
         node->setRecheckCapsFlag();
         node->forceConfigurationPoll();
      }
      else
      {
         DiscoveredAddress *info = new DiscoveredAddress(m_clientAddr, zoneUIN, 0, DA_SRC_AGENT_REGISTRATION);
         info->ignoreFilter = true;		// Ignore discovery filters and add node anyway
         EnqueueDiscoveredAddress(info);
      }
      response.setField(VID_RCC, RCC_SUCCESS);
	}
	else
	{
      // Request is sent without authentication, so warning is written to log no more than once per hour
      int64_t now = time(nullptr);
      int64_t lastWarningTime = s_agentRegistrationWarningTime.load();
      if ((now - lastWarningTime >= 3600) && s_agentRegistrationWarningTime.compare_exchange_strong(lastWarningTime, now))
      {
         nxlog_write_tag(NXLOG_WARNING, DEBUG_TAG, L"Agent registration request from %s rejected: agent registration is disabled (server configuration variable Agent.EnableRegistration)",
            m_clientAddr.toString().cstr());
      }
      else
      {
         debugPrintf(4, L"Agent registration request from %s rejected: agent registration is disabled", m_clientAddr.toString().cstr());
      }
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
	}

   sendMessage(response);
}

/**
 * Get list of Windows performance objects supported by node
 */
void ClientSession::getWinPerfObjects(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   shared_ptr<NetObj> node = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID), OBJECT_NODE);
   if (node != nullptr)
   {
      if (node->checkAccessRights(m_userId, OBJECT_ACCESS_READ))
      {
			static_cast<Node&>(*node).writeWinPerfObjectsToMessage(&response);
      }
      else
      {
         writeAuditLog(AUDIT_OBJECTS, false, node->getId(), _T("Access denied on reading list of Windows performance counters"));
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
 * Get list of agent tunnels
 */
void ClientSession::getAgentTunnels(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   if (m_systemAccessRights & SYSTEM_ACCESS_MANAGE_AGENT_TUNNELS)
   {
      GetAgentTunnels(&response);
      response.setField(VID_RCC, RCC_SUCCESS);
      writeAuditLog(AUDIT_SYSCFG, true, 0, _T("Read list of agent tunnels"));
   }
   else
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
      writeAuditLog(AUDIT_SYSCFG, false, 0, _T("Access denied on reading list of agent tunnels"));
   }
   sendMessage(response);
}

/**
 * Bind agent tunnel to node
 */
void ClientSession::bindAgentTunnel(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   if (m_systemAccessRights & SYSTEM_ACCESS_MANAGE_AGENT_TUNNELS)
   {
      uint32_t nodeId = request.getFieldAsUInt32(VID_NODE_ID);
      uint32_t tunnelId = request.getFieldAsUInt32(VID_TUNNEL_ID);
      int16_t mappingMethod = request.isFieldExist(VID_CERT_MAPPING_METHOD) ? request.getFieldAsInt16(VID_CERT_MAPPING_METHOD) : MAP_CERTIFICATE_BY_SUBJECT;
      uint32_t rcc;
      if ((mappingMethod >= MAP_CERTIFICATE_BY_SUBJECT) && (mappingMethod <= MAP_CERTIFICATE_BY_TEMPLATE_ID))
      {
         rcc = BindAgentTunnel(tunnelId, nodeId, m_userId, static_cast<CertificateMappingMethod>(mappingMethod));
         if (rcc == RCC_SUCCESS)
         {
            writeAuditLog(AUDIT_SYSCFG, true, nodeId, _T("Agent tunnel bound to node"));
         }
      }
      else
      {
         rcc = RCC_INVALID_ARGUMENT;
      }
      response.setField(VID_RCC, rcc);
   }
   else
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
      writeAuditLog(AUDIT_SYSCFG, false, 0, _T("Access denied on binding agent tunnel"));
   }
   sendMessage(response);
}

/**
 * Unbind agent tunnel from node
 */
void ClientSession::unbindAgentTunnel(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   if (m_systemAccessRights & SYSTEM_ACCESS_MANAGE_AGENT_TUNNELS)
   {
      uint32_t nodeId = request.getFieldAsUInt32(VID_NODE_ID);
      uint32_t rcc = UnbindAgentTunnel(nodeId, m_userId);
      response.setField(VID_RCC, rcc);
      if (rcc == RCC_SUCCESS)
      {
         writeAuditLog(AUDIT_SYSCFG, true, nodeId, _T("Agent tunnel unbound from node"));
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
      writeAuditLog(AUDIT_SYSCFG, false, 0, _T("Access denied on unbinding agent tunnel"));
   }
   sendMessage(response);
}

/**
 * Setup TCP proxy via agent
 */
void ClientSession::setupTcpProxy(const NXCPMessage& request)
{
   NXCPMessage msg(CMD_REQUEST_COMPLETED, request.getId());
   if (m_systemAccessRights & SYSTEM_ACCESS_SETUP_TCP_PROXY)
   {
      InetAddress ipAddr;
      shared_ptr<NetObj> aclObject, proxyObject;
      uint32_t proxyId = request.getFieldAsUInt32(VID_TCP_PROXY);
      if (proxyId != 0)
      {
         ipAddr = request.getFieldAsInetAddress(VID_IP_ADDRESS);
         proxyObject = FindObjectById(proxyId);
         aclObject = proxyObject;
      }
      else
      {
         shared_ptr<NetObj> targetNode = FindObjectById(request.getFieldAsUInt32(VID_NODE_ID), OBJECT_NODE);
         if (targetNode != nullptr)
         {
            ipAddr = targetNode->getPrimaryIpAddress();
            proxyId = static_cast<Node&>(*targetNode).getEffectiveTcpProxy();
            proxyObject = FindObjectById(proxyId);
            aclObject = targetNode;
         }
      }

      if ((aclObject != nullptr) && (proxyObject != nullptr))
      {
         if (aclObject->checkAccessRights(m_userId, OBJECT_ACCESS_CONTROL))
         {
            uint32_t rcc = RCC_SUCCESS;
            shared_ptr<Node> proxyNode;
            if (proxyObject->getObjectClass() == OBJECT_NODE)
            {
               proxyNode = static_pointer_cast<Node>(proxyObject);
            }
            else if (proxyObject->getObjectClass() == OBJECT_ZONE)
            {
               proxyNode = static_pointer_cast<Node>(FindObjectById(static_cast<Zone&>(*proxyObject).getProxyNodeId(nullptr, false), OBJECT_NODE));
               if (proxyNode == nullptr)
               {
                  debugPrintf(4, _T("Requested TCP proxy for zone %s but it doesn't have available proxy nodes"), proxyObject->getName());
                  rcc = RCC_RESOURCE_NOT_AVAILABLE;
               }
            }
            else
            {
               rcc = RCC_INCOMPATIBLE_OPERATION;
            }
            if (rcc == RCC_SUCCESS)
            {
               uint16_t port = request.getFieldAsUInt16(VID_PORT);
               bool enableTwoPhaseSetup = request.getFieldAsBoolean(VID_ENABLE_TWO_PHASE_SETUP);
               debugPrintf(4, _T("Setting up TCP proxy to %s:%u via node %s [%u] (two-phase-setup=%s)"), ipAddr.toString().cstr(), port, proxyNode->getName(), proxyNode->getId(), BooleanToString(enableTwoPhaseSetup));
               shared_ptr<AgentConnectionEx> conn = proxyNode->createAgentConnection();
               if (conn != nullptr)
               {
                  conn->setTcpProxyCallback(this);
                  uint32_t clientChannelId = request.getFieldAsUInt32(VID_CHANNEL_ID);
                  if (clientChannelId == 0)  // Clients before 4.5.3 will not assign channel ID
                     clientChannelId = InterlockedIncrement(&m_tcpProxyChannelId);
                  if (enableTwoPhaseSetup)
                  {
                     // Send first confirmation
                     msg.setField(VID_RCC, RCC_SUCCESS);
                     msg.setField(VID_CHANNEL_ID, clientChannelId);
                     msg.setField(VID_ENABLE_TWO_PHASE_SETUP, true);
                     sendMessage(msg);
                     msg.deleteAllFields();
                  }
                  // Record is shared with this thread, so it stays valid while setup waits for agent response
                  // even if channel is closed by client or agent connection is lost in the meantime
                  auto proxy = make_shared<TcpProxy>(conn, 0, clientChannelId, proxyNode->getId(), false);
                  m_tcpProxyLock.lock();
                  m_tcpProxyConnections.add(proxy);
                  m_tcpProxyLock.unlock();
                  rcc = conn->setupTcpProxy(ipAddr, port, &proxy->agentChannelId);
                  if (rcc == ERR_SUCCESS)
                  {
                     m_tcpProxyLock.lock();
                     bool active = m_tcpProxyConnections.contains(proxy.get());
                     m_tcpProxyLock.unlock();
                     if (!active)
                     {
                        debugPrintf(4, L"TCP proxy channel %u was closed during setup", clientChannelId);
                        rcc = ERR_CONNECTION_BROKEN;
                     }
                  }
                  if (rcc == ERR_SUCCESS)
                  {
                     msg.setField(VID_RCC, RCC_SUCCESS);
                     msg.setField(VID_CHANNEL_ID, clientChannelId);
                     writeAuditLog(AUDIT_SYSCFG, true, proxyNode->getId(), _T("Created TCP proxy to %s port %d via %s [%u] (client channel %u)"),
                           ipAddr.toString().cstr(), port, proxyNode->getName(), proxyNode->getId(), clientChannelId);
                     debugPrintf(3, _T("Created TCP proxy to %s:%d via node %s [%u] (agent channel = %u, client channel = %u)"),
                           ipAddr.toString().cstr(), port, proxyNode->getName(), proxyNode->getId(), proxy->agentChannelId, clientChannelId);
                  }
                  else
                  {
                     m_tcpProxyLock.lock();
                     m_tcpProxyConnections.remove(proxy.get());
                     m_tcpProxyLock.unlock();
                     conn->setTcpProxyCallback(nullptr);
                     msg.setField(VID_RCC, AgentErrorToRCC(rcc));
                     debugPrintf(4, _T("TCP proxy to %s:%d via node %s [%u] setup failed (%s)"), ipAddr.toString().cstr(), port, proxyNode->getName(), proxyNode->getId(), AgentErrorCodeToText(rcc));
                  }
               }
               else
               {
                  msg.setField(VID_RCC, RCC_COMM_FAILURE);
                  debugPrintf(4, _T("TCP proxy to %s:%d via node %s [%u] setup failed (no connection to agent)"), ipAddr.toString().cstr(), port, proxyNode->getName(), proxyNode->getId());
               }
            }
            else
            {
               msg.setField(VID_RCC, rcc);
            }
         }
         else
         {
            msg.setField(VID_RCC, RCC_ACCESS_DENIED);
            writeAuditLog(AUDIT_SYSCFG, false, aclObject->getId(), _T("Access denied on setting up TCP proxy"));
         }
      }
      else
      {
         msg.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
      }
   }
   else
   {
      msg.setField(VID_RCC, RCC_ACCESS_DENIED);
      writeAuditLog(AUDIT_SYSCFG, false, 0, _T("Access denied on setting up TCP proxy"));
   }
   sendMessage(msg);
}

/**
 * Setup interactive SSH terminal session to a node. SSH session is terminated on the node's SSH proxy agent
 * (ssh subagent); PTY data is relayed to the client over a regular TCP proxy channel (CMD_TCP_PROXY_DATA),
 * so client can use the same channel object as for TCP proxy.
 */
void ClientSession::setupSshTerminal(const NXCPMessage& request)
{
   NXCPMessage msg(CMD_REQUEST_COMPLETED, request.getId());

   if (!(m_systemAccessRights & SYSTEM_ACCESS_SETUP_TCP_PROXY))
   {
      msg.setField(VID_RCC, RCC_ACCESS_DENIED);
      writeAuditLog(AUDIT_SYSCFG, false, 0, L"Access denied on setting up SSH terminal");
      sendMessage(msg);
      return;
   }

   shared_ptr<Node> node = static_pointer_cast<Node>(FindObjectById(request.getFieldAsUInt32(VID_NODE_ID), OBJECT_NODE));
   if (node == nullptr)
   {
      msg.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
      sendMessage(msg);
      return;
   }

   if (!node->checkAccessRights(m_userId, OBJECT_ACCESS_CONTROL))
   {
      msg.setField(VID_RCC, RCC_ACCESS_DENIED);
      writeAuditLog(AUDIT_SYSCFG, false, node->getId(), L"Access denied on setting up SSH terminal");
      sendMessage(msg);
      return;
   }

   int columns = request.getFieldAsInt32(VID_WIDTH);
   int rows = request.getFieldAsInt32(VID_HEIGHT);
   if ((columns < 1) || (columns > 1024) || (rows < 1) || (rows > 1024))
   {
      msg.setField(VID_RCC, RCC_INVALID_ARGUMENT);
      sendMessage(msg);
      return;
   }

   uint32_t proxyId = node->getEffectiveSshProxy();
   shared_ptr<Node> proxyNode = static_pointer_cast<Node>(FindObjectById(proxyId, OBJECT_NODE));
   if (proxyNode == nullptr)
   {
      debugPrintf(4, L"Requested SSH terminal to node %s [%u] but its SSH proxy [%u] is not available", node->getName(), node->getId(), proxyId);
      msg.setField(VID_RCC, RCC_RESOURCE_NOT_AVAILABLE);
      sendMessage(msg);
      return;
   }

   // Credentials: provided by client, or stored node credentials if login is not provided
   wchar_t login[256], password[256];
   uint32_t keyId;
   if (request.isFieldExist(VID_USER_NAME))
   {
      request.getFieldAsString(VID_USER_NAME, login, 256);
      request.getFieldAsString(VID_PASSWORD, password, 256);
      keyId = request.getFieldAsUInt32(VID_SSH_KEY_ID);
   }
   else
   {
      wcslcpy(login, node->getSshLogin(), 256);
      wcslcpy(password, node->getSshPassword(), 256);
      keyId = node->getSshKeyId();
   }

   char terminalType[32];
   request.getFieldAsUtf8String(VID_TERMINAL_TYPE, terminalType, 32);
   if (terminalType[0] == 0)
   {
      SSHDriverHints hints;
      if (node->getDriver() != nullptr)
         node->getDriver()->getSSHDriverHints(&hints);
      strlcpy(terminalType, hints.terminalType, 32);
   }

   shared_ptr<AgentConnectionEx> conn = proxyNode->createAgentConnection();
   if (conn == nullptr)
   {
      debugPrintf(4, L"SSH terminal to node %s [%u] via %s [%u] setup failed (no connection to agent)", node->getName(), node->getId(), proxyNode->getName(), proxyNode->getId());
      msg.setField(VID_RCC, RCC_COMM_FAILURE);
      sendMessage(msg);
      return;
   }
   conn->setTcpProxyCallback(this);   // for agent disconnect notifications

   uint32_t clientChannelId = request.getFieldAsUInt32(VID_CHANNEL_ID);
   if (clientChannelId == 0)
      clientChannelId = InterlockedIncrement(&m_tcpProxyChannelId);

   debugPrintf(4, L"Setting up SSH terminal to %s [%u] (%s:%u, user \"%s\", key %u, term %hs, size %dx%d) via node %s [%u]",
         node->getName(), node->getId(), node->getIpAddress().toString().cstr(), node->getSshPort(), login, keyId, terminalType, columns, rows, proxyNode->getName(), proxyNode->getId());

   if (request.getFieldAsBoolean(VID_ENABLE_TWO_PHASE_SETUP))
   {
      // Send first confirmation
      msg.setField(VID_RCC, RCC_SUCCESS);
      msg.setField(VID_CHANNEL_ID, clientChannelId);
      msg.setField(VID_ENABLE_TWO_PHASE_SETUP, true);
      sendMessage(msg);
      msg.deleteAllFields();
   }

   // Proxy record and agent-side data handler are registered before channel setup so that output produced by
   // remote side right after login is not lost. Remote side may close the channel before setup completes
   // (immediate logout, banner-only devices), in which case the record is already removed by onSshTerminalData()
   // when setup call returns, so it is looked up again by client channel ID instead of being accessed directly.
   m_tcpProxyLock.lock();
   m_tcpProxyConnections.add(new TcpProxy(conn, 0, clientChannelId, proxyNode->getId(), true));
   m_tcpProxyLock.unlock();

   uint32_t agentChannelId = 0;
   uint32_t rcc = conn->openSSHChannel(node->getIpAddress(), node->getSshPort(), login, password, keyId, terminalType, columns, rows,
      [this, clientChannelId] (const BYTE *data, size_t size, bool errorIndicator)
      {
         onSshTerminalData(clientChannelId, data, size, errorIndicator);
      }, &agentChannelId);

   bool channelLost = false;
   m_tcpProxyLock.lock();
   int index = -1;
   for(int i = 0; i < m_tcpProxyConnections.size(); i++)
   {
      TcpProxy *p = m_tcpProxyConnections.get(i);
      if ((p->clientChannelId == clientChannelId) && p->sshChannel)
      {
         index = i;
         break;
      }
   }
   if (rcc == ERR_SUCCESS)
   {
      if (index != -1)
      {
         m_tcpProxyConnections.get(index)->agentChannelId = agentChannelId;
      }
      else
      {
         channelLost = true;
         rcc = ERR_REMOTE_CONNECT_FAILED;
      }
   }
   else if (index != -1)
   {
      m_tcpProxyConnections.remove(index);
   }
   m_tcpProxyLock.unlock();

   if (rcc == ERR_SUCCESS)
   {
      msg.setField(VID_RCC, RCC_SUCCESS);
      msg.setField(VID_CHANNEL_ID, clientChannelId);
      writeAuditLog(AUDIT_SYSCFG, true, node->getId(), L"Created SSH terminal session to %s port %u as user \"%s\" via %s [%u] (client channel %u)",
            node->getIpAddress().toString().cstr(), node->getSshPort(), login, proxyNode->getName(), proxyNode->getId(), clientChannelId);
      debugPrintf(3, L"Created SSH terminal session to %s [%u] via node %s [%u] (agent channel = %u, client channel = %u)",
            node->getName(), node->getId(), proxyNode->getName(), proxyNode->getId(), agentChannelId, clientChannelId);
   }
   else
   {
      conn->setTcpProxyCallback(nullptr);
      if (channelLost)
      {
         // Channel was closed (by remote side or by session shutdown) while setup was in progress
         conn->closeSSHChannel(agentChannelId);
         debugPrintf(4, L"SSH terminal to node %s [%u] via %s [%u] closed before setup completed", node->getName(), node->getId(), proxyNode->getName(), proxyNode->getId());
      }
      else
      {
         debugPrintf(4, L"SSH terminal to node %s [%u] via %s [%u] setup failed (%s)", node->getName(), node->getId(), proxyNode->getName(), proxyNode->getId(), AgentErrorCodeToText(rcc));
      }
      msg.setField(VID_RCC, AgentErrorToRCC(rcc));
   }
   sendMessage(msg);
}

/**
 * Change PTY size of interactive SSH terminal session
 */
void ClientSession::resizeSshTerminal(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   int columns = request.getFieldAsInt32(VID_WIDTH);
   int rows = request.getFieldAsInt32(VID_HEIGHT);
   if ((columns < 1) || (columns > 1024) || (rows < 1) || (rows > 1024))
   {
      response.setField(VID_RCC, RCC_INVALID_ARGUMENT);
      sendMessage(response);
      return;
   }

   uint32_t clientChannelId = request.getFieldAsUInt32(VID_CHANNEL_ID);
   shared_ptr<AgentConnectionEx> conn;
   uint32_t agentChannelId = 0;
   m_tcpProxyLock.lock();
   for(int i = 0; i < m_tcpProxyConnections.size(); i++)
   {
      TcpProxy *p = m_tcpProxyConnections.get(i);
      if ((p->clientChannelId == clientChannelId) && p->sshChannel)
      {
         conn = p->agentConnection;
         agentChannelId = p->agentChannelId;
         break;
      }
   }
   m_tcpProxyLock.unlock();

   if (conn != nullptr)
   {
      uint32_t rcc = conn->resizeSSHChannel(agentChannelId, columns, rows);
      debugPrintf(6, L"SSH terminal channel %u resized to %dx%d (%s)", clientChannelId, columns, rows, AgentErrorCodeToText(rcc));
      response.setField(VID_RCC, AgentErrorToRCC(rcc));
   }
   else
   {
      debugPrintf(5, L"Resize request for unknown SSH terminal channel %u", clientChannelId);
      response.setField(VID_RCC, RCC_INVALID_ARGUMENT);
   }
   sendMessage(response);
}

/**
 * Close TCP proxy session
 */
void ClientSession::closeTcpProxy(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   uint32_t clientChannelId = request.getFieldAsUInt32(VID_CHANNEL_ID);

   shared_ptr<AgentConnectionEx> conn;
   uint32_t agentChannelId, nodeId;
   bool sshChannel = false;
   m_tcpProxyLock.lock();
   for(int i = 0; i < m_tcpProxyConnections.size(); i++)
   {
      TcpProxy *p = m_tcpProxyConnections.get(i);
      if (p->clientChannelId == clientChannelId)
      {
         agentChannelId = p->agentChannelId;
         nodeId = p->nodeId;
         conn = p->agentConnection;
         sshChannel = p->sshChannel;
         m_tcpProxyConnections.remove(i);
         break;
      }
   }
   m_tcpProxyLock.unlock();

   if (conn != nullptr)
   {
      conn->setTcpProxyCallback(nullptr);
      if (sshChannel)
      {
         conn->closeSSHChannel(agentChannelId);
         writeAuditLog(AUDIT_SYSCFG, true, nodeId, L"Closed SSH terminal session (client channel %u)", clientChannelId);
      }
      else
      {
         conn->closeTcpProxy(agentChannelId);
         writeAuditLog(AUDIT_SYSCFG, true, nodeId, L"Closed TCP proxy channel %u", clientChannelId);
      }
   }

   sendMessage(response);
}

/**
 * Process TCP proxy data (in direction from from agent to client)
 */
void ClientSession::onTcpProxyData(AgentConnectionEx *conn, uint32_t agentChannelId, const void *data, size_t size, bool errorIndicator)
{
   uint32_t clientChannelId = 0;
   m_tcpProxyLock.lock();
   for(int i = 0; i < m_tcpProxyConnections.size(); i++)
   {
      TcpProxy *p = m_tcpProxyConnections.get(i);
      if ((p->agentConnection.get() == conn) && (p->agentChannelId == agentChannelId))
      {
         clientChannelId = p->clientChannelId;
         if (size == 0) // close indicator
         {
            debugPrintf(5, L"Received TCP proxy channel %u close notification", clientChannelId);
            m_tcpProxyConnections.remove(i);
            incRefCount();   // session shutdown will not wait for this call once record is removed
         }
         break;
      }
   }
   m_tcpProxyLock.unlock();

   if (clientChannelId != 0)
   {
      if (size == 0)
         conn->setTcpProxyCallback(nullptr);   // record is removed, connection is no longer used by this session
      sendTcpProxyDataToClient(clientChannelId, data, size, errorIndicator);
      if (size == 0)
         decRefCount();
   }
}

/**
 * Process data received from interactive SSH channel used for SSH terminal session (in direction from agent to client)
 */
void ClientSession::onSshTerminalData(uint32_t clientChannelId, const void *data, size_t size, bool errorIndicator)
{
   // Message to client is queued while holding the lock: session shutdown detaches records under the same lock
   // and then waits for reference count (incremented by queueing) to drop, so a message cannot be queued for
   // a session that is already destroyed.
   shared_ptr<AgentConnectionEx> closedConnection;
   m_tcpProxyLock.lock();
   for(int i = 0; i < m_tcpProxyConnections.size(); i++)
   {
      TcpProxy *p = m_tcpProxyConnections.get(i);
      if ((p->clientChannelId == clientChannelId) && p->sshChannel)
      {
         if (size == 0) // close indicator; agent side has already released the channel
         {
            debugPrintf(5, L"Received SSH terminal channel %u close notification", clientChannelId);
            closedConnection = p->agentConnection;
            m_tcpProxyConnections.remove(i);
         }
         sendTcpProxyDataToClient(clientChannelId, data, size, errorIndicator);
         break;
      }
   }
   m_tcpProxyLock.unlock();

   // Callback is removed outside of the lock because TCP proxy callbacks acquire it while holding callback lock
   if (closedConnection != nullptr)
      closedConnection->setTcpProxyCallback(nullptr);
}

/**
 * Send data received from TCP proxy or SSH terminal channel to client (size 0 indicates end of stream)
 */
void ClientSession::sendTcpProxyDataToClient(uint32_t clientChannelId, const void *data, size_t size, bool errorIndicator)
{
   if (size > 0)
   {
      size_t msgSize = size + NXCP_HEADER_SIZE;
      if (msgSize % 8 != 0)
         msgSize += 8 - msgSize % 8;
      NXCP_MESSAGE *msg = static_cast<NXCP_MESSAGE*>(MemAlloc(msgSize));
      msg->code = htons(CMD_TCP_PROXY_DATA);
      msg->flags = htons(MF_BINARY);
      msg->id = htonl(clientChannelId);
      msg->numFields = htonl(static_cast<uint32_t>(size));
      msg->size = htonl(static_cast<uint32_t>(msgSize));
      memcpy(msg->fields, data, size);
      postRawMessageAndDelete(msg);
   }
   else
   {
      debugPrintf(5, _T("Received end-of-stream indicator on TCP proxy channel %u (%s closure)"), clientChannelId, errorIndicator ? _T("error") : _T("normal"));
      NXCPMessage msg(CMD_CLOSE_TCP_PROXY, 0);
      msg.setField(VID_CHANNEL_ID, clientChannelId);
      msg.setField(VID_RCC, errorIndicator ? RCC_REMOTE_SOCKET_READ_ERROR : RCC_SUCCESS);
      postMessage(msg);
   }
}

/**
 * Process disconnect notification from agent session used for TCP proxy
 */
void ClientSession::onTcpProxyAgentDisconnect(AgentConnectionEx *conn)
{
   IntegerArray<uint32_t> clientChannelList;
   m_tcpProxyLock.lock();
   for(int i = 0; i < m_tcpProxyConnections.size(); i++)
   {
      TcpProxy *p = m_tcpProxyConnections.get(i);
      if (p->agentConnection.get() == conn)
      {
         clientChannelList.add(p->clientChannelId);
         debugPrintf(5, _T("TCP proxy channel %u closed because of agent session disconnect"), p->clientChannelId);
         m_tcpProxyConnections.remove(i);
         i--;
      }
   }
   if (!clientChannelList.isEmpty())
      incRefCount();   // session shutdown will not wait for this call once records are removed
   m_tcpProxyLock.unlock();
   conn->setTcpProxyCallback(nullptr);

   if (!clientChannelList.isEmpty())
   {
      NXCPMessage msg(CMD_CLOSE_TCP_PROXY, 0);
      msg.setField(VID_RCC, RCC_COMM_FAILURE);
      for(int i = 0; i < clientChannelList.size(); i++)
      {
         msg.setField(VID_CHANNEL_ID, clientChannelList.get(i));
         postMessage(msg);
      }
      decRefCount();
   }
}

/**
 * Update or create policy from message
 */
void ClientSession::updatePolicy(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   shared_ptr<NetObj> templateObject = FindObjectById(request.getFieldAsUInt32(VID_TEMPLATE_ID), OBJECT_TEMPLATE);
   if (templateObject != nullptr)
   {
      if (templateObject->checkAccessRights(m_userId, OBJECT_ACCESS_MANAGE_POLICIES))
      {
         json_t *oldValue = nullptr, *newValue = nullptr;
         uuid guid = static_cast<Template&>(*templateObject).updatePolicyFromMessage(request, &oldValue, &newValue);
         if (!guid.isNull())
         {
            response.setField(VID_GUID, guid);
            response.setField(VID_RCC, RCC_SUCCESS);
            writeAuditLogWithValues(AUDIT_OBJECTS, true, templateObject->getId(), oldValue, newValue, L"Agent policy %s [%s] %s template %s",
                  json_object_get_string(newValue, "name", L"").cstr(), guid.toString().cstr(), (oldValue == nullptr) ? L"created in" : L"modified in", templateObject->getName());
         }
         else
         {
            response.setField(VID_RCC, RCC_NO_SUCH_POLICY);
         }
         json_decref(oldValue);
         json_decref(newValue);
      }
      else
      {
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
         if (request.isFieldExist(VID_GUID))
            writeAuditLog(AUDIT_OBJECTS, false, templateObject->getId(), L"Access denied on modifying agent policy [%s] in template %s",
                  request.getFieldAsGUID(VID_GUID).toString().cstr(), templateObject->getName());
         else
            writeAuditLog(AUDIT_OBJECTS, false, templateObject->getId(), L"Access denied on creating agent policy in template %s", templateObject->getName());
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   sendMessage(response);
}

/**
 * Delete agent policy from template
 */
void ClientSession::deletePolicy(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   shared_ptr<NetObj> templateObject = FindObjectById(request.getFieldAsUInt32(VID_TEMPLATE_ID), OBJECT_TEMPLATE);
   if(templateObject != nullptr)
   {
      uuid guid = request.getFieldAsGUID(VID_GUID);
      if (templateObject->checkAccessRights(m_userId, OBJECT_ACCESS_MANAGE_POLICIES))
      {
         json_t *oldValue = nullptr;
         if (static_cast<Template&>(*templateObject).removePolicy(guid, &oldValue))
         {
            response.setField(VID_RCC, RCC_SUCCESS);
            writeAuditLogWithValues(AUDIT_OBJECTS, true, templateObject->getId(), oldValue, nullptr, L"Agent policy %s [%s] deleted from template %s",
                  json_object_get_string(oldValue, "name", L"").cstr(), guid.toString().cstr(), templateObject->getName());
         }
         else
         {
            response.setField(VID_RCC, RCC_NO_SUCH_POLICY);
         }
         json_decref(oldValue);
      }
      else
      {
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
         writeAuditLog(AUDIT_OBJECTS, false, templateObject->getId(), L"Access denied on deleting agent policy [%s] from template %s",
               guid.toString().cstr(), templateObject->getName());
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   sendMessage(response);
}

/**
 * Get policy list for template
 */
void ClientSession::getPolicyList(const NXCPMessage& request)
{
   NXCPMessage msg(CMD_REQUEST_COMPLETED, request.getId());

   shared_ptr<NetObj> templateObject = FindObjectById(request.getFieldAsUInt32(VID_TEMPLATE_ID), OBJECT_TEMPLATE);
   if (templateObject != nullptr)
   {
      if (templateObject->checkAccessRights(m_userId, OBJECT_ACCESS_MANAGE_POLICIES))
      {
         static_cast<Template&>(*templateObject).fillPolicyListMessage(&msg);
         msg.setField(VID_RCC, RCC_SUCCESS);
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

   sendMessage(&msg);
}

/**
 * Get policy list for template
 */
void ClientSession::getPolicy(const NXCPMessage& request)
{
   NXCPMessage msg(CMD_REQUEST_COMPLETED, request.getId());

   shared_ptr<NetObj> templateObject = FindObjectById(request.getFieldAsUInt32(VID_TEMPLATE_ID), OBJECT_TEMPLATE);
   if (templateObject != nullptr)
   {
      if (templateObject->checkAccessRights(m_userId, OBJECT_ACCESS_MANAGE_POLICIES))
      {
         uuid guid = request.getFieldAsGUID(VID_GUID);
         if (static_cast<Template&>(*templateObject).fillPolicyDetailsMessage(&msg, guid))
            msg.setField(VID_RCC, RCC_SUCCESS);
         else
            msg.setField(VID_RCC, RCC_INVALID_POLICY_ID);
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

   sendMessage(msg);
}

/**
 * Get policy list for template
 */
void ClientSession::onPolicyEditorClose(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   shared_ptr<Template> templateObject = static_pointer_cast<Template>(FindObjectById(request.getFieldAsUInt32(VID_TEMPLATE_ID), OBJECT_TEMPLATE));
   if(templateObject != nullptr)
   {
      ThreadPoolExecute(g_clientThreadPool, templateObject, &Template::applyPolicyChanges);
      response.setField(VID_RCC, RCC_SUCCESS);
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }
   sendMessage(response);
}

/**
 * Force apply
 */
void ClientSession::forceApplyPolicy(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   // Get source and destination
   shared_ptr<Template> templateObject = static_pointer_cast<Template>(FindObjectById(request.getFieldAsUInt32(VID_TEMPLATE_ID), OBJECT_TEMPLATE));
   if (templateObject != nullptr)
   {
      // Check access rights
      if (templateObject->checkAccessRights(m_userId, OBJECT_ACCESS_READ))
      {
         ThreadPoolExecute(g_clientThreadPool, templateObject, &Template::forceApplyPolicyChanges);
         response.setField(VID_RCC, RCC_SUCCESS);
      }
      else  // User doesn't have enough rights on object(s)
      {
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
      }
   }
   else  // No object(s) with given ID
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   sendMessage(response);
}

/**
 * Get list of user agent messages
 */
void ClientSession::getUserAgentNotification(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   if (m_systemAccessRights & SYSTEM_ACCESS_UA_NOTIFICATIONS)
   {
      g_userAgentNotificationListMutex.lock();
      response.setField(VID_UA_NOTIFICATION_COUNT, g_userAgentNotificationList.size());
      int base = VID_UA_NOTIFICATION_BASE;
      for(int i = 0; i < g_userAgentNotificationList.size(); i++, base+=10)
      {
         g_userAgentNotificationList.get(i)->fillMessage(base, &response);
      }
      g_userAgentNotificationListMutex.unlock();
      response.setField(VID_RCC, RCC_SUCCESS);
   }
   else
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
      writeAuditLog(AUDIT_SYSCFG, false, 0, _T("Access denied getting user support application notifications"));
   }

   sendMessage(response);
}

/**
 * Create new user agent message and send to the nodes
 */
void ClientSession::addUserAgentNotification(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   if (m_systemAccessRights & SYSTEM_ACCESS_UA_NOTIFICATIONS)
   {
      IntegerArray<uint32_t> objectList(64, 64);
      request.getFieldAsInt32Array(VID_UA_NOTIFICATION_BASE + 1, &objectList);
      uint32_t rcc = RCC_SUCCESS;
      for (int i = 0; i < objectList.size(); i++)
      {
         shared_ptr<NetObj> object = FindObjectById(objectList.get(i));
         if (object == nullptr)
         {
            rcc = RCC_INVALID_OBJECT_ID;
            break;
         }
         if (!object->checkAccessRights(m_userId, OBJECT_ACCESS_READ))
         {
            rcc = RCC_ACCESS_DENIED;
            writeAuditLog(AUDIT_SYSCFG, false, objectList.get(i), _T("Access denied on user support application notification creation"));
            break;
         }
      }
      if (rcc == RCC_SUCCESS)
      {
         TCHAR tmp[MAX_USER_AGENT_MESSAGE_SIZE];
         UserAgentNotificationItem *uan = CreateNewUserAgentNotification(request.getFieldAsString(VID_UA_NOTIFICATION_BASE, tmp, MAX_USER_AGENT_MESSAGE_SIZE),
               objectList, request.getFieldAsTime(VID_UA_NOTIFICATION_BASE + 2), request.getFieldAsTime(VID_UA_NOTIFICATION_BASE + 3),
               request.getFieldAsBoolean(VID_UA_NOTIFICATION_BASE + 4), m_userId);
         json_t *objData = uan->toJson();
         WriteAuditLogWithJsonValues(AUDIT_OBJECTS, true, m_userId, m_workstation, m_id, uan->getId(), nullptr, objData,
               _T("User support application notification %d created"), uan->getId());
         json_decref(objData);
         uan->decRefCount();
      }
      response.setField(VID_RCC, rcc);
   }
   else
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
      writeAuditLog(AUDIT_SYSCFG, false, 0, _T("Access denied on user support application notification creation"));
   }

   sendMessage(response);
}

/**
 * Recall user user message
 */
void ClientSession::recallUserAgentNotification(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   if (m_systemAccessRights & SYSTEM_ACCESS_UA_NOTIFICATIONS)
   {
      g_userAgentNotificationListMutex.lock();
      UserAgentNotificationItem *uan = nullptr;
      uint32_t objectId = request.getFieldAsUInt32(VID_OBJECT_ID);
      for(int i = 0; i < g_userAgentNotificationList.size(); i++)
      {
         UserAgentNotificationItem *tmp = g_userAgentNotificationList.get(i);
         if(tmp->getId() == objectId)
         {
            if(!tmp->isRecalled() && (tmp->getStartTime() != 0))
            {
               tmp->recall();
               uan = tmp;
               uan->incRefCount();
            }
            break;
         }
      }
      g_userAgentNotificationListMutex.unlock();

      if (uan != nullptr)
      {
         json_t *objData = uan->toJson();
         WriteAuditLogWithJsonValues(AUDIT_OBJECTS, true, m_userId, m_workstation, m_id, uan->getId(), nullptr, objData,
            _T("User support application notification %d recalled"), uan->getId());
         json_decref(objData);
         ThreadPoolExecute(g_clientThreadPool, uan, &UserAgentNotificationItem::processUpdate);
         NotifyClientSessions(NX_NOTIFY_USER_AGENT_MESSAGE_CHANGED, (UINT32)uan->getId());
         response.setField(VID_RCC, RCC_SUCCESS);
      }
      else
      {
         response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
      writeAuditLog(AUDIT_SYSCFG, false, 0, _T("Access denied on user support application notification recall"));
   }

   sendMessage(response);
}

/**
 * Execute SSH command on agent
 * Expected input parameters:
 * VID_OBJECT_ID                 Id of target object (node, interface, sensor, or access point)
 * VID_COMMAND                   Command to execute
 * VID_RECEIVE_OUTPUT            Boolean flag for sending output of command.
 *
 * When the target object is an interface, sensor, or access point, macro expansion uses that
 * source object while the SSH session is opened against the owning node (parent node for
 * interface, gateway node for sensor, controller for access point).
 *
 * Return values:
 * VID_RCC                           Request Completion Code
 */
void ClientSession::executeSshCommand(const NXCPMessage& request)
{
   NXCPMessage msg(CMD_REQUEST_COMPLETED, request.getId());
   shared_ptr<NetObj> sourceObject = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID));
   if (sourceObject == nullptr)
   {
      msg.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
      sendMessage(&msg);
      return;
   }

   shared_ptr<Node> node = GetParentNodeForObjectTool(sourceObject);
   if (node == nullptr)
   {
      // Unsupported object class, or standalone access point / sensor without gateway node
      msg.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
      sendMessage(&msg);
      return;
   }

   Alarm *alarm = FindAlarmById(request.getFieldAsUInt32(VID_ALARM_ID));
   if ((alarm != nullptr) && !alarm->checkContextAccess(*sourceObject, this))
   {
      msg.setField(VID_RCC, RCC_ACCESS_DENIED);
      sendMessage(msg);
      delete alarm;
      return;
   }
   StringMap inputFields;
   int count = request.getFieldAsInt16(VID_NUM_FIELDS);
   if (count > 0)
   {
      uint32_t fieldId = VID_FIELD_LIST_BASE;
      for(int i = 0; i < count; i++)
      {
         TCHAR *name = request.getFieldAsString(fieldId++);
         TCHAR *value = request.getFieldAsString(fieldId++);
         inputFields.setPreallocated(name, value);
      }
   }

   TCHAR *originalActionString = request.getFieldAsString(VID_COMMAND);

   if (sourceObject->checkAccessRights(m_userId, OBJECT_ACCESS_READ) && node->checkAccessRights(m_userId, OBJECT_ACCESS_CONTROL))
   {
      StringBuffer command = sourceObject->expandText(originalActionString, alarm, nullptr, shared_ptr<DCObjectInfo>(), m_loginName, nullptr, nullptr, &inputFields, nullptr);
      uint32_t proxyId = node->getEffectiveSshProxy();
      shared_ptr<Node> proxy = static_pointer_cast<Node>(FindObjectById(proxyId, OBJECT_NODE));
      if (proxy != nullptr)
      {
         shared_ptr<AgentConnectionEx> conn = proxy->createAgentConnection();
         if (conn != nullptr)
         {
            StringList args;
            wchar_t ipAddr[64];
            args.add(node->getIpAddress().toString(ipAddr));
            args.add(node->getSshPort());
            args.add(node->getSshLogin());
            args.add(node->getSshPassword());
            args.add(command);
            args.add(node->getSshKeyId());

            uint32_t rcc;
            bool withOutput = request.getFieldAsBoolean(VID_RECEIVE_OUTPUT);
            if (withOutput)
            {
               ActionExecutionData data(this, request.getId());
               rcc = conn->executeCommand(L"SSH.Command", args, true, ActionExecuteCallback, &data, true);
               if (data.m_streamStarted)
                  data.sendEndOfOutputMarker(rcc);
            }
            else
            {
               rcc = conn->executeCommand(L"SSH.Command", args);
            }
            debugPrintf(4, L"executeSshCommand: rcc=%d", rcc);

            msg.setField(VID_RCC, AgentErrorToRCC(rcc));
            if (rcc == ERR_SUCCESS)
            {
               if (request.getFieldAsInt32(VID_NUM_MASKED_FIELDS) > 0)
               {
                  StringList maskedFields(request, VID_MASKED_FIELD_LIST_BASE, VID_NUM_MASKED_FIELDS);
                  for (int i = 0; i < maskedFields.size(); i++)
                  {
                     inputFields.set(maskedFields.get(i), L"******");
                  }
                  command = sourceObject->expandText(originalActionString, alarm, nullptr, shared_ptr<DCObjectInfo>(), m_loginName, nullptr, nullptr, &inputFields, nullptr);
               }
               // inputFields was already overwritten with ****** for masked entries above (when any are present),
               // so we don't need to pass a separate masked-fields list to BuildAuditInputFieldsString here.
               String inputFieldsLog = BuildAuditInputFieldsString(inputFields, nullptr);
               if (sourceObject->getId() != node->getId())
               {
                  writeAuditLog(AUDIT_OBJECTS, true, node->getId(), L"Executed SSH command \"%s\" on %s:%u as %s (context: %s [%u])%s",
                        command.cstr(), node->getIpAddress().toString(ipAddr), node->getSshPort(), node->getSshLogin().cstr(),
                        sourceObject->getName(), sourceObject->getId(), inputFieldsLog.cstr());
               }
               else
               {
                  writeAuditLog(AUDIT_OBJECTS, true, node->getId(), L"Executed SSH command \"%s\" on %s:%u as %s%s",
                        command.cstr(), node->getIpAddress().toString(ipAddr), node->getSshPort(), node->getSshLogin().cstr(),
                        inputFieldsLog.cstr());
               }
            }
         }
         else
         {
            msg.setField(VID_RCC, RCC_COMM_FAILURE);
         }
      }
      else
      {
         msg.setField(VID_RCC, RCC_INVALID_SSH_PROXY_ID);
      }
   }
   else
   {
      msg.setField(VID_RCC, RCC_ACCESS_DENIED);
      writeAuditLog(AUDIT_OBJECTS, false, node->getId(), L"Access denied on executing SSH command %s", CHECK_NULL_EX(originalActionString));
   }
   delete alarm;
   MemFree(originalActionString);

   // Send response
   sendMessage(&msg);
}

/**
 * Get list of SM-CLP parameters supported by given node
 */
void ClientSession::getSmclpProperties(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID));
   if (object != nullptr)
   {
      if (object->checkAccessRights(m_userId, OBJECT_ACCESS_READ))
      {
         // Same source selection as for agent metric lists: templates and clusters get merged list from all nodes
         StringSet metrics;
         shared_ptr<Node> node;
         switch(GetMetricListSource(*object, &node))
         {
            case MetricListSource::NODE:
               response.setField(VID_RCC, RCC_SUCCESS);
               if (node != nullptr)
                  node->getSmclpMetrics(&metrics);
               break;
            case MetricListSource::ALL_NODES:
               response.setField(VID_RCC, RCC_SUCCESS);
               g_idxNodeById.forEach(
                  [&metrics] (NetObj *object)
                  {
                     static_cast<Node*>(object)->getSmclpMetrics(&metrics);
                     return _CONTINUE;
                  });
               break;
            default:
               response.setField(VID_RCC, RCC_INCOMPATIBLE_OPERATION);
               break;
         }
         response.setField(VID_PROPERTIES, metrics);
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
 * Get list of objects of BACnet device of given node or sensor (sensor's device is read through its gateway node)
 */
void ClientSession::getBACnetDeviceObjects(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID));
   if (object == nullptr)
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
      sendMessage(response);
      return;
   }

   if (!object->checkAccessRights(m_userId, OBJECT_ACCESS_READ_AGENT))
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
      sendMessage(response);
      return;
   }

   ObjectArray<BACnetObjectInfo> objects(64, 64, Ownership::True);
   uint32_t rcc = ReadBACnetDeviceObjects(*object, &objects);
   response.setField(VID_RCC, rcc);
   if (rcc == RCC_SUCCESS)
   {
      response.setField(VID_NUM_ELEMENTS, objects.size());
      uint32_t fieldId = VID_ELEMENT_LIST_BASE;
      for(int i = 0; i < objects.size(); i++, fieldId += 10)
      {
         BACnetObjectInfo *o = objects.get(i);
         response.setField(fieldId, o->id.type);
         response.setField(fieldId + 1, o->id.instance);
         response.setField(fieldId + 2, o->id.toString());
         const wchar_t *typeName = BACnetObjectTypeName(o->id.type);
         response.setField(fieldId + 3, CHECK_NULL_EX(typeName));
         response.setField(fieldId + 4, o->name);
         response.setField(fieldId + 5, o->description);
         response.setField(fieldId + 6, o->units);
         const wchar_t *unitsName = (o->units >= 0) ? BACnetEngineeringUnitsName(o->units) : nullptr;
         response.setField(fieldId + 7, CHECK_NULL_EX(unitsName));
         response.setField(fieldId + 8, o->presentValue);
         response.setField(fieldId + 9, static_cast<int16_t>(GetBACnetObjectDataType(o->id.type)));
      }
   }
   sendMessage(response);
}
