/*
** NetXMS subagent for SunOS/Solaris
** Copyright (C) 2003-2026 Victor Kirhenshtein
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
** File: packages.cpp
**
**/

#include "sunos_subagent.h"

/**
 * IPS catalog of installed packages
 */
#define IPS_CATALOG_DIR    "/var/pkg/state/installed"

/**
 * SVR4 package database
 */
#define SVR4_PKG_DIR       "/var/sadm/pkg"

/**
 * Parse IPS timestamp (for example 20240226T110426.678994Z)
 */
static time_t ParseIPSTimestamp(const char *text)
{
   struct tm t;
   memset(&t, 0, sizeof(t));
   if (sscanf(text, "%4d%2d%2dT%2d%2d%2d", &t.tm_year, &t.tm_mon, &t.tm_mday, &t.tm_hour, &t.tm_min, &t.tm_sec) != 6)
      return 0;
   t.tm_year -= 1900;
   t.tm_mon--;
   return timegm(&t);
}

/**
 * Convert IPS version (release[,build]-branch:timestamp) to the form shown by "pkg list" (release-branch)
 */
static void FormatIPSVersion(const char *version, char *buffer, size_t size)
{
   const char *build = strchr(version, ',');
   const char *branch = strchr(version, '-');
   const char *timestamp = strchr(version, ':');

   const char *releaseEnd = version + strlen(version);
   if ((build != nullptr) && (build < releaseEnd))
      releaseEnd = build;
   if ((branch != nullptr) && (branch < releaseEnd))
      releaseEnd = branch;
   if ((timestamp != nullptr) && (timestamp < releaseEnd))
      releaseEnd = timestamp;

   size_t len = std::min(static_cast<size_t>(releaseEnd - version), size - 1);
   memcpy(buffer, version, len);
   buffer[len] = 0;

   if ((branch != nullptr) && ((timestamp == nullptr) || (branch < timestamp)))
   {
      size_t branchLen = (timestamp != nullptr) ? timestamp - branch : strlen(branch);
      size_t avail = size - 1 - len;
      branchLen = std::min(branchLen, avail);
      memcpy(&buffer[len], branch, branchLen);
      buffer[len + branchLen] = 0;
   }
}

/**
 * Get value of "set" action with given attribute name from list of package actions
 * (for example: set name=pkg.summary value="GNU version of the tar archiving utility")
 */
static bool GetSetActionValue(json_t *actions, const char *name, char *buffer, size_t size)
{
   char prefix[128];
   snprintf(prefix, sizeof(prefix), "set name=%s value=", name);
   size_t prefixLen = strlen(prefix);

   size_t i;
   json_t *a;
   json_array_foreach(actions, i, a)
   {
      const char *text = json_string_value(a);
      if ((text == nullptr) || strncmp(text, prefix, prefixLen))
         continue;

      const char *p = text + prefixLen;
      size_t pos = 0;
      if (*p == '"')
      {
         for(p++; (*p != 0) && (*p != '"') && (pos < size - 1); p++)
         {
            if ((*p == '\\') && (*(p + 1) != 0))
               p++;
            buffer[pos++] = *p;
         }
      }
      else
      {
         for(; (*p != 0) && (*p != ' ') && (pos < size - 1); p++)
            buffer[pos++] = *p;
      }
      buffer[pos] = 0;
      return true;
   }
   return false;
}

/**
 * Add packages from IPS catalog of installed packages. Returns false if catalog is not available.
 */
static bool AddIPSPackages(Table *value)
{
   json_error_t error;
   json_t *base = json_load_file(IPS_CATALOG_DIR "/catalog.base.C", 0, &error);
   if (base == nullptr)
   {
      nxlog_debug_tag(DEBUG_TAG, 5, _T("AddIPSPackages: cannot load IPS catalog (%hs)"), error.text);
      return false;
   }

   // Summary part contains package descriptions; it is optional
   json_t *summary = json_load_file(IPS_CATALOG_DIR "/catalog.summary.C", 0, &error);
   if (summary == nullptr)
      nxlog_debug_tag(DEBUG_TAG, 5, _T("AddIPSPackages: cannot load IPS catalog summary (%hs)"), error.text);

   const char *publisher;
   json_t *packages;
   json_object_foreach(base, publisher, packages)
   {
      if (!json_is_object(packages) || (*publisher == '_'))
         continue;

      json_t *summaryPackages = (summary != nullptr) ? json_object_get(summary, publisher) : nullptr;

      const char *stem;
      json_t *versions;
      json_object_foreach(packages, stem, versions)
      {
         size_t i;
         json_t *v;
         json_array_foreach(versions, i, v)
         {
            const char *version = json_object_get_string_utf8(v, "version", "");

            char formattedVersion[128];
            FormatIPSVersion(version, formattedVersion, sizeof(formattedVersion));

            value->addRow();
            value->set(0, stem);
            value->set(1, formattedVersion);
            value->set(2, publisher);

            char uninstallKey[1024];
            snprintf(uninstallKey, sizeof(uninstallKey), "ips:%s", stem);
            value->set(6, uninstallKey);

            json_t *metadata = json_object_get(v, "metadata");
            const char *lastInstall = (metadata != nullptr) ? json_object_get_string_utf8(metadata, "last-install", nullptr) : nullptr;
            value->set(3, static_cast<int64_t>((lastInstall != nullptr) ? ParseIPSTimestamp(lastInstall) : 0));

            // Find description in summary part
            json_t *summaryVersions = (summaryPackages != nullptr) ? json_object_get(summaryPackages, stem) : nullptr;
            size_t j;
            json_t *sv;
            json_array_foreach(summaryVersions, j, sv)
            {
               if (strcmp(json_object_get_string_utf8(sv, "version", ""), version))
                  continue;
               json_t *actions = json_object_get(sv, "actions");
               char text[1024];
               if (GetSetActionValue(actions, "info.upstream-url", text, sizeof(text)))
                  value->set(4, text);
               if (GetSetActionValue(actions, "pkg.summary", text, sizeof(text)))
                  value->set(5, text);
               break;
            }
         }
      }
   }

   json_decref(base);
   json_decref(summary);
   return true;
}

