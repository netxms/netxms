/*
** NetXMS subagent for AIX
** Copyright (C) 2004-2025 Victor Kirhenshtein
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

#include "aix_subagent.h"
#include <sys/utsname.h>
#include <sys/vminfo.h>
#include <sys/ipc.h>
#include <sys/msg.h>
#include <utmp.h>
#include <utmpx.h>

/**
 * Handler for System.Uname parameter
 */
LONG H_Uname(const TCHAR *param, const TCHAR *arg, TCHAR *value, AbstractCommSession *session)
{
   struct utsname un;
   if (uname(&un) != 0)
      return SYSINFO_RC_ERROR;
#ifdef UNICODE
   swprintf(value, MAX_RESULT_LENGTH, L"%hs %hs %hs %hs %hs", un.sysname, un.nodename, un.release, un.version, un.machine);
#else
   snprintf(value, MAX_RESULT_LENGTH, "%s %s %s %s %s", un.sysname, un.nodename, un.release, un.version, un.machine);
#endif
   return SYSINFO_RC_SUCCESS;
}

/**
 * Handler for System.Uptime parameter
 */
LONG H_Uptime(const TCHAR *pszParam, const TCHAR *pArg, TCHAR *value, AbstractCommSession *session)
{
   LONG rc = SYSINFO_RC_ERROR;
   int fd = open(UTMP_FILE, O_RDONLY);
   if (fd != -1)
   {
      while(true)
      {
         struct utmp ut;
         if (read(fd, &ut, sizeof(struct utmp)) != sizeof(struct utmp))
            break; // Read error
         if (ut.ut_type == BOOT_TIME)
         {
            ret_uint(value, time(nullptr) - ut.ut_time);
            rc = SYSINFO_RC_SUCCESS;
            break;
         }
      }
      close(fd);
   }
   return rc;
}

/**
 * Handler for System.Memory.Physical.xxx parameters
 */
LONG H_MemoryInfo(const TCHAR *param, const TCHAR *arg, TCHAR *value, AbstractCommSession *session)
{
   struct vminfo vmi;
   LONG rc;

   if (vmgetinfo(&vmi, VMINFO, sizeof(struct vminfo)) == 0)
   {
      switch(CAST_FROM_POINTER(arg, int))
      {
         case MEMINFO_PHYSICAL_AVAILABLE:
            ret_uint64(value, vmi.memavailable);
            break;
         case MEMINFO_PHYSICAL_AVAILABLE_PERC:
            ret_double(value, (double)(vmi.memavailable / getpagesize()) * 100.0 / vmi.memsizepgs, 2);
            break;
         case MEMINFO_PHYSICAL_CACHED:
            ret_uint64(value, vmi.numperm * getpagesize());
            break;
         case MEMINFO_PHYSICAL_CACHED_PERC:
            ret_double(value, (double)vmi.numperm * 100.0 / vmi.memsizepgs, 2);
            break;
         case MEMINFO_PHYSICAL_CLIENT:
            ret_uint64(value, vmi.numclient * getpagesize());
            break;
         case MEMINFO_PHYSICAL_CLIENT_PERC:
            ret_double(value, (double)vmi.numclient * 100.0 / vmi.memsizepgs, 2);
            break;
         case MEMINFO_PHYSICAL_COMP:
            ret_uint64(value, (vmi.memsizepgs - vmi.numfrb - vmi.numperm) * getpagesize());
            break;
         case MEMINFO_PHYSICAL_COMP_PERC:
            ret_double(value, static_cast<double>(vmi.memsizepgs - vmi.numfrb - vmi.numperm) * 100.0 / vmi.memsizepgs, 2);
            break;
         case MEMINFO_PHYSICAL_FREE:
            ret_uint64(value, vmi.numfrb * getpagesize());
            break;
         case MEMINFO_PHYSICAL_FREE_PERC:
            ret_double(value, (double)vmi.numfrb * 100.0 / vmi.memsizepgs, 2);
            break;
         case MEMINFO_PHYSICAL_USED:
            ret_uint64(value, (vmi.memsizepgs - vmi.numfrb) * getpagesize());
            break;
         case MEMINFO_PHYSICAL_USED_PERC:
            ret_double(value, static_cast<double>(vmi.memsizepgs - vmi.numfrb) * 100.0 / vmi.memsizepgs, 2);
            break;
         case MEMINFO_PHYSICAL_TOTAL:
            ret_uint64(value, vmi.memsizepgs * getpagesize());
            break;
         default:
            return SYSINFO_RC_UNSUPPORTED;
      }
      rc = SYSINFO_RC_SUCCESS;
   }
   else
   {
      rc = SYSINFO_RC_ERROR;
   }
   return rc;
}

