/*
** NetXMS subagent for SunOS/Solaris
** Copyright (C) 2004-2026 Victor Kirhenshtein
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
** File: system.cpp
**
**/

#include "sunos_subagent.h"

// one of system headers includes conflicting declaration of struct uuid
// the following define will hide it
#define uuid ___uuid

#include <sys/sysinfo.h>
#include <sys/systeminfo.h>
#include <sys/swap.h>
#include <sys/param.h>
#include <sys/types.h>
#include <sys/ipc.h>
#include <sys/msg.h>
#include <utmpx.h>

#ifdef __sparc
#include <libdevinfo.h>
#endif

#undef uuid

/**
 * Get numeric value of named kstat as unsigned 64 bit integer
 */
static uint64_t KStatNamedToUInt64(const kstat_named_t *kn)
{
   switch(kn->data_type)
   {
      case KSTAT_DATA_INT32:
         return static_cast<uint64_t>(kn->value.i32);
      case KSTAT_DATA_UINT32:
         return kn->value.ui32;
      case KSTAT_DATA_INT64:
         return static_cast<uint64_t>(kn->value.i64);
      case KSTAT_DATA_UINT64:
         return kn->value.ui64;
      default:
         return 0;
   }
}

/**
 * Handler for System.Uname parameter
 */
LONG H_Uname(const TCHAR *pszParam, const TCHAR *pArg, TCHAR *pValue, AbstractCommSession *session)
{
   static int sysCodes[7] =
   {
      SI_SYSNAME,
      SI_HOSTNAME,
      SI_RELEASE,
      SI_VERSION,
      SI_MACHINE,
      SI_ARCHITECTURE,
      SI_PLATFORM
   };

   char sysStr[7][64];
   for(int i = 0; i < 7; i++)
      if (sysinfo(sysCodes[i], sysStr[i], 64) == -1)
         return SYSINFO_RC_ERROR;

   _sntprintf(pValue, MAX_RESULT_LENGTH, _T("%hs %hs %hs %hs %hs %hs %hs"),
         sysStr[0], sysStr[1], sysStr[2], sysStr[3], sysStr[4], sysStr[5], sysStr[6]);
   return SYSINFO_RC_SUCCESS;
}

/**
 * Handler for System.Uptime parameter. gethrtime() cannot be used because on sun4v it is not
 * related to operating system boot time.
 */
LONG H_Uptime(const TCHAR *pszParam, const TCHAR *pArg, TCHAR *pValue, AbstractCommSession *session)
{
   kstat_named_t kn;
   LONG rc = ReadKStatValue("unix", 0, "system_misc", "boot_time", nullptr, &kn);
   if (rc != SYSINFO_RC_SUCCESS)
      return SYSINFO_RC_ERROR;

   time_t bootTime = static_cast<time_t>(KStatNamedToUInt64(&kn));
   time_t now = time(nullptr);
   ret_uint(pValue, (now > bootTime) ? static_cast<uint32_t>(now - bootTime) : 0);
   return SYSINFO_RC_SUCCESS;
}

/**
 * Handler for System.CPU.LoadAvg
 */
LONG H_LoadAvg(const TCHAR *pszParam, const TCHAR *pArg, TCHAR *pValue, AbstractCommSession *session)
{
   static const char *statNames[] = { "avenrun_1min", "avenrun_5min", "avenrun_15min" };

   kstat_named_t kn;
   LONG rc = ReadKStatValue("unix", 0, "system_misc", statNames[CAST_FROM_POINTER(pArg, int)], nullptr, &kn);
   if (rc != SYSINFO_RC_SUCCESS)
      return SYSINFO_RC_ERROR;

   _sntprintf(pValue, MAX_RESULT_LENGTH, _T("%0.02f"), static_cast<double>(KStatNamedToUInt64(&kn)) / 256.0);
   return SYSINFO_RC_SUCCESS;
}

/**
 * Handler for System.KStat(*)
 */
LONG H_KStat(const TCHAR *pszParam, const TCHAR *pArg, TCHAR *pValue, AbstractCommSession *session)
{
   char module[128], name[128], instanceText[16], stat[128];
   if ((!AgentGetParameterArgA(pszParam, 1, module, sizeof(module))) ||
       (!AgentGetParameterArgA(pszParam, 2, instanceText, sizeof(instanceText))) ||
       (!AgentGetParameterArgA(pszParam, 3, name, sizeof(name))) ||
       (!AgentGetParameterArgA(pszParam, 4, stat, sizeof(stat))))
      return SYSINFO_RC_UNSUPPORTED;

   int instance;
   if (instanceText[0] != 0)
   {
      char *eptr;
      instance = static_cast<int>(strtol(instanceText, &eptr, 0));
      if (*eptr != 0)
         return SYSINFO_RC_UNSUPPORTED;
   }
   else
   {
      instance = 0;
   }

   return ReadKStatValue(module, instance, name, stat, pValue, nullptr);
}

