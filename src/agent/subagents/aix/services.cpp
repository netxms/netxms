/*
** NetXMS subagent for AIX
** Copyright (C) 2026 Victor Kirhenshtein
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
** File: services.cpp
**
**/

#include "aix_subagent.h"

/**
 * Service (SRC subsystem) information
 */
struct ServiceInfo
{
   TCHAR name[64];
   TCHAR group[64];
   TCHAR status[32];
   uint32_t pid;
};

/**
 * Service definition from SRC object class
 */
struct ServiceDefinition
{
   TCHAR path[MAX_PATH];
   uid_t uid;
};

/**
 * Check if given string is a valid SRC subsystem name
 */
static bool IsValidServiceName(const TCHAR *name)
{
   if ((name[0] == 0) || (name[0] == _T('-')) || (_tcslen(name) >= 32))
      return false;
   for(const TCHAR *p = name; *p != 0; p++)
   {
      if (!_istalnum(*p) && (*p != _T('_')) && (*p != _T('-')) && (*p != _T('.')))
         return false;
   }
   return true;
}

/**
 * Check if string contains only digits
 */
static bool IsNumber(const TCHAR *s)
{
   if (*s == 0)
      return false;
   for(; *s != 0; s++)
      if (!_istdigit(*s))
         return false;
   return true;
}

/**
 * Parse output of lssrc -a or lssrc -s. Each line after header contains subsystem name, optional group,
 * optional PID, and status separated by spaces.
 */
static void ParseServiceStatus(const StringList& output, StructArray<ServiceInfo> *services)
{
   for(int i = 0; i < output.size(); i++)
   {
      const TCHAR *line = output.get(i);
      if (!_tcsncmp(line, _T("Subsystem"), 9))
         continue;   // header

      StringList tokens = String(line).split(_T(" "), true);
      for(int j = tokens.size() - 1; j >= 0; j--)
         if (*tokens.get(j) == 0)
            tokens.remove(j);
      if (tokens.size() < 2)
         continue;

      ServiceInfo info;
      memset(&info, 0, sizeof(info));
      _tcslcpy(info.name, tokens.get(0), 64);
      _tcslcpy(info.status, tokens.get(tokens.size() - 1), 32);
      if (tokens.size() >= 4)
      {
         _tcslcpy(info.group, tokens.get(1), 64);
         info.pid = _tcstoul(tokens.get(2), nullptr, 10);
      }
      else if (tokens.size() == 3)
      {
         if (IsNumber(tokens.get(1)))
            info.pid = _tcstoul(tokens.get(1), nullptr, 10);
         else
            _tcslcpy(info.group, tokens.get(1), 64);
      }
      services->add(info);
   }
}

/**
 * Read status of all services (or one service if name is given). Returns false if lssrc cannot be executed
 * or failed (for single service it means that service does not exist).
 */
static bool ReadServices(StructArray<ServiceInfo> *services, const TCHAR *name = nullptr)
{
   TCHAR command[128];
   if (name != nullptr)
      _sntprintf(command, 128, _T("['/usr/bin/lssrc','-s','%s']"), name);
   else
      _tcscpy(command, _T("['/usr/bin/lssrc','-a']"));

   LineOutputProcessExecutor executor(command);
   if (!executor.execute())
   {
      nxlog_debug_tag(AIX_DEBUG_TAG, 5, _T("ReadServices: cannot execute lssrc"));
      return false;
   }
   if (!executor.waitForCompletion(30000))
   {
      nxlog_debug_tag(AIX_DEBUG_TAG, 5, _T("ReadServices: lssrc timed out"));
      return false;
   }
   if (executor.getExitCode() != 0)
   {
      nxlog_debug_tag(AIX_DEBUG_TAG, 5, _T("ReadServices: lssrc failed (exit code %u)"), executor.getExitCode());
      return false;
   }
   ParseServiceStatus(executor.getData(), services);
   return true;
}

/**
 * Read service definitions (lssrc -S). Key is subsystem name.
 */
static void ReadServiceDefinitions(StringObjectMap<ServiceDefinition> *definitions)
{
   LineOutputProcessExecutor executor(_T("['/usr/bin/lssrc','-S']"));
   if (!executor.execute() || !executor.waitForCompletion(30000))
      return;

   const StringList& output = executor.getData();
   for(int i = 0; i < output.size(); i++)
   {
      const TCHAR *line = output.get(i);
      if (line[0] == _T('#'))
         continue;

      // subsysname:synonym:cmdargs:path:uid:...
      StringList parts = String(line).split(_T(":"));
      if (parts.size() < 5)
         continue;

      auto d = new ServiceDefinition();
      _tcslcpy(d->path, parts.get(3), MAX_PATH);
      d->uid = static_cast<uid_t>(_tcstoul(parts.get(4), nullptr, 10));
      definitions->set(parts.get(0), d);
   }
}

/**
 * Convert SRC status to service state as reported by Windows and systemd based agents
 */
static const TCHAR *ServiceStateText(const TCHAR *status)
{
   if (!_tcsicmp(status, _T("active")))
      return _T("Running");
   if (!_tcsicmp(status, _T("inoperative")))
      return _T("Stopped");
   if (!_tcsicmp(status, _T("stopping")))
      return _T("Stop Pending");
   return status;
}

/**
 * Handler for System.Services list
 */
LONG H_ServiceList(const TCHAR *cmd, const TCHAR *arg, StringList *value, AbstractCommSession *session)
{
   StructArray<ServiceInfo> services;
   if (!ReadServices(&services))
      return SYSINFO_RC_ERROR;
   for(int i = 0; i < services.size(); i++)
      value->add(services.get(i)->name);
   return SYSINFO_RC_SUCCESS;
}

/**
 * Handler for System.Services table
 */
