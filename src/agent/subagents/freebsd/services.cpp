/*
** NetXMS subagent for FreeBSD
** Copyright (C) 2026 Raden Solutions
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
**/

#include "freebsd_subagent.h"

/**
 * Script that reports enabled services ("E|name") and status of each rc.subr based service ("S|name|first line of status output").
 * Scripts not based on rc.subr are skipped because they may not recognize "onestatus" command and do something else instead.
 */
static const TCHAR *s_serviceStatusScript =
   _T("/usr/sbin/service -e | while read p; do echo \"E|${p##*/}\"; done; ")
   _T("for f in /etc/rc.d/* /usr/local/etc/rc.d/*; do ")
   _T("[ -x \"$f\" ] && grep -q rc.subr \"$f\" || continue; ")
   _T("s=${f##*/}; ")
   _T("printf 'S|%s|%s\\n' \"$s\" \"$(/usr/sbin/service \"$s\" onestatus 2>/dev/null | head -n 1)\"; ")
   _T("done");

/**
 * Get PID of running service from output of rc.subr status command ("<name> is running as pid <pid>.").
 * Exit code of status command is not used because scripts that do not manage daemon process (like "tmp" or "jail")
 * return 0 as well. Such services are reported as stopped, same as finished one-shot units with systemd.
 */
static uint32_t GetServicePidFromStatus(const TCHAR *status)
{
   const TCHAR *p = _tcsstr(status, _T(" is running as pid "));
   return (p != nullptr) ? _tcstoul(p + 19, nullptr, 10) : 0;
}

/**
 * Service information
 */
struct ServiceInfo
{
   TCHAR name[64];
   bool enabled;
   uint32_t pid;  // 0 if service is not running
};

/**
 * Check if given string is a valid rc.d service name
 */
static bool IsValidServiceName(const TCHAR *name)
{
   if ((name[0] == 0) || (name[0] == _T('.')) || (_tcslen(name) >= 64))
      return false;
   for(const TCHAR *p = name; *p != 0; p++)
   {
      if (!_istalnum(*p) && (*p != _T('_')) && (*p != _T('-')) && (*p != _T('.')))
         return false;
   }
   return true;
}

/**
 * Check if rc.d script for given service exists
 */
static bool IsServiceExist(const TCHAR *name)
{
   static const char *directories[] = { "/etc/rc.d", "/usr/local/etc/rc.d", nullptr };
   char nameA[64];
   size_t len = tchar_to_utf8(name, -1, nameA, sizeof(nameA) - 1);
   nameA[len] = 0;
   for(int i = 0; directories[i] != nullptr; i++)
   {
      char path[MAX_PATH];
      snprintf(path, sizeof(path), "%s/%s", directories[i], nameA);
      if (access(path, X_OK) == 0)
         return true;
      strlcat(path, ".sh", sizeof(path));
      if (access(path, X_OK) == 0)
         return true;
   }
   return false;
}

/**
 * Read information about all services. Barrier scripts (DAEMON, LOGIN, NETWORKING, etc.) are skipped.
 */
