/*
** NetXMS subagent for GNU/Linux
** Copyright (C) 2013-2021 Victor Kirhenshtein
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
 * Handler for System.InstalledProducts table
 */
LONG H_InstalledProducts(const TCHAR *cmd, const TCHAR *arg, Table *value, AbstractCommSession *session)
{
   if (access("/usr/sbin/pkg", X_OK) != 0)
      return SYSINFO_RC_UNSUPPORTED;

   // Comment is the last field because it can contain separator character
   FILE *pipe = popen("/usr/sbin/pkg query '@@@ #%n:%q|%v||%t|%w|%n|%c'", "r");
   if (pipe == nullptr)
      return SYSINFO_RC_ERROR;

   value->addColumn(_T("NAME"), DCI_DT_STRING, _T("Name"), true);
   value->addColumn(_T("VERSION"), DCI_DT_STRING, _T("Version"), true);
   value->addColumn(_T("VENDOR"), DCI_DT_STRING, _T("Vendor"));
   value->addColumn(_T("DATE"), DCI_DT_INT64, _T("Install Date"));
   value->addColumn(_T("URL"), DCI_DT_STRING, _T("URL"));
   value->addColumn(_T("DESCRIPTION"), DCI_DT_STRING, _T("Description"));
   value->addColumn(_T("UNINSTALL_KEY"), DCI_DT_STRING, _T("Uninstall key"));

   struct utsname un;
   const char *arch;
   if (uname(&un) != -1)
   {
      if (!strcmp(un.machine, "i686") || !strcmp(un.machine, "i586") || !strcmp(un.machine, "i486") || !strcmp(un.machine, "i386"))
      {
         arch = ":i686:i586:i486:i386";
      }
      else if (!strcmp(un.machine, "amd64") || !strcmp(un.machine, "x86_64"))
      {
         arch = ":amd64:x86_64";
      }
      else
      {
         memmove(&un.machine[1], un.machine, strlen(un.machine) + 1);
         un.machine[0] = ':';
         arch = un.machine;
      }
   }
   else
   {
      arch = ":i686:i586:i486:i386";
   }

   // Table column for each field of query output
   static const int columns[] = { 0, 1, 2, 3, 4, 6, 5 };

   while(true)
   {
      char line[1024];
      if (fgets(line, 1024, pipe) == nullptr)
         break;

      if (memcmp(line, "@@@", 3))
         continue;

      char *eol = strchr(line, '\n');
      if (eol != nullptr)
         *eol = 0;

      value->addRow();
      char *curr = strchr(&line[3], '#');
      if (curr != nullptr)
         curr++;
      else
         curr = &line[3];
      for(int i = 0; (i < 7) && (curr != nullptr); i++)
      {
         char *next = (i < 6) ? strchr(curr, '|') : nullptr;
         if (next != nullptr)
            *next++ = 0;

         // Remove architecture from package name if it is the same as
         // OS architecture or package is architecture-independent
         if (i == 0)
         {
            char *s = strchr(curr, ':');
            if (s != nullptr)
            {
               char *pa = strrchr(curr, ':');
               if (!strcmp(pa, ":*") || (strstr(arch, pa) != nullptr))
                  *s = 0;
               else
                  memmove(s, pa, strlen(pa) + 1);
            }
         }

         value->set(columns[i], curr);
         curr = next;
      }
   }
   pclose(pipe);

   return SYSINFO_RC_SUCCESS;
}

/**
 * Handler for System.UninstallProduct action
 */
uint32_t H_UninstallProduct(const shared_ptr<ActionExecutionContext>& context)
{
   if (!context->hasArgs())
      return ERR_BAD_ARGUMENTS;

   const TCHAR *uninstallKey = context->getArg(0);
   if ((uninstallKey == nullptr) || (uninstallKey[0] == 0) || (uninstallKey[0] == _T('-')) || (_tcschr(uninstallKey, _T('\'')) != nullptr))
      return ERR_BAD_ARGUMENTS;

   if (access("/usr/sbin/pkg", X_OK) != 0)
      return ERR_FUNCTION_NOT_SUPPORTED;

   StringBuffer command(_T("['/usr/sbin/pkg','delete','-y','"));
   command.append(uninstallKey);
   command.append(_T("']"));

   nxlog_debug_tag(SUBAGENT_DEBUG_TAG, 4, _T("Executing uninstall command \"%s\" for product key \"%s\""), command.cstr(), uninstallKey);
   ProcessExecutor executor(command);
   if (!executor.execute())
      return ERR_EXEC_FAILED;
   if (!executor.waitForCompletion(120000))
      return ERR_REQUEST_TIMEOUT;
   return (executor.getExitCode() == 0) ? ERR_SUCCESS : ERR_EXEC_FAILED;
}
