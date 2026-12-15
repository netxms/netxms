/*
** NetXMS subagent for FreeBSD
** Copyright (C) 2004-2018 Raden Solutions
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
#include <sys/stat.h>
#include <utmpx.h>

/**
 * Handler for System.Uptime parameter
 */
LONG H_Uptime(const TCHAR *pszParam, const TCHAR *pArg, TCHAR *pValue, AbstractCommSession *session)
{
	int mib[2] = { CTL_KERN, KERN_BOOTTIME };
	time_t nNow;
	size_t nSize;
	struct timeval bootTime;
	time_t nUptime = 0;

	nSize = sizeof(bootTime);

	time(&nNow);
	if (sysctl(mib, 2, &bootTime, &nSize, NULL, 0) != (-1))
	{
		nUptime = (time_t)(nNow - bootTime.tv_sec);
	}
	else
	{
		nxlog_debug_tag(SUBAGENT_DEBUG_TAG, 5, _T("uptime() call failed (%s)"), _tcserror(errno));
	}

	if (nUptime > 0)
	{
   	ret_uint(pValue, nUptime);
	}

   return nUptime > 0 ? SYSINFO_RC_SUCCESS : SYSINFO_RC_ERROR;
}

/**
 * Handler for System.Uname parameter
 */
LONG H_Uname(const TCHAR *pszParam, const TCHAR *pArg, TCHAR *pValue, AbstractCommSession *session)
{
	struct utsname utsName;
	int nRet = SYSINFO_RC_ERROR;

	if (uname(&utsName) == 0)
	{
		char szBuff[1024];

		snprintf(szBuff, sizeof(szBuff), "%s %s %s %s %s", utsName.sysname,
				utsName.nodename, utsName.release, utsName.version,
				utsName.machine);
   	ret_mbstring(pValue, szBuff);

		nRet = SYSINFO_RC_SUCCESS;
	}

   return nRet;
}

/**
 * Read swap totals (in pages)
 */
static bool ReadSwapInfo(uint64_t *total, uint64_t *used)
{
   // Opening /dev/null as memory file gives a "live" handle that reads swap information via sysctl and does not require root access
   char errmsg[_POSIX2_LINE_MAX];
   kvm_t *kd = kvm_openfiles(nullptr, _PATH_DEVNULL, nullptr, O_RDONLY, errmsg);
   if (kd == nullptr)
   {
      nxlog_debug_tag(SUBAGENT_DEBUG_TAG, 5, _T("ReadSwapInfo: kvm_openfiles failed (%hs)"), errmsg);
      return false;
   }

   // Last returned element contains totals for all swap devices
   struct kvm_swap swap[1];
   bool success = (kvm_getswapinfo(kd, swap, 1, 0) >= 0);
   if (success)
   {
      *total = swap[0].ksw_total;
      *used = swap[0].ksw_used;
   }
   else
   {
      nxlog_debug_tag(SUBAGENT_DEBUG_TAG, 5, _T("ReadSwapInfo: kvm_getswapinfo failed (%hs)"), kvm_geterr(kd));
   }
   kvm_close(kd);
   return success;
}

/**
 * Read ZFS ARC size and minimal ARC size (both are 0 if ZFS is not in use)
 */
static void ReadArcSize(uint64_t *size, uint64_t *minSize)
{
   *size = 0;
   *minSize = 0;
   if (ReadSysctlCounter("kstat.zfs.misc.arcstats.size", size))
      ReadSysctlCounter("kstat.zfs.misc.arcstats.c_min", minSize);
}

/**
 * Get amount of available physical memory. ZFS ARC is wired kernel memory not reported by page queue
 * counters. Part of it above minimal ARC size is released under memory pressure and is counted as available.
 */
