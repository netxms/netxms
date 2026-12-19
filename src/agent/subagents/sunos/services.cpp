/*
** NetXMS subagent for SunOS/Solaris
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

#include "sunos_subagent.h"

/**
 * SMF service instance
 */
struct ServiceInfo
{
   TCHAR fmri[256];
   TCHAR description[256];
   TCHAR state[32];
   TCHAR nextState[32];
   int contract;  // -1 if service has no contract
};

/**
 * Check if given string can be passed to svcs and svcadm as service name (FMRI or its abbreviation, no patterns)
 */
static bool IsValidServiceName(const TCHAR *name)
{
   if ((name[0] == 0) || (name[0] == _T('-')) || (_tcslen(name) >= 256))
      return false;
   for(const TCHAR *p = name; *p != 0; p++)
   {
      if (!_istalnum(*p) && (_tcschr(_T("_-./:,+@"), *p) == nullptr))
         return false;
   }
   return true;
}

/**
 * Read service instances with svcs command. If name is given, only instances matching that name are read.
 */
static bool ReadServices(StructArray<ServiceInfo> *services, const TCHAR *name = nullptr)
{
   StringBuffer command(_T("['/usr/bin/svcs','-H','-o','state,nstate,ctid,fmri,desc'"));
   if (name != nullptr)
   {
      command.append(_T(",'"));
      command.append(name);
      command.append(_T("'"));
   }
   else
   {
      command.append(_T(",'-a'"));
   }
   command.append(_T("]"));

   LineOutputProcessExecutor executor(command);
   if (!executor.execute())
   {
      nxlog_debug_tag(DEBUG_TAG, 5, _T("ReadServices: cannot execute svcs"));
      return false;
   }
   if (!executor.waitForCompletion(30000))
   {
      nxlog_debug_tag(DEBUG_TAG, 5, _T("ReadServices: svcs timed out"));
      return false;
   }
   if (executor.getExitCode() != 0)
   {
      nxlog_debug_tag(DEBUG_TAG, 5, _T("ReadServices: svcs failed (exit code %u)"), executor.getExitCode());
      return false;
   }

   // Line format: state nstate ctid fmri description (description can contain spaces)
   const StringList& output = executor.getData();
   for(int i = 0; i < output.size(); i++)
   {
      const TCHAR *p = output.get(i);
      TCHAR tokens[4][256];
      int t;
      for(t = 0; t < 4; t++)
      {
         while(*p == _T(' '))
            p++;
         const TCHAR *start = p;
         while((*p != 0) && (*p != _T(' ')))
            p++;
         if (p == start)
            break;
         size_t len = std::min(static_cast<size_t>(p - start), static_cast<size_t>(255));
         memcpy(tokens[t], start, len * sizeof(TCHAR));
         tokens[t][len] = 0;
      }
      if (t < 4)
         continue;

      ServiceInfo *s = services->addPlaceholder();
      _tcslcpy(s->state, tokens[0], 32);
      _tcslcpy(s->nextState, tokens[1], 32);
      s->contract = _istdigit(tokens[2][0]) ? _tcstol(tokens[2], nullptr, 10) : -1;
      _tcslcpy(s->fmri, tokens[3], 256);
      while(*p == _T(' '))
         p++;
      _tcslcpy(s->description, _tcscmp(p, _T("-")) ? p : _T(""), 256);
   }
   return true;
}

/**
 * Read state of single service instance. Returns false if service cannot be found or name matches multiple instances.
 */
static bool ReadServiceState(const TCHAR *name, ServiceInfo *info)
{
   StructArray<ServiceInfo> services;
   if (!ReadServices(&services, name))
      return false;
   if (services.size() != 1)
   {
      nxlog_debug_tag(DEBUG_TAG, 5, _T("ReadServiceState: name \"%s\" matches %d service instances"), name, services.size());
      return false;
   }
   memcpy(info, services.get(0), sizeof(ServiceInfo));
   return true;
}

/**
 * Convert SMF state to state text as reported by Windows and systemd based agents
 */
static const TCHAR *ServiceStateText(const ServiceInfo *s)
{
   if (!_tcscmp(s->nextState, _T("online")) || !_tcscmp(s->nextState, _T("degraded")))
      return _T("Starting");
   if (!_tcscmp(s->nextState, _T("offline")) || !_tcscmp(s->nextState, _T("disabled")) || !_tcscmp(s->nextState, _T("maintenance")))
      return _T("Stopping");
   if (!_tcscmp(s->state, _T("online")) || !_tcscmp(s->state, _T("legacy_run")))
      return _T("Running");
   if (!_tcscmp(s->state, _T("degraded")))
      return _T("Degraded");
   if (!_tcscmp(s->state, _T("offline")) || !_tcscmp(s->state, _T("disabled")))
      return _T("Stopped");
   if (!_tcscmp(s->state, _T("maintenance")))
      return _T("Failed");
   return _T("Unknown");
}

/**
 * Convert SMF state to numeric service state (0 = running, 2 = starting, 5 = stopping, 6 = stopped, 7 = failed, -1 = unknown)
 */