/**
 * Handler for virtual and swap memory parameters
 */
LONG H_VirtualMemoryInfo(const TCHAR *pszParam, const TCHAR *pArg, TCHAR *value, AbstractCommSession *session)
{
   perfstat_memory_total_t memStats;
   LONG nRet;

	if (perfstat_memory_total(nullptr, &memStats, sizeof(perfstat_memory_total_t), 1) == 1)
	{
		switch(CAST_FROM_POINTER(pArg, int))
		{
			case MEMINFO_SWAP_FREE:
				ret_uint64(value, memStats.pgsp_free * 4096);
				break;
			case MEMINFO_SWAP_FREE_PERC:
				ret_double(value, (double)memStats.pgsp_free * 100.0 / memStats.pgsp_total, 2);
				break;
			case MEMINFO_SWAP_USED:
				ret_uint64(value, (memStats.pgsp_total - memStats.pgsp_free) * 4096);
				break;
			case MEMINFO_SWAP_USED_PERC:
				ret_double(value, ((double)memStats.pgsp_total - memStats.pgsp_free) * 100.0 / memStats.pgsp_total, 2);
				break;
			case MEMINFO_SWAP_TOTAL:
				ret_uint64(value, memStats.pgsp_total * 4096);
				break;
			case MEMINFO_VIRTUAL_ACTIVE:
				ret_uint64(value, memStats.virt_active * 4096);
				break;
			case MEMINFO_VIRTUAL_ACTIVE_PERC:
				ret_double(value, (double)memStats.virt_active * 100.0 / memStats.virt_total);
				break;
			case MEMINFO_VIRTUAL_FREE:
				ret_uint64(value, (memStats.real_free + memStats.pgsp_free) * 4096);
				break;
			case MEMINFO_VIRTUAL_FREE_PERC:
				ret_double(value, ((double)memStats.real_free + memStats.pgsp_free) * 100.0 / memStats.virt_total);
				break;
			case MEMINFO_VIRTUAL_USED:
				ret_uint64(value, (memStats.virt_total - memStats.real_free - memStats.pgsp_free) * 4096);
				break;
			case MEMINFO_VIRTUAL_USED_PERC:
				ret_double(value, ((double)memStats.virt_total - memStats.real_free - memStats.pgsp_free) * 100.0 / memStats.virt_total);
				break;
			case MEMINFO_VIRTUAL_TOTAL:
				ret_uint64(value, memStats.virt_total * 4096);
				break;
         case MEMINFO_VIRTUAL_AVAILABLE:
         case MEMINFO_VIRTUAL_AVAILABLE_PERC:
         {
            struct vminfo vmi;
            if (vmgetinfo(&vmi, VMINFO, sizeof(struct vminfo)) != 0)
               return SYSINFO_RC_ERROR;
            uint64_t available = vmi.memavailable + memStats.pgsp_free * 4096;
            if (CAST_FROM_POINTER(pArg, int) == MEMINFO_VIRTUAL_AVAILABLE)
               ret_uint64(value, available);
            else
               ret_double(value, (memStats.virt_total > 0) ? static_cast<double>(available) * 100.0 / (static_cast<double>(memStats.virt_total) * 4096) : 0, 2);
            break;
         }
         default:
            return SYSINFO_RC_UNSUPPORTED;
		}
		nRet = SYSINFO_RC_SUCCESS;
	}
	else
	{
		nRet = SYSINFO_RC_ERROR;
	}
   return nRet;
}

/**
 * Handler for System.LoadAvg parameters
 */