/**
 * Handler for System.CPU.Count
 */
LONG H_CPUCount(const TCHAR *pszParam, const TCHAR *pArg, TCHAR *pValue, AbstractCommSession *session)
{
   return ReadKStatValue("unix", 0, "system_misc", "ncpus", pValue, nullptr);
}

/**
 * Read value of named kstat. Uses shared kstat handle.
 */
LONG ReadKStatValue(const char *module, int instance, const char *name, const char *stat, TCHAR *value, kstat_named_t *rawValue)
{
   LONG rc = SYSINFO_RC_ERROR;

   kstat_lock();
   kstat_ctl_t *kc = GetSharedKStatHandle();
   if (kc != nullptr)
   {
      kstat_t *kp = kstat_lookup(kc, const_cast<char*>(module), instance, const_cast<char*>(name));
      if (kp != nullptr)
      {
         if (kstat_read(kc, kp, nullptr) != -1)
         {
            kstat_named_t *kn = static_cast<kstat_named_t*>(kstat_data_lookup(kp, const_cast<char*>(stat)));
            if (kn != nullptr)
            {
               if (value != nullptr)
               {
                  switch(kn->data_type)
                  {
                     case KSTAT_DATA_CHAR:
                        ret_mbstring(value, kn->value.c);
                        break;
                     case KSTAT_DATA_INT32:
                        ret_int(value, kn->value.i32);
                        break;
                     case KSTAT_DATA_UINT32:
                        ret_uint(value, kn->value.ui32);
                        break;
                     case KSTAT_DATA_INT64:
                        ret_int64(value, kn->value.i64);
                        break;
                     case KSTAT_DATA_UINT64:
                        ret_uint64(value, kn->value.ui64);
                        break;
                     case KSTAT_DATA_FLOAT:
                        ret_double(value, kn->value.f);
                        break;
                     case KSTAT_DATA_DOUBLE:
                        ret_double(value, kn->value.d);
                        break;
                     case KSTAT_DATA_STRING:
                        ret_mbstring(value, KSTAT_NAMED_STR_PTR(kn) != nullptr ? KSTAT_NAMED_STR_PTR(kn) : "");
                        break;
                     default:
                        ret_int(value, 0);
                        break;
                  }
               }

               if (rawValue != nullptr)
                  memcpy(rawValue, kn, sizeof(kstat_named_t));

               rc = SYSINFO_RC_SUCCESS;
            }
            else
            {
               nxlog_debug_tag(DEBUG_TAG, 6, _T("ReadKStatValue(%hs,%d,%hs,%hs): kstat_data_lookup failed (%s)"), module, instance, name, stat, _tcserror(errno));
               rc = SYSINFO_RC_NO_SUCH_INSTANCE;
            }
         }
         else
         {
            nxlog_debug_tag(DEBUG_TAG, 6, _T("ReadKStatValue(%hs,%d,%hs,%hs): kstat_read failed (%s)"), module, instance, name, stat, _tcserror(errno));
         }
      }
      else
      {
         nxlog_debug_tag(DEBUG_TAG, 6, _T("ReadKStatValue(%hs,%d,%hs,%hs): kstat_lookup failed (%s)"), module, instance, name, stat, _tcserror(errno));
         rc = SYSINFO_RC_NO_SUCH_INSTANCE;
      }
   }
   kstat_unlock();

   return rc;
}

/**
 * Swap information (all counters are in pages)
 */
static Mutex s_swapInfoMutex;
static time_t s_lastSwapInfoUpdate = 0;
static uint64_t s_swapFree = 0;
static uint64_t s_swapTotal = 0;

/**
 * Update swap info. Must be called with swap info mutex locked.
 */
