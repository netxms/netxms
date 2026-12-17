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
** File: session_scripts.cpp
**
**/

#include "nxcore.h"

/**
 * Send script list
 */
void ClientSession::sendScriptList(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   if (m_systemAccessRights & SYSTEM_ACCESS_MANAGE_SCRIPTS)
   {
      GetServerScriptLibrary()->fillMessage(&response);
      response.setField(VID_RCC, RCC_SUCCESS);;
   }
   else
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
   }
   sendMessage(response);
}

/**
 * Send script
 */
void ClientSession::sendScript(const NXCPMessage& request)
{
   NXCPMessage msg(CMD_REQUEST_COMPLETED, request.getId());

   if (m_systemAccessRights & SYSTEM_ACCESS_MANAGE_SCRIPTS)
   {
      uint32_t id = request.getFieldAsUInt32(VID_SCRIPT_ID);
      shared_ptr<NXSL_LibraryScript> script = GetServerScriptLibrary()->findScript(id);
      if (script != nullptr)
         script->fillMessage(&msg);
      else
         msg.setField(VID_RCC, RCC_INVALID_SCRIPT_ID);
   }
   else
   {
      msg.setField(VID_RCC, RCC_ACCESS_DENIED);
   }

   sendMessage(&msg);
}

/**
 * Update script in library
 */
void ClientSession::updateScript(const NXCPMessage& request)
{
   NXCPMessage msg(CMD_REQUEST_COMPLETED, request.getId());
   if (m_systemAccessRights & SYSTEM_ACCESS_MANAGE_SCRIPTS)
   {
      uint32_t scriptId = 0;
      msg.setField(VID_RCC, UpdateScript(request, &scriptId, this));
      msg.setField(VID_SCRIPT_ID, scriptId);
   }
   else
   {
      msg.setField(VID_RCC, RCC_ACCESS_DENIED);
      TCHAR scriptName[MAX_DB_STRING];
      request.getFieldAsString(VID_NAME, scriptName, MAX_DB_STRING);
      uint32_t scriptId = ResolveScriptName(scriptName);
      if (scriptId == 0)
         writeAuditLog(AUDIT_SYSCFG, false, 0, _T("Access denied on creating library script %s"), scriptName);
      else
         writeAuditLog(AUDIT_SYSCFG, false, 0, _T("Access denied on updating library script %s [%u]"), scriptName, scriptId);
   }
   sendMessage(&msg);
}

/**
 * Rename script
 */
void ClientSession::renameScript(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   if (m_systemAccessRights & SYSTEM_ACCESS_MANAGE_SCRIPTS)
   {
      uint32_t scriptId = request.getFieldAsUInt32(VID_SCRIPT_ID);
      TCHAR oldName[MAX_DB_STRING];
      if (GetScriptName(scriptId, oldName, MAX_DB_STRING))
      {
         TCHAR newName[MAX_DB_STRING];
         request.getFieldAsString(VID_NAME, newName, MAX_DB_STRING);
         uint32_t rcc = RenameScript(scriptId, newName);
         response.setField(VID_RCC, rcc);
         if (rcc == RCC_SUCCESS)
         {
            writeAuditLog(AUDIT_SYSCFG, true, 0, _T("Library script with ID %u renamed from %s to %s"), scriptId, oldName, newName);
         }
      }
      else
      {
         response.setField(VID_RCC, RCC_INVALID_SCRIPT_ID);
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
      TCHAR newName[MAX_DB_STRING];
      writeAuditLog(AUDIT_SYSCFG, false, 0, _T("Access denied on renaming library script with ID %u to %s"),
               request.getFieldAsUInt32(VID_SCRIPT_ID), request.getFieldAsString(VID_NAME, newName, MAX_DB_STRING));
   }
   sendMessage(response);
}

/**
 * Delete script from library
 */
void ClientSession::deleteScript(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   uint32_t scriptId = request.getFieldAsUInt32(VID_SCRIPT_ID);
   if (m_systemAccessRights & SYSTEM_ACCESS_MANAGE_SCRIPTS)
   {
      TCHAR scriptName[MAX_DB_STRING];
      if (GetScriptName(scriptId, scriptName, MAX_DB_STRING))
      {
         uint32_t rcc = DeleteScript(scriptId);
         response.setField(VID_RCC, rcc);
         if (rcc == RCC_SUCCESS)
         {
            writeAuditLog(AUDIT_SYSCFG, true, 0, _T("Library script [%u] deleted"), scriptId);
         }
      }
      else
      {
         response.setField(VID_RCC, RCC_INVALID_SCRIPT_ID);
      }
   }
   else
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
      TCHAR scriptName[MAX_DB_STRING];
      if (!GetScriptName(scriptId, scriptName, MAX_DB_STRING))
         _tcscpy(scriptName, _T("<unknown>"));
      writeAuditLog(AUDIT_SYSCFG, false, 0, _T("Access denied on deleting library script %s [%u]"), scriptName, scriptId);
   }
   sendMessage(response);
}