LONG H_ServiceTable(const TCHAR *cmd, const TCHAR *arg, Table *value, AbstractCommSession *session)
{
   StructArray<ServiceInfo> services;
   if (!ReadServices(&services))
      return SYSINFO_RC_ERROR;

   StringObjectMap<ServiceDefinition> definitions(Ownership::True);
   ReadServiceDefinitions(&definitions);

   value->addColumn(_T("NAME"), DCI_DT_STRING, _T("Name"), true);
   value->addColumn(_T("DISPNAME"), DCI_DT_STRING, _T("Display name"));
   value->addColumn(_T("TYPE"), DCI_DT_STRING, _T("Type"));
   value->addColumn(_T("STATE"), DCI_DT_STRING, _T("State"));
   value->addColumn(_T("STARTUP"), DCI_DT_STRING, _T("Startup"));
   value->addColumn(_T("RUN_AS"), DCI_DT_STRING, _T("Run As"));
   value->addColumn(_T("PID"), DCI_DT_UINT, _T("PID"));
   value->addColumn(_T("BINARY"), DCI_DT_STRING, _T("Binary"));
   value->addColumn(_T("DEPENDENCIES"), DCI_DT_STRING, _T("Dependencies"));
   value->addColumn(_T("GROUP"), DCI_DT_STRING, _T("Group"));

   for(int i = 0; i < services.size(); i++)
   {
      ServiceInfo *info = services.get(i);
      value->addRow();
      value->set(0, info->name);
      value->set(1, info->name);
      value->set(2, _T("Own"));
      value->set(3, ServiceStateText(info->status));
      if (info->pid != 0)
         value->set(6, info->pid);
      value->set(9, info->group);

      ServiceDefinition *d = definitions.get(info->name);
      if (d != nullptr)
      {
         value->set(7, d->path);
         char userName[256];
         if (GetUserNameById(d->uid, userName, sizeof(userName)))
            value->set(5, userName);
      }
   }
   return SYSINFO_RC_SUCCESS;
}

/**
 * Handler for System.ServiceState parameter. Returns 0 for running service, 5 for stopping service, 6 for stopped service,
 * and 255 for any other state.
 */
LONG H_ServiceState(const TCHAR *cmd, const TCHAR *arg, TCHAR *value, AbstractCommSession *session)
{
   TCHAR name[64];
   if (!AgentGetParameterArg(cmd, 1, name, 64) || !IsValidServiceName(name))
      return SYSINFO_RC_UNSUPPORTED;

   StructArray<ServiceInfo> services;
   if (!ReadServices(&services, name) || services.isEmpty())
      return SYSINFO_RC_NO_SUCH_INSTANCE;

   const TCHAR *status = services.get(0)->status;
   int state;
   if (!_tcsicmp(status, _T("active")))
      state = 0;
   else if (!_tcsicmp(status, _T("stopping")))
      state = 5;
   else if (!_tcsicmp(status, _T("inoperative")))
      state = 6;
   else
      state = 255;
   ret_int(value, state);
   return SYSINFO_RC_SUCCESS;
}

/**
 * Execute SRC command for given subsystem
 */
static uint32_t ExecuteSRCCommand(const TCHAR *command, const TCHAR *name)
{
   TCHAR cmdLine[256];
   _sntprintf(cmdLine, 256, _T("['%s','-s','%s']"), command, name);
   nxlog_debug_tag(AIX_DEBUG_TAG, 4, _T("Executing service control command %s"), cmdLine);
   ProcessExecutor executor(cmdLine);
   if (!executor.execute())
      return ERR_EXEC_FAILED;
   if (!executor.waitForCompletion(60000))
      return ERR_REQUEST_TIMEOUT;
   return (executor.getExitCode() == 0) ? ERR_SUCCESS : ERR_EXEC_FAILED;
}

/**
 * Handler for service control actions
 */
uint32_t H_ServiceControl(const shared_ptr<ActionExecutionContext>& context)
{
   if (!context->hasArgs())
      return ERR_BAD_ARGUMENTS;

   const TCHAR *name = context->getArg(0);
   if ((name == nullptr) || !IsValidServiceName(name))
      return ERR_BAD_ARGUMENTS;

   StructArray<ServiceInfo> services;
   if (!ReadServices(&services, name) || services.isEmpty())
      return ERR_BAD_ARGUMENTS;

   switch(*context->getData<TCHAR>())
   {
      case 'L':
         return ExecuteSRCCommand(_T("/usr/bin/refresh"), name);
      case 'S':
         return ExecuteSRCCommand(_T("/usr/bin/startsrc"), name);
      case 'T':
         return ExecuteSRCCommand(_T("/usr/bin/stopsrc"), name);
      case 'R':
         break;
      default:
         return ERR_BAD_ARGUMENTS;
   }

   // Restart: stop (if running), wait for subsystem to become inoperative, then start
   if (_tcsicmp(services.get(0)->status, _T("inoperative")))
   {
      uint32_t rcc = ExecuteSRCCommand(_T("/usr/bin/stopsrc"), name);
      if (rcc != ERR_SUCCESS)
         return rcc;

      bool stopped = false;
      for(int i = 0; (i < 60) && !stopped; i++)
      {
         ThreadSleepMs(500);
         services.clear();
         stopped = ReadServices(&services, name) && !services.isEmpty() && !_tcsicmp(services.get(0)->status, _T("inoperative"));
      }
      if (!stopped)
      {
         nxlog_debug_tag(AIX_DEBUG_TAG, 4, _T("Subsystem %s did not stop within 30 seconds"), name);
         return ERR_REQUEST_TIMEOUT;
      }
   }
   return ExecuteSRCCommand(_T("/usr/bin/startsrc"), name);
}