static bool ReadServices(StructArray<ServiceInfo> *services)
{
   LineOutputProcessExecutor executor(s_serviceStatusScript);
   if (!executor.execute())
   {
      nxlog_debug_tag(SUBAGENT_DEBUG_TAG, 5, _T("ReadServices: cannot execute service status script"));
      return false;
   }
   if (!executor.waitForCompletion(60000))
   {
      nxlog_debug_tag(SUBAGENT_DEBUG_TAG, 5, _T("ReadServices: service status script timed out"));
      return false;
   }

   StringSet enabled;
   const StringList& output = executor.getData();
   for(int i = 0; i < output.size(); i++)
   {
      const TCHAR *line = output.get(i);
      if (!_tcsncmp(line, _T("E|"), 2))
      {
         enabled.add(&line[2]);
         continue;
      }
      if (_tcsncmp(line, _T("S|"), 2))
         continue;

      StringList parts = String(&line[2]).split(_T("|"));
      if (parts.size() < 2)
         continue;

      const TCHAR *name = parts.get(0);
      bool barrier = true;
      for(const TCHAR *p = name; *p != 0; p++)
      {
         if (!_istupper(*p))
         {
            barrier = false;
            break;
         }
      }
      if (barrier)
         continue;

      ServiceInfo *info = services->addPlaceholder();
      _tcslcpy(info->name, name, 64);
      info->enabled = false;
      info->pid = GetServicePidFromStatus(parts.get(1));
   }

   for(int i = 0; i < services->size(); i++)
   {
      ServiceInfo *info = services->get(i);
      info->enabled = enabled.contains(info->name);
   }
   return true;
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
      ServiceInfo *info = services.get(i);
      value->addRow();
      value->set(0, info->name);
      value->set(1, info->name);
      value->set(2, _T("Own"));
      value->set(3, (info->pid != 0) ? _T("Running") : _T("Stopped"));
      value->set(4, info->enabled ? _T("Auto") : _T("Manual"));
      if (info->pid == 0)
         continue;

      value->set(6, info->pid);

      int mib[4] = { CTL_KERN, KERN_PROC, KERN_PROC_PID, static_cast<int>(info->pid) };
      struct kinfo_proc kp;
      size_t size = sizeof(kp);
      if ((sysctl(mib, 4, &kp, &size, nullptr, 0) == 0) && (size == sizeof(kp)))
      {
         char userName[256];
         if (GetUserName(kp.ki_ruid, userName, sizeof(userName)))
            value->set(5, userName);
      }

      char path[MAX_PATH];
      mib[2] = KERN_PROC_PATHNAME;
      size = sizeof(path);
      if (sysctl(mib, 4, path, &size, nullptr, 0) == 0)
         value->set(7, path);
   }
   return SYSINFO_RC_SUCCESS;
}

/**
 * Handler for System.ServiceState parameter. Returns 0 for running service and 6 for stopped service.
 */
LONG H_ServiceState(const TCHAR *cmd, const TCHAR *arg, TCHAR *value, AbstractCommSession *session)
{
   TCHAR name[64];
   if (!AgentGetParameterArg(cmd, 1, name, 64) || !IsValidServiceName(name))
      return SYSINFO_RC_UNSUPPORTED;
   if (!IsServiceExist(name))
      return SYSINFO_RC_NO_SUCH_INSTANCE;

   TCHAR command[256];
   _sntprintf(command, 256, _T("['/usr/sbin/service','%s','onestatus']"), name);
   LineOutputProcessExecutor executor(command);
   if (!executor.execute())
      return SYSINFO_RC_ERROR;
   if (!executor.waitForCompletion(10000))
      return SYSINFO_RC_ERROR;

   bool running = false;
   const StringList& output = executor.getData();
   for(int i = 0; (i < output.size()) && !running; i++)
      running = (GetServicePidFromStatus(output.get(i)) != 0);
   ret_int(value, running ? 0 : 6);
   return SYSINFO_RC_SUCCESS;
}

/**
 * Handler for service control actions. "one" prefixed commands are used so that services not enabled in rc.conf can be controlled as well.
 */
uint32_t H_ServiceControl(const shared_ptr<ActionExecutionContext>& context)
{
   if (!context->hasArgs())
      return ERR_BAD_ARGUMENTS;

   const TCHAR *name = context->getArg(0);
   if ((name == nullptr) || !IsValidServiceName(name))
      return ERR_BAD_ARGUMENTS;

   const TCHAR *operation;
   switch(*context->getData<TCHAR>())
   {
      case 'L':
         operation = _T("onereload");
         break;
      case 'R':
         operation = _T("onerestart");
         break;
      case 'S':
         operation = _T("onestart");
         break;
      case 'T':
         operation = _T("onestop");
         break;
      default:
         return ERR_BAD_ARGUMENTS;
   }

   if (!IsServiceExist(name))
      return ERR_BAD_ARGUMENTS;

   TCHAR command[256];
   _sntprintf(command, 256, _T("['/usr/sbin/service','%s','%s']"), name, operation);
   nxlog_debug_tag(SUBAGENT_DEBUG_TAG, 4, _T("Executing service control command %s"), command);
   ProcessExecutor executor(command);
   if (!executor.execute())
      return ERR_EXEC_FAILED;
   if (!executor.waitForCompletion(60000))
      return ERR_REQUEST_TIMEOUT;
   return (executor.getExitCode() == 0) ? ERR_SUCCESS : ERR_EXEC_FAILED;
}