/**
 * Get recursive script dependencies (use/import) for given script IDs
 */
void ClientSession::getScriptDependencies(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   if (!checkSystemAccessRights(SYSTEM_ACCESS_MANAGE_SCRIPTS))
   {
      response.setField(VID_RCC, RCC_ACCESS_DENIED);
      sendMessage(response);
      return;
   }

   StringSet dependencies;
   uint32_t count = request.getFieldAsUInt32(VID_NUM_SCRIPTS);
   uint32_t fieldId = VID_SCRIPT_LIST_BASE;
   for (uint32_t i = 0; i < count; i++)
   {
      uint32_t scriptId = static_cast<uint32_t>(request.getFieldAsUInt64(fieldId++));
      TCHAR name[256];
      if (GetScriptName(scriptId, name, 256))
      {
         AddScriptDependencies(&dependencies, name);
      }
   }
   response.setField(VID_NUM_SCRIPTS, static_cast<uint32_t>(dependencies.size()));
   fieldId = VID_SCRIPT_LIST_BASE;
   dependencies.forEach(
      [&response, &fieldId](const TCHAR *name) -> bool
      {
         response.setField(fieldId++, ResolveScriptName(name));
         response.setField(fieldId++, name);
         return true;
      });
   response.setField(VID_RCC, RCC_SUCCESS);

   sendMessage(response);
}

/**
 * Compile script
 */
void ClientSession::compileScript(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   char *source = request.getFieldAsUtf8String(VID_SCRIPT);
   if (source != nullptr)
   {
      NXSL_CompilationDiagnostic diag;
      NXSL_ServerEnv env;
      NXSL_Program *script = NXSLCompile(source, &env, &diag);
      if (script != nullptr)
      {
         response.setField(VID_COMPILATION_STATUS, true);
         if (request.getFieldAsBoolean(VID_SERIALIZE))
         {
            ByteStream bs;
            script->serialize(bs);

            size_t size;
            const BYTE *code = bs.buffer(&size);
            response.setField(VID_SCRIPT_CODE, code, size);
         }
         delete script;
      }
      else
      {
         response.setField(VID_COMPILATION_STATUS, false);
         response.setField(VID_ERROR_TEXT, diag.errorText);
         response.setField(VID_ERROR_LINE, diag.errorLineNumber);
      }

      if (!diag.warnings.isEmpty())
      {
         response.setField(VID_NUM_WARNINGS, diag.warnings.size());
         uint32_t fieldId = VID_WARNING_LIST_BASE;
         for(NXSL_CompilationWarning *w : diag.warnings)
         {
            response.setField(fieldId++, w->lineNumber);
            response.setField(fieldId++, w->message);
            fieldId += 8;
         }
      }

      response.setField(VID_RCC, RCC_SUCCESS);
      MemFree(source);
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_ARGUMENT);
   }

   sendMessage(response);
}

/**
 * Execute script in object's context
 */