static void UpdateSwapInfo()
{
   int num = swapctl(SC_GETNSWP, nullptr);
   if (num == -1)
   {
      nxlog_debug_tag(DEBUG_TAG, 6, _T("UpdateSwapInfo: call to swapctl(SC_GETNSWP) failed (%s)"), _tcserror(errno));
      return;
   }

   if (num == 0)
   {
      s_swapTotal = 0;
      s_swapFree = 0;
      return;
   }

   // Allow for swap devices added between two swapctl calls
   num += 4;
   swaptbl_t *swapTable = static_cast<swaptbl_t*>(MemAlloc(num * sizeof(swapent_t) + sizeof(swaptbl_t)));
   swapTable->swt_n = num;
   char path[MAXPATHLEN];
   for (int i = 0; i < num; i++)
      swapTable->swt_ent[i].ste_path = path;

   int count = swapctl(SC_LIST, swapTable);
   if (count == -1)
   {
      nxlog_debug_tag(DEBUG_TAG, 6, _T("UpdateSwapInfo: call to swapctl(SC_LIST) failed (%s)"), _tcserror(errno));
      MemFree(swapTable);
      return;
   }

   uint64_t totalPages = 0;
   uint64_t freePages = 0;
   for(int i = 0; (i < count) && (i < num); i++)
   {
      totalPages += static_cast<uint64_t>(swapTable->swt_ent[i].ste_pages);
      freePages += static_cast<uint64_t>(swapTable->swt_ent[i].ste_free);
   }
   MemFree(swapTable);

   s_swapTotal = totalPages;
   s_swapFree = freePages;
}

/**
 * Get swap total and free size in bytes, updating cached information if needed
 */
static void GetSwapInfo(uint64_t *total, uint64_t *free)
{
   uint64_t pageSize = sysconf(_SC_PAGESIZE);
   LockGuard lockGuard(s_swapInfoMutex);
   time_t now = time(nullptr);
   if (now - s_lastSwapInfoUpdate > 10)   // older than 10 seconds
   {
      UpdateSwapInfo();
      s_lastSwapInfoUpdate = now;
   }
   *total = s_swapTotal * pageSize;
   *free = s_swapFree * pageSize;
}

/**
 * Read ZFS ARC size and minimal ARC size (both are 0 if ZFS is not in use). ARC is shared by all zones
 * and is not part of memory of non-global zone (where ARC statistics are host-wide), so both are reported
 * as 0 in non-global zone.
 */
static void ReadArcSize(uint64_t *size, uint64_t *minSize)
{
   if (!(g_flags & SF_GLOBAL_ZONE))
   {
      *size = 0;
      *minSize = 0;
      return;
   }

   kstat_named_t kn;
   *size = (ReadKStatValue("zfs", 0, "arcstats", "size", nullptr, &kn) == SYSINFO_RC_SUCCESS) ? KStatNamedToUInt64(&kn) : 0;
   *minSize = (ReadKStatValue("zfs", 0, "arcstats", "c_min", nullptr, &kn) == SYSINFO_RC_SUCCESS) ? KStatNamedToUInt64(&kn) : 0;
}

/**
 * Get amount of available physical memory. ZFS ARC is kernel memory not reported as free. Part of it
 * above minimal ARC size is released under memory pressure and is counted as available.
 */
static uint64_t GetAvailableMemory(uint64_t freeMem, uint64_t total)
{
   uint64_t arcSize, arcMin;
   ReadArcSize(&arcSize, &arcMin);
   uint64_t available = freeMem + ((arcSize > arcMin) ? arcSize - arcMin : 0);
   return std::min(available, total);
}

/**
 * Calculate percentage
 */
static inline double Percentage(uint64_t value, uint64_t total)
{
   return (total > 0) ? static_cast<double>(value) * 100.0 / static_cast<double>(total) : 0;
}

/**
 * Handler for System.Memory.* parameters
 */