/**
 * Add packages from SVR4 package database. Records created by IPS for legacy package names
 * (they have no PSTAMP, which pkgmk always sets) are skipped if skipLegacy is true.
 */
static void AddSVR4Packages(Table *value, bool skipLegacy)
{
   DIR *dir = opendir(SVR4_PKG_DIR);
   if (dir == nullptr)
      return;

   struct dirent *e;
   while((e = readdir(dir)) != nullptr)
   {
      if (e->d_name[0] == '.')
         continue;

      char path[MAX_PATH];
      snprintf(path, sizeof(path), SVR4_PKG_DIR "/%s/pkginfo", e->d_name);
      FILE *f = fopen(path, "r");
      if (f == nullptr)
         continue;

      char pkgInst[256] = "", version[256] = "", vendor[256] = "", instDate[64] = "", name[1024] = "";
      bool hasPStamp = false;
      char line[2048];
      while(fgets(line, sizeof(line), f) != nullptr)
      {
         char *eol = strchr(line, '\n');
         if (eol != nullptr)
            *eol = 0;
         char *eq = strchr(line, '=');
         if (eq == nullptr)
            continue;
         *eq = 0;
         const char *v = eq + 1;
         if (!strcmp(line, "PKGINST"))
            strlcpy(pkgInst, v, sizeof(pkgInst));
         else if (!strcmp(line, "VERSION"))
            strlcpy(version, v, sizeof(version));
         else if (!strcmp(line, "VENDOR"))
            strlcpy(vendor, v, sizeof(vendor));
         else if (!strcmp(line, "INSTDATE"))
            strlcpy(instDate, v, sizeof(instDate));
         else if (!strcmp(line, "NAME"))
            strlcpy(name, v, sizeof(name));
         else if (!strcmp(line, "PSTAMP"))
            hasPStamp = true;
      }
      fclose(f);

      if ((pkgInst[0] == 0) || (skipLegacy && !hasPStamp))
         continue;

      time_t installTime = 0;
      struct tm t;
      memset(&t, 0, sizeof(t));
      if (strptime(instDate, "%b %d %Y %H:%M", &t) != nullptr)
      {
         t.tm_isdst = -1;
         installTime = mktime(&t);
      }

      value->addRow();
      value->set(0, pkgInst);
      value->set(1, version);
      value->set(2, vendor);
      value->set(3, static_cast<int64_t>(installTime));
      value->set(5, name);

      char uninstallKey[512];
      snprintf(uninstallKey, sizeof(uninstallKey), "svr4:%s", pkgInst);
      value->set(6, uninstallKey);
   }
   closedir(dir);
}

/**
 * Handler for System.InstalledProducts table
 */
LONG H_InstalledProducts(const TCHAR *cmd, const TCHAR *arg, Table *value, AbstractCommSession *session)
{
   value->addColumn(_T("NAME"), DCI_DT_STRING, _T("Name"), true);
   value->addColumn(_T("VERSION"), DCI_DT_STRING, _T("Version"), true);
   value->addColumn(_T("VENDOR"), DCI_DT_STRING, _T("Vendor"));
   value->addColumn(_T("DATE"), DCI_DT_INT64, _T("Install Date"));
   value->addColumn(_T("URL"), DCI_DT_STRING, _T("URL"));
   value->addColumn(_T("DESCRIPTION"), DCI_DT_STRING, _T("Description"));
   value->addColumn(_T("UNINSTALL_KEY"), DCI_DT_STRING, _T("Uninstall key"));

   // On systems with IPS, SVR4 database contains mostly compatibility records for IPS packages
   bool hasIPS = AddIPSPackages(value);
   AddSVR4Packages(value, hasIPS);
   return SYSINFO_RC_SUCCESS;
}

/**
 * Handler for System.UninstallProduct action. Argument is uninstall key from System.InstalledProducts table
 * (ips:<package> or svr4:<package instance>).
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
   if (!_tcsncmp(uninstallKey, _T("ips:"), 4))
   {
      name = &uninstallKey[4];
      command.append(_T("['/usr/bin/pkg','uninstall','"));
   }
   else if (!_tcsncmp(uninstallKey, _T("svr4:"), 5))
   {
      name = &uninstallKey[5];
      command.append(_T("['/usr/sbin/pkgrm','-n','"));
   }
   else
   {
      return ERR_BAD_ARGUMENTS;
   }

   if ((name[0] == 0) || (name[0] == _T('-')) || (_tcschr(name, _T('\'')) != nullptr))
      return ERR_BAD_ARGUMENTS;

   command.append(name);
   command.append(_T("']"));

   nxlog_debug_tag(DEBUG_TAG, 4, _T("Executing uninstall command \"%s\" for product key \"%s\""), command.cstr(), uninstallKey);
   ProcessExecutor executor(command);
   if (!executor.execute())
      return ERR_EXEC_FAILED;
   if (!executor.waitForCompletion(600000))
      return ERR_REQUEST_TIMEOUT;
   return (executor.getExitCode() == 0) ? ERR_SUCCESS : ERR_EXEC_FAILED;
}