void ClientSession::executeScript(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   bool success = false;
   bool developmentMode = request.getFieldAsBoolean(VID_DEVELOPMENT_MODE);
   NXSL_VM *vm = nullptr;
   uint32_t executorId;

   // Get node id and check object class and access rights
   shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID));
   if (object != nullptr)
   {
      TCHAR *script = request.getFieldAsString(VID_SCRIPT);
      if (object->checkAccessRights(m_userId, OBJECT_ACCESS_EXECUTE_SCRIPT))
      {
         if (script != nullptr)
         {
            NXSL_CompilationDiagnostic diag;
            vm = NXSLCompileAndCreateVM(script, new NXSL_ClientSessionEnv(this, &response), &diag);
            if (vm != nullptr)
            {
               m_scriptExecutorsLock.lock();
               executorId = m_scriptExecutorId++;
               m_scriptExecutors.set(executorId, vm);
               m_scriptExecutorsLock.unlock();

               SetupServerScriptVM(vm, object, shared_ptr<DCObjectInfo>());
               vm->setSecurityContext(new NXSL_UserSecurityContext(this));
               response.setField(VID_RCC, RCC_SUCCESS);
               response.setField(VID_PROCESS_ID, executorId);
               sendMessage(response);
               success = true;
               writeAuditLogWithValues(AUDIT_OBJECTS, true, object->getId(), nullptr, script, 'T', _T("Executed ad-hoc script for object %s [%u]"), object->getName(), object->getId());

               if (developmentMode && !diag.warnings.isEmpty())
               {
                  response.setCode(CMD_EXECUTE_SCRIPT_UPDATE);

                  TCHAR message[1024];
                  for(NXSL_CompilationWarning *w : diag.warnings)
                  {
                     _sntprintf(message, 1024, _T("Compilation warning in line %d: %s\n"), w->lineNumber, w->message.cstr());
                     response.setField(VID_MESSAGE, message);
                     response.setField(VID_RCC, RCC_SUCCESS);
                     sendMessage(response);
                  }
               }
            }
            else
            {
               response.setField(VID_RCC, RCC_NXSL_COMPILATION_ERROR);
               response.setField(VID_ERROR_TEXT, diag.errorText);
            }
         }
         else
         {
            response.setField(VID_RCC, RCC_INVALID_ARGUMENT);
         }
      }
      else  // User doesn't have rights for ad-hoc script execution on object
      {
         writeAuditLogWithValues(AUDIT_OBJECTS, false, object->getId(), nullptr, script, 'T', _T("Access denied on ad-hoc script execution for object %s [%u]"), object->getName(), object->getId());
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
      }
      MemFree(script);
   }
   else  // No object with given ID
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   // start execution
   if (success)
   {
      response.setCode(CMD_EXECUTE_SCRIPT_UPDATE);

      int count = request.getFieldAsInt16(VID_NUM_FIELDS);
      ObjectRefArray<NXSL_Value> sargs(count, 1);
      if (request.isFieldExist(VID_PARAMETER))
      {
         TCHAR parameters[1024];
         request.getFieldAsString(VID_PARAMETER, parameters, 1024);
         TCHAR *p = parameters;
         ParseValueList(vm, &p, sargs, false);
      }
      else if (count > 0)
      {
         uint32_t fieldId = VID_FIELD_LIST_BASE;
         for(int i = 0; i < count; i++)
         {
            SharedString value = request.getFieldAsSharedString(fieldId++);
            sargs.add(vm->createValue(value));
         }
      }

      if (vm->run(sargs))
      {
         wchar_t buffer[1024];
         const wchar_t *value = vm->getResult()->getValueAsCString();
         _sntprintf(buffer, 1024, L"\n\n*** FINISHED ***\n\nResult: %s\n\n", CHECK_NULL(value));
         buffer[1023] = 0;
         response.setField(VID_MESSAGE, buffer);
         response.setField(VID_RCC, RCC_SUCCESS);
         response.setEndOfSequence();
         sendMessage(response);

         if (request.getFieldAsBoolean(VID_RESULT_AS_MAP))
         {
            response.setCode(CMD_SCRIPT_EXECUTION_RESULT);
            NXSL_Value *result = vm->getResult();
            StringMap map;
            if (result->isHashMap())
            {
               result->getValueAsHashMap()->toStringMap(&map);
            }
            else if (result->isArray())
            {
               NXSL_Array *a = result->getValueAsArray();
               for(int i = 0; i < a->size(); i++)
               {
                  NXSL_Value *e = a->getByPosition(i);
                  wchar_t key[16];
                  IntegerToString(i + 1, key);
                  if (e->isHashMap())
                  {
                     json_t *json = e->toJson();
                     char *jsonText = json_dumps(json, 0);
                     map.setPreallocated(MemCopyString(key), TStringFromUTF8String(jsonText));
                     MemFree(jsonText);
                     json_decref(json);
                  }
                  else
                  {
                     map.set(key, e->getValueAsCString());
                  }
               }
            }
            else
            {
               map.set(L"1", result->getValueAsCString());
            }
            map.fillMessage(&response, VID_ELEMENT_LIST_BASE, VID_NUM_ELEMENTS);
            sendMessage(response);
         }
      }
      else
      {
         response.setField(VID_ERROR_TEXT, vm->getErrorText());
         response.setField(VID_RCC, RCC_NXSL_EXECUTION_ERROR);
         response.setEndOfSequence();
         sendMessage(response);

         if (!developmentMode)
            ReportScriptError(SCRIPT_CONTEXT_CLIENT, object.get(), 0, vm->getErrorText(), L"ClientSession::executeScript");
      }

      m_scriptExecutorsLock.lock();
      m_scriptExecutors.remove(executorId);
      m_scriptExecutorsLock.unlock();
      delete vm;
   }
   else
   {
      sendMessage(response);
   }
}