LONG H_MemoryInfo(const TCHAR *pszParam, const TCHAR *pArg, TCHAR *pValue, AbstractCommSession *session)
{
   int type = CAST_FROM_POINTER(pArg, int);

   uint64_t pageSize = sysconf(_SC_PAGESIZE);
   uint64_t total = static_cast<uint64_t>(sysconf(_SC_PHYS_PAGES)) * pageSize;

   kstat_named_t kn;
   if (ReadKStatValue("unix", 0, "system_pages", "freemem", nullptr, &kn) != SYSINFO_RC_SUCCESS)
      return SYSINFO_RC_ERROR;
   uint64_t freeMem = std::min(KStatNamedToUInt64(&kn) * pageSize, total);

   uint64_t swapTotal = 0, swapFree = 0;
   if ((type >= MEMINFO_SWAP_FREE) && (type <= MEMINFO_VIRTUAL_USEDPCT))
      GetSwapInfo(&swapTotal, &swapFree);

   switch(type)
   {
      case MEMINFO_PHYSICAL_AVAILABLE:
         ret_uint64(pValue, GetAvailableMemory(freeMem, total));
         break;
      case MEMINFO_PHYSICAL_AVAILABLEPCT:
         ret_double(pValue, Percentage(GetAvailableMemory(freeMem, total), total), 2);
         break;
      case MEMINFO_PHYSICAL_CACHED:
      case MEMINFO_PHYSICAL_CACHEDPCT:
      {
         uint64_t arcSize, arcMin;
         ReadArcSize(&arcSize, &arcMin);
         if (type == MEMINFO_PHYSICAL_CACHED)
            ret_uint64(pValue, arcSize);
         else
            ret_double(pValue, Percentage(arcSize, total), 2);
         break;
      }
      case MEMINFO_PHYSICAL_FREE:
         ret_uint64(pValue, freeMem);
         break;
      case MEMINFO_PHYSICAL_FREEPCT:
         ret_double(pValue, Percentage(freeMem, total), 2);
         break;
      case MEMINFO_PHYSICAL_TOTAL:
         ret_uint64(pValue, total);
         break;
      case MEMINFO_PHYSICAL_USED:
         ret_uint64(pValue, total - freeMem);
         break;
      case MEMINFO_PHYSICAL_USEDPCT:
         ret_double(pValue, Percentage(total - freeMem, total), 2);
         break;
      case MEMINFO_SWAP_FREE:
         ret_uint64(pValue, swapFree);
         break;
      case MEMINFO_SWAP_FREEPCT:
         ret_double(pValue, Percentage(swapFree, swapTotal), 2);
         break;
      case MEMINFO_SWAP_TOTAL:
         ret_uint64(pValue, swapTotal);
         break;
      case MEMINFO_SWAP_USED:
         ret_uint64(pValue, swapTotal - swapFree);
         break;
      case MEMINFO_SWAP_USEDPCT:
         ret_double(pValue, Percentage(swapTotal - swapFree, swapTotal), 2);
         break;
      case MEMINFO_VIRTUAL_AVAILABLE:
         ret_uint64(pValue, GetAvailableMemory(freeMem, total) + swapFree);
         break;
      case MEMINFO_VIRTUAL_AVAILABLEPCT:
         ret_double(pValue, Percentage(GetAvailableMemory(freeMem, total) + swapFree, total + swapTotal), 2);
         break;
      case MEMINFO_VIRTUAL_FREE:
         ret_uint64(pValue, freeMem + swapFree);
         break;
      case MEMINFO_VIRTUAL_FREEPCT:
         ret_double(pValue, Percentage(freeMem + swapFree, total + swapTotal), 2);
         break;
      case MEMINFO_VIRTUAL_TOTAL:
         ret_uint64(pValue, total + swapTotal);
         break;
      case MEMINFO_VIRTUAL_USED:
         ret_uint64(pValue, (total - freeMem) + (swapTotal - swapFree));
         break;
      case MEMINFO_VIRTUAL_USEDPCT:
         ret_double(pValue, Percentage((total - freeMem) + (swapTotal - swapFree), total + swapTotal), 2);
         break;
      default:
         return SYSINFO_RC_UNSUPPORTED;
   }
   return SYSINFO_RC_SUCCESS;
}

/**
 * Handler for System.MsgQueue.* parameters
 */
