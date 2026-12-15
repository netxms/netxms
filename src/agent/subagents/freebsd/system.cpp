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
      case PHYSICAL_CACHED:
      case PHYSICAL_CACHED_PCT:
      {
         // ZFS ARC is wired kernel memory not reported by page queue counters. Part of it above
         // minimal ARC size is released under memory pressure and is counted as available.
         uint64_t arcSize = 0, arcMin = 0;
         if (ReadSysctlCounter("kstat.zfs.misc.arcstats.size", &arcSize))
            ReadSysctlCounter("kstat.zfs.misc.arcstats.c_min", &arcMin);
         if ((type == PHYSICAL_CACHED) || (type == PHYSICAL_CACHED_PCT))
         {
            if (type == PHYSICAL_CACHED)
               ret_uint64(value, arcSize);
            else
               ret_double(value, static_cast<double>(arcSize) * 100.0 / total, 2);
            break;
         }

         uint64_t inactivePages;
         if (!ReadSysctlCounter("vm.stats.vm.v_inactive_count", &inactivePages))
            return SYSINFO_RC_ERROR;
         uint64_t available = (freePages + inactivePages) * pageSize + ((arcSize > arcMin) ? arcSize - arcMin : 0);
         if (available > total)
            available = total;
         if (type == PHYSICAL_AVAIL)
            ret_uint64(value, available);
         else
            ret_double(value, static_cast<double>(available) * 100.0 / total, 2);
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
