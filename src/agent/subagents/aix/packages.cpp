/*
** NetXMS subagent for AIX
** Copyright (C) 2003-2021 Victor Kirhenshtein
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

#include "aix_subagent.h"

/**
 * Handler for System.InstalledProducts table
 */
LONG H_InstalledProducts(const TCHAR *cmd, const TCHAR *arg, Table *value, AbstractCommSession *session)
{
   if (access("/usr/bin/lslpp", X_OK) != 0)
      return SYSINFO_RC_UNSUPPORTED;

   FILE *pipe = popen("/usr/bin/lslpp -Lqc 2>/dev/null", "r");
   if (pipe == nullptr)
      return SYSINFO_RC_ERROR;

   value->addColumn(_T("NAME"), DCI_DT_STRING, _T("Name"), true);
   value->addColumn(_T("VERSION"), DCI_DT_STRING, _T("Version"), true);
   value->addColumn(_T("VENDOR"), DCI_DT_STRING, _T("Vendor"));
   value->addColumn(_T("DATE"), DCI_DT_INT64, _T("Install Date"));
   value->addColumn(_T("URL"), DCI_DT_STRING, _T("URL"));
   value->addColumn(_T("DESCRIPTION"), DCI_DT_STRING, _T("Description"));
   value->addColumn(_T("UNINSTALL_KEY"), DCI_DT_STRING, _T("Uninstall key"));

   const char *data[8];
   while(true)
   {
      char line[4096];
      if (fgets(line, sizeof(line), pipe) == nullptr)
         break;

      if (strchr(line, '\n') == nullptr)
      {
         // Line is too long - skip it entirely
         int ch;
         while(((ch = fgetc(pipe)) != EOF) && (ch != '\n'))
            ;
         continue;
      }

      memset(data, 0, sizeof(data));
      char *curr = line;
      for(int i = 0; i < 8; i++)
      {
         char *ptr = strchr(curr, ':');
         if (ptr != nullptr)
         {
            *ptr = 0;
         }
         else
         {
            ptr = strchr(curr, '\n');
            if (ptr != nullptr)
            {
               *ptr = 0;
               ptr = nullptr;
            }
         }
         data[i] = curr;
         if (ptr == nullptr)
            break;
         curr = ptr + 1;
      }

      if ((data[7] != nullptr) && (*(data[0]) != 0))
      {
         value->addRow();

         // use name if product type is "RPM" and fileset name otherwise
         bool rpm = (*(data[6]) == 'R');
         value->set(0, rpm ? data[0] : data[1]);
         value->set(1, data[2]);
         value->set(5, data[7]);

         // uninstall key is "rpm:<full package name>" or "installp:<fileset>"
         char key[256];
         snprintf(key, sizeof(key), "%s:%s", rpm ? "rpm" : "installp", data[1]);
         value->set(6, key);
      }
   }
   pclose(pipe);

   return SYSINFO_RC_SUCCESS;
}

/**
 * Handler for System.UninstallProduct action. Argument is uninstall key from System.InstalledProducts table.
 */
uint32_t H_UninstallProduct(const shared_ptr<ActionExecutionContext>& context)
{
   if (!context->hasArgs())
      return ERR_BAD_ARGUMENTS;

   const TCHAR *uninstallKey = context->getArg(0);
   if (uninstallKey == nullptr)
      return ERR_BAD_ARGUMENTS;

   const TCHAR *name;
   StringBuffer command;
   if (!_tcsncmp(uninstallKey, _T("rpm:"), 4))
   {
      name = &uninstallKey[4];
      command.append(_T("['/usr/bin/rpm','-e','"));
   }
   else if (!_tcsncmp(uninstallKey, _T("installp:"), 9))
   {
      name = &uninstallKey[9];
      command.append(_T("['/usr/sbin/installp','-u','"));
   }
   else
   {
      return ERR_BAD_ARGUMENTS;
   }

   if ((name[0] == 0) || (name[0] == _T('-')) || (_tcschr(name, _T('\'')) != nullptr))
      return ERR_BAD_ARGUMENTS;

   command.append(name);
   command.append(_T("']"));

   nxlog_debug_tag(AIX_DEBUG_TAG, 4, _T("Executing uninstall command \"%s\" for product key \"%s\""), command.cstr(), uninstallKey);
   ProcessExecutor executor(command);
   if (!executor.execute())
      return ERR_EXEC_FAILED;
   if (!executor.waitForCompletion(600000))
      return ERR_REQUEST_TIMEOUT;
   return (executor.getExitCode() == 0) ? ERR_SUCCESS : ERR_EXEC_FAILED;
}