LONG H_SysMsgQueue(const TCHAR *param, const TCHAR *arg, TCHAR *value, AbstractCommSession *session)
{
   TCHAR buffer[64];
   if (!AgentGetParameterArg(param, 1, buffer, 64))
      return SYSINFO_RC_UNSUPPORTED;

   int queueId = -1;
   if (buffer[0] == _T('@'))  // queue identified by ID
   {
      TCHAR *eptr;
      queueId = (int)_tcstol(&buffer[1], &eptr, 0);
      if ((queueId < 0) || (*eptr != 0))
         return SYSINFO_RC_UNSUPPORTED;   // Invalid queue ID
   }
   else  // queue identified by key
   {
      TCHAR *eptr;
      key_t key = (key_t)_tcstoul(buffer, &eptr, 0);
      if (*eptr != 0)
         return SYSINFO_RC_UNSUPPORTED;   // Invalid key
      queueId = msgget(key, 0);
      if (queueId < 0)
         return (errno == ENOENT) ? SYSINFO_RC_NO_SUCH_INSTANCE : SYSINFO_RC_ERROR;
   }

   struct msqid_ds data;
   if (msgctl(queueId, IPC_STAT, &data) != 0)
      return ((errno == EIDRM) || (errno == EINVAL)) ? SYSINFO_RC_NO_SUCH_INSTANCE : SYSINFO_RC_ERROR;

   switch((char)*arg)
   {
      case 'b':
         ret_uint64(value, (UINT64)data.msg_cbytes);
         break;
      case 'B':
         ret_uint64(value, (UINT64)data.msg_qbytes);
         break;
      case 'c':
         ret_uint64(value, (UINT64)data.msg_ctime);
         break;
      case 'm':
         ret_uint64(value, (UINT64)data.msg_qnum);
         break;
      case 'r':
         ret_uint64(value, (UINT64)data.msg_rtime);
         break;
      case 's':
         ret_uint64(value, (UINT64)data.msg_stime);
         break;
      default:
         return SYSINFO_RC_UNSUPPORTED;
   }
   return SYSINFO_RC_SUCCESS;
}

#ifdef __sparc

/**
 * Read system model from OpenBoot PROM ("banner-name" property of root node, for example "SPARC T4-1").
 * Falls back to root node name (for example "ORCL,SPARC-T4-1").
 */
static bool ReadSystemModel(char *buffer, size_t size)
{
   di_node_t root = di_init("/", DINFOPROP);
   if (root == DI_NODE_NIL)
   {
      nxlog_debug_tag(DEBUG_TAG, 4, _T("ReadSystemModel: di_init failed (%s)"), _tcserror(errno));
      return false;
   }

   bool success = false;
   di_prom_handle_t ph = di_prom_init();
   if (ph != DI_PROM_HANDLE_NIL)
   {
      unsigned char *data;
      int len = di_prom_prop_lookup_bytes(ph, root, "banner-name", &data);
      if ((len > 0) && (data[0] != 0))
      {
         size_t l = std::min(static_cast<size_t>(len), size - 1);
         memcpy(buffer, data, l);
         buffer[l] = 0;
         success = true;
      }
      di_prom_fini(ph);
   }

   if (!success)
   {
      const char *name = di_node_name(root);
      if ((name != nullptr) && (*name != 0))
      {
         strlcpy(buffer, name, size);
         success = true;
      }
   }

   di_fini(root);
   return success;
}

/**
 * Handler for hardware information parameters on SPARC platform
 */
LONG H_SystemHardwareInfo(const TCHAR *param, const TCHAR *arg, TCHAR *value, AbstractCommSession *session)
{
   char buffer[256];
   if (*arg == 'M')
   {
      if (sysinfo(SI_HW_PROVIDER, buffer, sizeof(buffer)) < 0)
         return SYSINFO_RC_ERROR;
   }
   else
   {
      if (!ReadSystemModel(buffer, sizeof(buffer)))
         return SYSINFO_RC_ERROR;
   }
   ret_mbstring(value, buffer);
   return SYSINFO_RC_SUCCESS;
}

#endif

/**
 * Get OS name from first line of /etc/release
 */
static bool GetPrettyOSName(char *buffer, size_t size)
{
   int fd = open("/etc/release", O_RDONLY);
   if (fd == -1)
   {
      nxlog_debug_tag(DEBUG_TAG, 7, _T("Failed to open /etc/release file"));
      return false;
   }

   ssize_t bytes = read(fd, buffer, size - 1);
   close(fd);
   if (bytes < 1)
   {
      nxlog_debug_tag(DEBUG_TAG, 7, _T("Failed to read from /etc/release file"));
      return false;
   }
   buffer[bytes] = 0;

   char *eol = strchr(buffer, '\n');
   if (eol == nullptr)
   {
      nxlog_debug_tag(DEBUG_TAG, 7, _T("Failed to read OS name from /etc/release file - buffer too short"));
      return false;
   }
   *eol = 0;

   TrimA(buffer);
   return true;
}

/**
 * Read value from /etc/os-release (available since Solaris 11.4)
 */