static bool GetAvailableMemory(uint64_t freePages, uint64_t pageSize, uint64_t total, uint64_t *available)
{
   uint64_t inactivePages;
   if (!ReadSysctlCounter("vm.stats.vm.v_inactive_count", &inactivePages))
      return false;

   uint64_t arcSize, arcMin;
   ReadArcSize(&arcSize, &arcMin);
   *available = (freePages + inactivePages) * pageSize + ((arcSize > arcMin) ? arcSize - arcMin : 0);
   if (*available > total)
      *available = total;
   return true;
}

/**
 * Handler for System.Memory.* parameters
 */
LONG H_MemoryInfo(const TCHAR *param, const TCHAR *arg, TCHAR *value, AbstractCommSession *session)
{
   uint64_t pageSize = static_cast<uint64_t>(getpagesize());

   uint64_t totalPages, freePages;
   if (!ReadSysctlCounter("vm.stats.vm.v_page_count", &totalPages) || !ReadSysctlCounter("vm.stats.vm.v_free_count", &freePages) || (totalPages == 0))
      return SYSINFO_RC_ERROR;
   uint64_t total = totalPages * pageSize;
   uint64_t freeMem = freePages * pageSize;

   int type = CAST_FROM_POINTER(arg, int);
   switch(type)
   {
      case PHYSICAL_AVAIL:
      case PHYSICAL_AVAIL_PCT:
      {
         uint64_t available;
         if (!GetAvailableMemory(freePages, pageSize, total, &available))
            return SYSINFO_RC_ERROR;
         if (type == PHYSICAL_AVAIL)
            ret_uint64(value, available);
         else
            ret_double(value, static_cast<double>(available) * 100.0 / total, 2);
         break;
      }
      case PHYSICAL_BUFFERS:
      case PHYSICAL_BUFFERS_PCT:
      {
         uint64_t buffers;
         if (!ReadSysctlCounter("vfs.bufspace", &buffers))
            return SYSINFO_RC_ERROR;
         if (type == PHYSICAL_BUFFERS)
            ret_uint64(value, buffers);
         else
            ret_double(value, static_cast<double>(buffers) * 100.0 / total, 2);
         break;
      }
      case PHYSICAL_CACHED:
      case PHYSICAL_CACHED_PCT:
      {
         uint64_t arcSize, arcMin;
         ReadArcSize(&arcSize, &arcMin);
         if (type == PHYSICAL_CACHED)
            ret_uint64(value, arcSize);
         else
            ret_double(value, static_cast<double>(arcSize) * 100.0 / total, 2);
         break;
      }
      case PHYSICAL_FREE:
         ret_uint64(value, freeMem);
         break;
      case PHYSICAL_FREE_PCT:
         ret_double(value, static_cast<double>(freeMem) * 100.0 / total, 2);
         break;
      case PHYSICAL_TOTAL:
         ret_uint64(value, total);
         break;
      case PHYSICAL_USED:
         ret_uint64(value, total - freeMem);
         break;
      case PHYSICAL_USED_PCT:
         ret_double(value, static_cast<double>(total - freeMem) * 100.0 / total, 2);
         break;
      default:
      {
         uint64_t swapTotalPages, swapUsedPages;
         if (!ReadSwapInfo(&swapTotalPages, &swapUsedPages))
            return SYSINFO_RC_ERROR;
         uint64_t swapTotal = swapTotalPages * pageSize;
         uint64_t swapUsed = swapUsedPages * pageSize;
         uint64_t swapFree = (swapTotal > swapUsed) ? swapTotal - swapUsed : 0;
         switch(type)
         {
            case SWAP_FREE:
               ret_uint64(value, swapFree);
               break;
            case SWAP_FREE_PCT:
               ret_double(value, (swapTotal > 0) ? static_cast<double>(swapFree) * 100.0 / swapTotal : 100.0, 2);
               break;
            case SWAP_TOTAL:
               ret_uint64(value, swapTotal);
               break;
            case SWAP_USED:
               ret_uint64(value, swapUsed);
               break;
            case SWAP_USED_PCT:
               ret_double(value, (swapTotal > 0) ? static_cast<double>(swapUsed) * 100.0 / swapTotal : 0.0, 2);
               break;
            case VIRTUAL_AVAIL:
            case VIRTUAL_AVAIL_PCT:
            {
               uint64_t available;
               if (!GetAvailableMemory(freePages, pageSize, total, &available))
                  return SYSINFO_RC_ERROR;
               if (type == VIRTUAL_AVAIL)
                  ret_uint64(value, available + swapFree);
               else
                  ret_double(value, static_cast<double>(available + swapFree) * 100.0 / (total + swapTotal), 2);
               break;
            }
            case VIRTUAL_FREE:
               ret_uint64(value, freeMem + swapFree);
               break;
            case VIRTUAL_FREE_PCT:
               ret_double(value, static_cast<double>(freeMem + swapFree) * 100.0 / (total + swapTotal), 2);
               break;
            case VIRTUAL_TOTAL:
               ret_uint64(value, total + swapTotal);
               break;
            case VIRTUAL_USED:
               ret_uint64(value, total - freeMem + swapUsed);
               break;
            case VIRTUAL_USED_PCT:
               ret_double(value, static_cast<double>(total - freeMem + swapUsed) * 100.0 / (total + swapTotal), 2);
               break;
            default:
               return SYSINFO_RC_UNSUPPORTED;
         }
         break;
      }
   }
   return SYSINFO_RC_SUCCESS;
}