LONG H_LoadAvg(const TCHAR *param, const TCHAR *arg, TCHAR *value, AbstractCommSession *session)
{
   LONG rc;
   perfstat_cpu_total_t info;
   if (perfstat_cpu_total(nullptr, &info, sizeof(perfstat_cpu_total_t), 1) == 1)
   {
      ret_double(value, (double)info.loadavg[*arg - '0'] / (double)(1 << SBITS));
      rc = SYSINFO_RC_SUCCESS;
   }
   else
   {
      rc = SYSINFO_RC_ERROR;
   }
   return rc;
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

/**
 * Handler for Hardware.System.Manufacturer
 */
LONG H_HardwareManufacturer(const TCHAR *cmd, const TCHAR *arg, TCHAR *value, AbstractCommSession *session)
{
   char buffer[MAX_RESULT_LENGTH];
   if (!ODMReadSysDeviceAttribute("modelname", buffer, sizeof(buffer)))
      return SYSINFO_RC_ERROR;
   char *s = strchr(buffer, ',');
   if (s == nullptr)
      return SYSINFO_RC_UNSUPPORTED;
   *s = 0;
   ret_mbstring(value, buffer);
   return SYSINFO_RC_SUCCESS;
}

/**
 * Handler for Hardware.System.Product
 */
LONG H_HardwareProduct(const TCHAR *cmd, const TCHAR *arg, TCHAR *value, AbstractCommSession *session)
{
   char buffer[MAX_RESULT_LENGTH];
   if (!ODMReadSysDeviceAttribute("modelname", buffer, sizeof(buffer)))
      return SYSINFO_RC_ERROR;
   char *s = strchr(buffer, ',');
   if (s != nullptr)
   {
      s++;
      ret_mbstring(value, s);
   }
   else
   {
      ret_mbstring(value, buffer);
   }
   return SYSINFO_RC_SUCCESS;
}

/**
 * Handler for Hardware.System.MachineId parameter
 */
LONG H_HardwareMachineId(const TCHAR *param, const TCHAR *arg, TCHAR *value, AbstractCommSession *session)
{
   struct utsname un;
   if (uname(&un) != 0)
      return SYSINFO_RC_ERROR;
   ret_mbstring(value, un.machine);
   return SYSINFO_RC_SUCCESS;
}

/**
 * Handler for System.OS.* parameters
 */
LONG H_OSInfo(const TCHAR* cmd, const TCHAR* arg, TCHAR* value, AbstractCommSession* session)
{
   struct utsname un;
   if (uname(&un) != 0)
   {
      nxlog_debug_tag(AIX_DEBUG_TAG, 4, _T("Failed to load info from uname"));
      return SYSINFO_RC_ERROR;
   }

   switch (*arg)
   {
      case 'N': // ProductName
         ret_mbstring(value, un.sysname);
         break;
      case 'V': // Version
         char version[8];
         snprintf(version, 8, "%s.%s", un.version, un.release);
         ret_mbstring(value, version);
         break;
      default:
         return SYSINFO_RC_ERROR;
   }

   return SYSINFO_RC_SUCCESS;
}

/**
 * Cached output of "oslevel -s" (command takes several seconds)
 */
static Mutex s_osLevelLock(MutexType::FAST);
static char s_osLevel[64] = "";
static time_t s_osLevelTimestamp = 0;

/**
 * Handler for System.OS.ServicePack parameter
 */
LONG H_OSServicePack(const TCHAR* cmd, const TCHAR* arg, TCHAR* value, AbstractCommSession* session)
{
   LockGuard lockGuard(s_osLevelLock);

   time_t now = time(nullptr);
   if ((s_osLevel[0] == 0) || (now - s_osLevelTimestamp > 3600))
   {
      LineOutputProcessExecutor pe(_T("/usr/bin/oslevel -s"));
      if (!pe.execute())
      {
         nxlog_debug_tag(AIX_DEBUG_TAG, 4, _T("H_OSServicePack: failed to execute oslevel command"));
         return SYSINFO_RC_ERROR;
      }
      if (!pe.waitForCompletion(30000))
      {
         nxlog_debug_tag(AIX_DEBUG_TAG, 4, _T("H_OSServicePack: oslevel command timed out"));
         return SYSINFO_RC_ERROR;
      }
      const TCHAR *line = pe.getData().get(0);
      if ((pe.getExitCode() != 0) || (line == nullptr) || (*line == 0))
      {
         nxlog_debug_tag(AIX_DEBUG_TAG, 4, _T("H_OSServicePack: oslevel command failed (exit code %u)"), pe.getExitCode());
         return SYSINFO_RC_ERROR;
      }
      size_t bytes = tchar_to_utf8(line, -1, s_osLevel, sizeof(s_osLevel) - 1);
      s_osLevel[bytes] = 0;
      s_osLevelTimestamp = now;
   }
   ret_utf8string(value, s_osLevel);
   return SYSINFO_RC_SUCCESS;
}

/**
 * Handler for System.IsVirtual parameter. AIX always runs in a logical partition under PowerVM hypervisor
 * on current POWER systems.
 */
LONG H_IsVirtual(const TCHAR *param, const TCHAR *arg, TCHAR *value, AbstractCommSession *session)
{
   perfstat_partition_total_t lparstats;
   if (perfstat_partition_total(nullptr, &lparstats, sizeof(perfstat_partition_total_t), 1) != 1)
      return SYSINFO_RC_ERROR;
   ret_int(value, lparstats.type.b.lpar_enabled ? VTYPE_FULL : VTYPE_NONE);
   return SYSINFO_RC_SUCCESS;
}

/**
 * Handler for Hypervisor.Type parameter
 */
LONG H_HypervisorType(const TCHAR *param, const TCHAR *arg, TCHAR *value, AbstractCommSession *session)
{
   perfstat_partition_total_t lparstats;
   if (perfstat_partition_total(nullptr, &lparstats, sizeof(perfstat_partition_total_t), 1) != 1)
      return SYSINFO_RC_ERROR;
   if (!lparstats.type.b.lpar_enabled)
      return SYSINFO_RC_UNSUPPORTED;
   ret_string(value, _T("PowerVM"));
   return SYSINFO_RC_SUCCESS;
}

/**
 * Handler for Hypervisor.Version parameter (system firmware level)
 */
LONG H_HypervisorVersion(const TCHAR *param, const TCHAR *arg, TCHAR *value, AbstractCommSession *session)
{
   char buffer[MAX_RESULT_LENGTH];
   if (!ODMReadSysDeviceAttribute("fwversion", buffer, sizeof(buffer)))
      return SYSINFO_RC_UNSUPPORTED;
   ret_mbstring(value, !strncmp(buffer, "IBM,", 4) ? &buffer[4] : buffer);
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

/**
 * Shutdown/restart thread. Command is executed after short delay to allow sending response to server.
 */
static void ShutdownThread(const TCHAR *command)
{
   nxlog_write_tag(NXLOG_INFO, AIX_DEBUG_TAG, _T("Executing system shutdown command \"%s\" in 2 seconds"), command);
   ThreadSleep(2);
   if (!ProcessExecutor::execute(command))
      nxlog_write_tag(NXLOG_ERROR, AIX_DEBUG_TAG, _T("Cannot execute system shutdown command \"%s\""), command);
}

/**
 * Handler for System.Restart, System.Shutdown, System.HardRestart, and System.HardShutdown actions.
 * Hard variants (reboot -q, halt -q) do not stop running processes and do not run shutdown scripts.
 */
uint32_t H_SystemShutdown(const shared_ptr<ActionExecutionContext>& context)
{
   const TCHAR *command;
   switch(*context->getData<TCHAR>())
   {
      case 'R':
         command = _T("/usr/sbin/shutdown -Fr");
         break;
      case 'S':
         command = _T("/usr/sbin/shutdown -F");
         break;
      case 'r':
         command = _T("/usr/sbin/reboot -q");
         break;
      case 's':
         command = _T("/usr/sbin/halt -q");
         break;
      default:
         return ERR_BAD_ARGUMENTS;
   }
   ThreadCreate(ShutdownThread, command);
   return ERR_SUCCESS;
}