static bool ReadOSReleaseValue(const char *key, char *buffer, size_t size)
{
   FILE *f = fopen("/etc/os-release", "r");
   if (f == nullptr)
      return false;

   size_t keyLen = strlen(key);
   bool found = false;
   char line[1024];
   while(fgets(line, sizeof(line), f) != nullptr)
   {
      if (strncmp(line, key, keyLen) || (line[keyLen] != '='))
         continue;
      char *v = &line[keyLen + 1];
      char *eol = strchr(v, '\n');
      if (eol != nullptr)
         *eol = 0;
      size_t len = strlen(v);
      if ((len >= 2) && ((v[0] == '"') || (v[0] == '\'')) && (v[len - 1] == v[0]))
      {
         v[len - 1] = 0;
         v++;
      }
      strlcpy(buffer, v, size);
      found = true;
      break;
   }
   fclose(f);
   return found;
}

/**
 * Handler for System.OS.* parameters
 */
LONG H_OSInfo(const TCHAR *cmd, const TCHAR *arg, TCHAR *value, AbstractCommSession *session)
{
   char buffer[128];
   switch (*arg)
   {
      case 'N': // ProductName
         if (!GetPrettyOSName(buffer, sizeof(buffer)) && (sysinfo(SI_SYSNAME, buffer, sizeof(buffer)) == -1))
         {
            nxlog_debug_tag(DEBUG_TAG, 4, _T("Failed to get sysname from sysinfo"));
            return SYSINFO_RC_ERROR;
         }
         ret_mbstring(value, buffer);
         break;
      case 'V': // Version
         if (sysinfo(SI_VERSION, buffer, sizeof(buffer)) == -1)
         {
            nxlog_debug_tag(DEBUG_TAG, 4, _T("Failed to get version from sysinfo"));
            return SYSINFO_RC_ERROR;
         }
         ret_mbstring(value, buffer);
         break;
      case 'B': // Build
         if (!ReadOSReleaseValue("BUILD_ID", buffer, sizeof(buffer)))
            return SYSINFO_RC_UNSUPPORTED;
         ret_mbstring(value, buffer);
         break;
      case 'T': // ProductType
         if (!ReadOSReleaseValue("VARIANT", buffer, sizeof(buffer)))
            return SYSINFO_RC_UNSUPPORTED;
         ret_mbstring(value, buffer);
         break;
      default:
         return SYSINFO_RC_UNSUPPORTED;
   }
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
   char remoteHost[260];
   time_t loginTime;
};

/**
 * Copy fixed size utmpx field (may be not terminated)
 */
static void CopyUtmpxField(char *dst, size_t dstSize, const char *src, size_t srcSize)
{
   size_t len = strnlen(src, srcSize);
   if (len >= dstSize)
      len = dstSize - 1;
   memcpy(dst, src, len);
   dst[len] = 0;
}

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
      CopyUtmpxField(info->user, sizeof(info->user), rec->ut_user, sizeof(rec->ut_user));
      CopyUtmpxField(info->terminal, sizeof(info->terminal), rec->ut_line, sizeof(rec->ut_line));
      CopyUtmpxField(info->remoteHost, sizeof(info->remoteHost), rec->ut_host, sizeof(rec->ut_host));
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

/**
 * Shutdown/restart thread. Command is executed after short delay to allow sending response to server.
 */
static void ShutdownThread(const TCHAR *command)
{
   nxlog_write_tag(NXLOG_INFO, DEBUG_TAG, _T("Executing system shutdown command \"%s\" in 2 seconds"), command);
   ThreadSleep(2);
   if (!ProcessExecutor::execute(command))
      nxlog_write_tag(NXLOG_ERROR, DEBUG_TAG, _T("Cannot execute system shutdown command \"%s\""), command);
}

/**
 * Handler for System.Restart, System.Shutdown, System.HardRestart, and System.HardShutdown actions.
 * Hard variants (reboot -q, poweroff -q) do not run shutdown scripts and do not stop services.
 */
uint32_t H_SystemShutdown(const shared_ptr<ActionExecutionContext>& context)
{
   const TCHAR *command;
   switch(*context->getData<TCHAR>())
   {
      case 'R':
         command = _T("/usr/sbin/shutdown -y -g0 -i6");
         break;
      case 'S':
         command = _T("/usr/sbin/shutdown -y -g0 -i5");
         break;
      case 'r':
         command = _T("/usr/sbin/reboot -q");
         break;
      case 's':
         command = _T("/usr/sbin/poweroff -q");
         break;
      default:
         return ERR_BAD_ARGUMENTS;
   }
   ThreadCreate(ShutdownThread, command);
   return ERR_SUCCESS;
}