/**
 * Handler for Agent.SourcePackageSupport parameter
 */
LONG H_SourcePkgSupport(const TCHAR *pszParam, const TCHAR *pArg, TCHAR *pValue, AbstractCommSession *session)
{
	ret_int(pValue, 1);
	return SYSINFO_RC_SUCCESS;
}

/**
 * Handler for System.OS.* parameters
 */
LONG H_OSInfo(const TCHAR* cmd, const TCHAR* arg, TCHAR* value, AbstractCommSession* session)
{
   Config parser;
   if (!parser.loadIniConfig(_T("/etc/os-release"), _T("os")))
   {
      nxlog_debug_tag(SUBAGENT_DEBUG_TAG, 4, _T("Failed to parse /etc/os-release file"));
      return SYSINFO_RC_ERROR;
   }

   const TCHAR* data = nullptr;
   switch (*arg)
   {
      case 'B': // Build
         data = parser.getValue(_T("/os/BUILD_ID"));
         break;

      case 'N': // ProductName
         data = parser.getValue(_T("/os/PRETTY_NAME"));
         if (data == nullptr)
         {
            data = parser.getValue(_T("/os/NAME"));
            if (data == nullptr)
               data = parser.getValue(_T("/os/ID"));
         }
         break;

      case 'T': // ProductType
         data = parser.getValue(_T("/os/VARIANT"));
         break;

      case 'V': // Version
         data = parser.getValue(_T("/os/VERSION"));
         if (data == nullptr)
            data = parser.getValue(_T("/os/VERSION_ID"));
         break;
   }

   if (data == nullptr)
      return SYSINFO_RC_UNSUPPORTED;

   ret_string(value, data);

   return SYSINFO_RC_SUCCESS;
}

/**
 * User session information
 */
struct UserSessionInfo
{
   uint32_t id;   // utmpx ut_pid
   char user[64];
   char terminal[64];
   char remoteHost[256];
   time_t loginTime;
};

/**
 * Read user sessions from utmpx database
 */