/**
 * Execute library script in object's context
 */
void ClientSession::executeLibraryScript(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   bool success = false;
   NXSL_VM *vm = nullptr;
   StringList *args = nullptr;
   uint32_t executorId;
   bool withOutput = request.getFieldAsBoolean(VID_RECEIVE_OUTPUT);

   // Get node id and check object class and access rights
   shared_ptr<NetObj> object = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID));
   wchar_t *script = request.getFieldAsString(VID_SCRIPT);
   MutableString maskedScript = script;
   MutableString inputFieldsAudit;
   if (object != nullptr)
   {
      if ((object->getObjectClass() == OBJECT_NODE) ||
          (object->getObjectClass() == OBJECT_CLUSTER) ||
          (object->getObjectClass() == OBJECT_MOBILEDEVICE) ||
          (object->getObjectClass() == OBJECT_CHASSIS) ||
          (object->getObjectClass() == OBJECT_COLLECTOR) ||
          (object->getObjectClass() == OBJECT_CONTAINER) ||
          (object->getObjectClass() == OBJECT_FACILITY) ||
          (object->getObjectClass() == OBJECT_POWERDOMAIN) ||
          (object->getObjectClass() == OBJECT_COOLINGZONE) || (object->getObjectClass() == OBJECT_ROOM) ||
          (object->getObjectClass() == OBJECT_ZONE) ||
          (object->getObjectClass() == OBJECT_SUBNET) ||
          (object->getObjectClass() == OBJECT_SENSOR) ||
          (object->getObjectClass() == OBJECT_INTERFACE) ||
          (object->getObjectClass() == OBJECT_ACCESSPOINT))
      {
         if (object->checkAccessRights(m_userId, OBJECT_ACCESS_CONTROL))
         {
            if (script != nullptr)
            {
               StringMap inputFields;
               int count = request.getFieldAsInt16(VID_NUM_FIELDS);
               if (count > 0)
               {
                  uint32_t fieldId = VID_FIELD_LIST_BASE;
                  for(int i = 0; i < count; i++)
                  {
                     wchar_t *name = request.getFieldAsString(fieldId++);
                     wchar_t *value = request.getFieldAsString(fieldId++);
                     inputFields.setPreallocated(name, value);
                  }
               }

               Alarm *alarm;
               if (object->isEventSource())
               {
                  alarm = FindAlarmById(request.getFieldAsUInt32(VID_ALARM_ID));
                  if ((alarm != nullptr) && !object->checkAccessRights(m_userId, OBJECT_ACCESS_READ_ALARMS) && !alarm->checkCategoryAccess(this))
                  {
                     response.setField(VID_RCC, RCC_ACCESS_DENIED);
                     sendMessage(response);
                     delete alarm;
                     return;
                  }
               }
               else
               {
                  alarm = nullptr;
               }

               String expScript = object->expandText(script, alarm, nullptr, shared_ptr<DCObjectInfo>(), m_loginName, nullptr, nullptr, &inputFields, nullptr);
               if (request.getFieldAsInt32(VID_NUM_MASKED_FIELDS) > 0)
               {
                  StringList maskedFields(request, VID_MASKED_FIELD_LIST_BASE, VID_NUM_MASKED_FIELDS);
                  StringMap maskedInputFields(inputFields);
                  for (int i = 0; i < maskedFields.size(); i++)
                  {
                     maskedInputFields.set(maskedFields.get(i), _T("******"));
                  }
                  maskedScript = object->expandText(script, alarm, nullptr, shared_ptr<DCObjectInfo>(), m_loginName, nullptr, nullptr, &maskedInputFields, nullptr);
                  inputFieldsAudit = BuildAuditInputFieldsString(inputFields, &maskedFields);
               }
               else
               {
                  maskedScript = expScript;
                  inputFieldsAudit = BuildAuditInputFieldsString(inputFields, nullptr);
               }
               MemFree(script);
               script = MemCopyString(expScript);
               delete alarm;

               args = ParseCommandLine(script);
               if (args->size() > 0)
               {
                  NXSL_Environment *env = withOutput ? new NXSL_ClientSessionEnv(this, &response) : new NXSL_ServerEnv();
                  vm = GetServerScriptLibrary()->createVM(args->get(0), env);
                  if (vm != nullptr)
                  {
                     m_scriptExecutorsLock.lock();
                     executorId = m_scriptExecutorId++;
                     m_scriptExecutors.set(executorId, vm);
                     m_scriptExecutorsLock.unlock();

                     SetupServerScriptVM(vm, object, shared_ptr<DCObjectInfo>());
                     vm->setSecurityContext(new NXSL_UserSecurityContext(this));
                     vm->setGlobalVariable("$INPUT", vm->createValue(new NXSL_HashMap(vm, &inputFields)));
                     response.setField(VID_RCC, RCC_SUCCESS);
                     response.setField(VID_PROCESS_ID, executorId);
                     sendMessage(response);
                     success = true;
                  }
                  else
                  {
                     response.setField(VID_RCC, RCC_INVALID_SCRIPT_NAME);
                  }
               }
               else
               {
                  response.setField(VID_RCC, RCC_INVALID_ARGUMENT);
               }
            }
            else
            {
               response.setField(VID_RCC, RCC_INVALID_ARGUMENT);
            }
         }
         else  // User doesn't have CONTROL rights on object
         {
			   writeAuditLog(AUDIT_OBJECTS, false, object->getId(), _T("Access denied on executing library script \"%s\" on object %s [%u]"),
                  CHECK_NULL(script), object->getName(), object->getId());
            response.setField(VID_RCC, RCC_ACCESS_DENIED);
         }
      }
      else     // Object is not a node
      {
         response.setField(VID_RCC, RCC_INCOMPATIBLE_OPERATION);
      }
   }
   else  // No object with given ID
   {
      response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }

   // start execution
   if (success)
   {
      writeAuditLog(AUDIT_OBJECTS, true, object->getId(), _T("Executed library script \"%s\" for object %s [%u]%s"),
            maskedScript.cstr(), object->getName(), object->getId(), inputFieldsAudit.cstr());

      ObjectRefArray<NXSL_Value> sargs(args->size() - 1, 1);
      for(int i = 1; i < args->size(); i++)
         sargs.add(vm->createValue(args->get(i)));
      response.setCode(CMD_EXECUTE_SCRIPT_UPDATE);

      if (vm->run(sargs))
      {
         if (withOutput)
         {
            wchar_t buffer[1024];
            const wchar_t *value = vm->getResult()->getValueAsCString();
            nx_swprintf(buffer, 1024, L"\n\n*** FINISHED ***\n\nResult: %s\n\n", CHECK_NULL(value));
            response.setField(VID_MESSAGE, buffer);
         }
         response.setField(VID_RCC, RCC_SUCCESS);
         response.setEndOfSequence();
         sendMessage(response);
      }
      else
      {
         response.setField(VID_ERROR_TEXT, vm->getErrorText());
         response.setField(VID_RCC, RCC_NXSL_EXECUTION_ERROR);
         response.setEndOfSequence();
         sendMessage(response);

         if (!request.getFieldAsBoolean(VID_DEVELOPMENT_MODE))
            ReportScriptError(SCRIPT_CONTEXT_CLIENT, object.get(), 0, vm->getErrorText(), script);
      }

      m_scriptExecutorsLock.lock();
      m_scriptExecutors.remove(executorId);
      m_scriptExecutorsLock.unlock();
      delete vm;
   }
   else
   {
      sendMessage(response);
   }

   MemFree(script);
   delete args;
}