static int ServiceStateCode(const ServiceInfo *s)
{
   if (!_tcscmp(s->nextState, _T("online")) || !_tcscmp(s->nextState, _T("degraded")))
      return 2;
   if (!_tcscmp(s->nextState, _T("offline")) || !_tcscmp(s->nextState, _T("disabled")) || !_tcscmp(s->nextState, _T("maintenance")))
      return 5;
   if (!_tcscmp(s->state, _T("online")) || !_tcscmp(s->state, _T("legacy_run")) || !_tcscmp(s->state, _T("degraded")))
      return 0;
   if (!_tcscmp(s->state, _T("offline")) || !_tcscmp(s->state, _T("disabled")))
      return 6;
   if (!_tcscmp(s->state, _T("maintenance")))
      return 7;
   return -1;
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
      value->add(services.get(i)->fmri);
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

   std::map<int, ContractProcess> processes;
   GetContractMainProcesses(&processes);

   value->addColumn(_T("NAME"), DCI_DT_STRING, _T("Name"), true);
   value->addColumn(_T("DISPNAME"), DCI_DT_STRING, _T("Display name"));
   value->addColumn(_T("TYPE"), DCI_DT_STRING, _T("Type"));
   value->addColumn(_T("STATE"), DCI_DT_STRING, _T("State"));
   value->addColumn(_T("STARTUP"), DCI_DT_STRING, _T("Startup"));
   value->addColumn(_T("RUN_AS"), DCI_DT_STRING, _T("Run As"));
   value->addColumn(_T("PID"), DCI_DT_UINT, _T("PID"));
   value->addColumn(_T("BINARY"), DCI_DT_STRING, _T("Binary"));
   value->addColumn(_T("DEPENDENCIES"), DCI_DT_STRING, _T("Dependencies"));

   for(int i = 0; i < services.size(); i++)
   {
      ServiceInfo *s = services.get(i);
      value->addRow();
      value->set(0, s->fmri);
      value->set(1, (s->description[0] != 0) ? s->description : s->fmri);
      value->set(2, _T("Own"));
      value->set(3, ServiceStateText(s));
      value->set(4, !_tcscmp(s->state, _T("disabled")) ? _T("Disabled") : _T("Auto"));

      auto it = processes.find(s->contract);
      if ((s->contract >= 0) && (it != processes.end()))
      {
         value->set(6, static_cast<uint32_t>(it->second.pid));
         value->set(5, it->second.user);
         value->set(7, it->second.binary);
      }
   }
   return SYSINFO_RC_SUCCESS;
}

/**
 * Handler for System.ServiceState parameter
 */
LONG H_ServiceState(const TCHAR *cmd, const TCHAR *arg, TCHAR *value, AbstractCommSession *session)
{
   TCHAR name[256];
   if (!AgentGetParameterArg(cmd, 1, name, 256) || !IsValidServiceName(name))
      return SYSINFO_RC_UNSUPPORTED;

   ServiceInfo info;
   if (!ReadServiceState(name, &info))
      return SYSINFO_RC_NO_SUCH_INSTANCE;

   ret_int(value, ServiceStateCode(&info));
   return SYSINFO_RC_SUCCESS;
}

/**
 * Execute svcadm command for given service
 */
static uint32_t ExecuteServiceCommand(const TCHAR *subcommand, const TCHAR *options, const TCHAR *name)
{
   TCHAR cmdLine[512];
   _sntprintf(cmdLine, 512, _T("['/usr/sbin/svcadm','%s',%s'%s']"), subcommand, options, name);
   nxlog_debug_tag(DEBUG_TAG, 4, _T("Executing service control command %s"), cmdLine);
   ProcessExecutor executor(cmdLine);
   if (!executor.execute())
      return ERR_EXEC_FAILED;
   if (!executor.waitForCompletion(60000))
      return ERR_REQUEST_TIMEOUT;
   return (executor.getExitCode() == 0) ? ERR_SUCCESS : ERR_EXEC_FAILED;
}

/**
 * Handler for service control actions. Start and stop do not change service configuration
 * (temporary enable and disable). Start clears maintenance state of failed service.
 */
uint32_t H_ServiceControl(const shared_ptr<ActionExecutionContext>& context)
{
   if (!context->hasArgs())
      return ERR_BAD_ARGUMENTS;

   const TCHAR *name = context->getArg(0);
   if ((name == nullptr) || !IsValidServiceName(name))
      return ERR_BAD_ARGUMENTS;

   ServiceInfo info;
   if (!ReadServiceState(name, &info))
      return ERR_BAD_ARGUMENTS;

   switch(*context->getData<TCHAR>())
   {
      case 'L':
         return ExecuteServiceCommand(_T("refresh"), _T(""), info.fmri);
      case 'R':
         return ExecuteServiceCommand(_T("restart"), _T(""), info.fmri);
      case 'S':
         if (!_tcscmp(info.state, _T("maintenance")) || !_tcscmp(info.state, _T("degraded")))
            return ExecuteServiceCommand(_T("clear"), _T(""), info.fmri);
         return ExecuteServiceCommand(_T("enable"), _T("'-t',"), info.fmri);
      case 'T':
         return ExecuteServiceCommand(_T("disable"), _T("'-t',"), info.fmri);
      default:
         return ERR_BAD_ARGUMENTS;
   }
}