static void ReadUserSessions(StructArray<UserSessionInfo> *sessions)
{
   // utmpx functions use static state, so access is serialized
   static Mutex utmpLock(MutexType::FAST);
   LockGuard lockGuard(utmpLock);

   setutxent();
   struct utmpx *rec;
   while((rec = getutxent()) != nullptr)
   {
      if (rec->ut_type != USER_PROCESS)
         continue;

      UserSessionInfo *info = sessions->addPlaceholder();
      info->id = static_cast<uint32_t>(rec->ut_pid);
      strlcpy(info->user, rec->ut_user, std::min(sizeof(info->user), sizeof(rec->ut_user) + 1));
      strlcpy(info->terminal, rec->ut_line, std::min(sizeof(info->terminal), sizeof(rec->ut_line) + 1));
      strlcpy(info->remoteHost, rec->ut_host, std::min(sizeof(info->remoteHost), sizeof(rec->ut_host) + 1));
      info->loginTime = rec->ut_tv.tv_sec;
   }
   endutxent();
}

/**
 * Handler for System.ConnectedUsers parameter
 */
LONG H_ConnectedUsers(const TCHAR *param, const TCHAR *arg, TCHAR *value, AbstractCommSession *session)
{
   StructArray<UserSessionInfo> sessions;
   ReadUserSessions(&sessions);
   ret_int(value, sessions.size());
   return SYSINFO_RC_SUCCESS;
}

/**
 * Handler for System.ActiveUserSessions list
 */
LONG H_UserSessionList(const TCHAR *param, const TCHAR *arg, StringList *value, AbstractCommSession *session)
{
   StructArray<UserSessionInfo> sessions;
   ReadUserSessions(&sessions);
   for(int i = 0; i < sessions.size(); i++)
   {
      const UserSessionInfo *s = sessions.get(i);
      TCHAR buffer[1024];
      _sntprintf(buffer, 1024, _T("\"%hs\" \"%hs\" \"%hs\""), s->user, s->terminal, s->remoteHost);
      value->add(buffer);
   }
   return SYSINFO_RC_SUCCESS;
}

/**
 * Handler for System.ActiveUserSessions table
 */
LONG H_UserSessionTable(const TCHAR *param, const TCHAR *arg, Table *value, AbstractCommSession *session)
{
   StructArray<UserSessionInfo> sessions;
   ReadUserSessions(&sessions);

   value->addColumn(_T("ID"), DCI_DT_UINT, _T("ID"), true);
   value->addColumn(_T("USER_NAME"), DCI_DT_STRING, _T("User name"));
   value->addColumn(_T("TERMINAL"), DCI_DT_STRING, _T("Terminal"));
   value->addColumn(_T("STATE"), DCI_DT_STRING, _T("State"));
   value->addColumn(_T("CLIENT_NAME"), DCI_DT_STRING, _T("Client name"));
   value->addColumn(_T("CLIENT_ADDRESS"), DCI_DT_STRING, _T("Client address"));
   value->addColumn(_T("CLIENT_DISPLAY"), DCI_DT_STRING, _T("Client display"));
   value->addColumn(_T("CONNECT_TIMESTAMP"), DCI_DT_UINT64, _T("Connect time"));
   value->addColumn(_T("LOGON_TIMESTAMP"), DCI_DT_UINT64, _T("Logon time"));
   value->addColumn(_T("IDLE_TIME"), DCI_DT_UINT, _T("Idle for"));

   for(int i = 0; i < sessions.size(); i++)
   {
      const UserSessionInfo *s = sessions.get(i);
      value->addRow();
      value->set(0, s->id);
      value->set(1, s->user);
      value->set(2, s->terminal);
      value->set(3, _T("Active"));
      value->set(4, s->remoteHost);

      InetAddress addr = InetAddress::parse(s->remoteHost);
      if (addr.isValid())
         value->set(5, addr.toString());

      value->set(8, static_cast<int64_t>(s->loginTime));

      if (s->terminal[0] != 0)
      {
         char tty[128];
         snprintf(tty, sizeof(tty), "/dev/%s", s->terminal);
         struct stat st;
         if (stat(tty, &st) == 0)
            value->set(9, static_cast<int64_t>(time(nullptr) - st.st_atime));
      }
   }
   return SYSINFO_RC_SUCCESS;
}