/**
 * Execute dashboard script
 */
void ClientSession::executeDashboardScript(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());

   bool success = false;
   NXSL_VM *vm = nullptr;
   uint32_t executorId;

   shared_ptr<NetObj> contextObject = FindObjectById(request.getFieldAsUInt32(VID_OBJECT_ID));
   shared_ptr<NetObj> dashboard = FindObjectById(request.getFieldAsUInt32(VID_DASHBOARD_ID), { OBJECT_DASHBOARD, OBJECT_DASHBOARDTEMPLATE });
   int elementIndex = request.getFieldAsInt32(VID_ELEMENT_INDEX);
   if (dashboard != nullptr && contextObject != nullptr)
   {
      if ((contextObject->checkAccessRights(m_userId, OBJECT_ACCESS_READ) ||
               (contextObject->checkAccessRights(m_userId, OBJECT_ACCESS_DELEGATED_READ) &&
               static_cast<Dashboard&>(*dashboard).isElementContextObject(elementIndex, contextObject->getId()))) &&
               dashboard->checkAccessRights(m_userId, OBJECT_ACCESS_READ))
      {
         String script = static_cast<Dashboard&>(*dashboard).getElementScript(elementIndex);
         if (!script.isEmpty())
         {
            NXSL_CompilationDiagnostic diag;
            vm = NXSLCompileAndCreateVM(script, new NXSL_ClientSessionEnv(this, &response), &diag);
            if (vm != nullptr)
            {
               m_scriptExecutorsLock.lock();
               executorId = m_scriptExecutorId++;
               m_scriptExecutors.set(executorId, vm);
               m_scriptExecutorsLock.unlock();

               SetupServerScriptVM(vm, contextObject, shared_ptr<DCObjectInfo>());
               vm->setSecurityContext(new NXSL_UserSecurityContext(this));
               response.setField(VID_RCC, RCC_SUCCESS);
               success = true;
               writeAuditLogWithValues(AUDIT_OBJECTS, true, contextObject->getId(), nullptr, script, 'T', _T("Executed %s [%u] dashboard element %d script for object %s [%u]"), dashboard->getName(), dashboard->getId(), elementIndex, contextObject->getName(), contextObject->getId());
            }
            else
            {
               response.setField(VID_RCC, RCC_NXSL_COMPILATION_ERROR);
               response.setField(VID_ERROR_TEXT, diag.errorText);
            }
         }
         else
         {
            response.setField(VID_RCC, RCC_INVALID_ARGUMENT);
         }
      }
      else  // User doesn't have READ rights on object
      {
         if (contextObject->checkAccessRights(m_userId, OBJECT_ACCESS_READ))
            writeAuditLog(AUDIT_OBJECTS, false, contextObject->getId(), _T("Access denied on dashboard script execution for context object %s [%u]"), contextObject->getName(), contextObject->getId());
         if (dashboard->checkAccessRights(m_userId, OBJECT_ACCESS_READ))
            writeAuditLog(AUDIT_OBJECTS, false, dashboard->getId(), _T("Access denied on dashboard script execution for dashboard %s [%u]"), dashboard->getName(), dashboard->getId());
         response.setField(VID_RCC, RCC_ACCESS_DENIED);
      }
   }
   else  // No object with given ID
   {
     response.setField(VID_RCC, RCC_INVALID_OBJECT_ID);
   }
   sendMessage(response);

   // start execution
   if (success)
   {
      response.setCode(CMD_SCRIPT_EXECUTION_RESULT);
      if (vm->run())
      {
         NXSL_Value *result = vm->getResult();
         StringMap map;
         if (result->isHashMap())
         {
            result->getValueAsHashMap()->toStringMap(&map);
         }
         else if (result->isArray())
         {
            NXSL_Array *a = result->getValueAsArray();
            for(int i = 0; i < a->size(); i++)
            {
               NXSL_Value *e = a->getByPosition(i);
               wchar_t key[16];
               IntegerToString(i + 1, key);
               if (e->isHashMap())
               {
                  json_t *json = e->toJson();
                  char *jsonText = json_dumps(json, 0);
                  map.setPreallocated(MemCopyString(key), TStringFromUTF8String(jsonText));
                  MemFree(jsonText);
                  json_decref(json);
               }
               else
               {
                  map.set(key, e->getValueAsCString());
               }
            }
         }
         else
         {
            map.set(L"1", result->getValueAsCString());
         }
         map.fillMessage(&response, VID_ELEMENT_LIST_BASE, VID_NUM_ELEMENTS);
      }
      else
      {
         response.setField(VID_ERROR_TEXT, vm->getErrorText());
         response.setField(VID_RCC, RCC_NXSL_EXECUTION_ERROR);
      }
      sendMessage(response);

     m_scriptExecutorsLock.lock();
     m_scriptExecutors.remove(executorId);
     m_scriptExecutorsLock.unlock();
     delete vm;
   }
}

/**
 * Stop running script
 */
void ClientSession::stopScript(const NXCPMessage& request)
{
   NXCPMessage response(CMD_REQUEST_COMPLETED, request.getId());
   m_scriptExecutorsLock.lock();
   NXSL_VM *vm = m_scriptExecutors.get(request.getFieldAsUInt32(VID_PROCESS_ID));
   if (vm != nullptr)
   {
      vm->stop();
      response.setField(VID_RCC, RCC_SUCCESS);
   }
   else
   {
      response.setField(VID_RCC, RCC_INVALID_SCRIPT_ID);
   }
   m_scriptExecutorsLock.unlock();
   sendMessage(response);
}
