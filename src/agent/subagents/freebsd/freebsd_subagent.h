/*
** NetXMS subagent for FreeBSD
** Copyright (C) 2004 - 2024 Raden Solutions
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

#ifndef __FREEBSD_SUBAGENT_H__
#define __FREEBSD_SUBAGENT_H__

#include <nms_common.h>
#include <nms_agent.h>

#include <sys/time.h>
#include <sys/types.h>
#include <sys/sysctl.h>
#include <sys/utsname.h>
#include <sys/param.h>
#include <sys/user.h>
#include <fcntl.h>
#include <kvm.h>
#include <paths.h>
#include <pwd.h>

#define SUBAGENT_DEBUG_TAG _T("freebsd")

#include "net.h"
#include "disk.h"

enum
{
   PHYSICAL_AVAIL,
   PHYSICAL_AVAIL_PCT,
   PHYSICAL_BUFFERS,
   PHYSICAL_BUFFERS_PCT,
   PHYSICAL_CACHED,
   PHYSICAL_CACHED_PCT,
   PHYSICAL_FREE,
   PHYSICAL_FREE_PCT,
   PHYSICAL_USED,
   PHYSICAL_USED_PCT,
   PHYSICAL_TOTAL,
   SWAP_FREE,
   SWAP_FREE_PCT,
   SWAP_USED,
   SWAP_USED_PCT,
   SWAP_TOTAL,
   VIRTUAL_AVAIL,
   VIRTUAL_AVAIL_PCT,
   VIRTUAL_FREE,
   VIRTUAL_FREE_PCT,
   VIRTUAL_USED,
   VIRTUAL_USED_PCT,
   VIRTUAL_TOTAL,
};

enum
{
   PROCINFO_CPUTIME,
   PROCINFO_HANDLES,
   PROCINFO_KTIME,
   PROCINFO_MEMPERC,
   PROCINFO_PAGEFAULTS,
   PROCINFO_PRIVATE_MEMPERC,
   PROCINFO_PRIVATE_RSS,
   PROCINFO_RSS,
   PROCINFO_THREADS,
   PROCINFO_UTIME,
   PROCINFO_VMSIZE
};

/**
 * CPU stats
 */
enum
{
   CPU_USAGE_OVERAL,
   CPU_USAGE_USER,
   CPU_USAGE_NICE,
   CPU_USAGE_SYSTEM,
   CPU_USAGE_IDLE,
   CPU_USAGE_IRQ,
   CPU_INTERRUPTS,
   CPU_CONTEXT_SWITCHES,
};

/**
 * Load average intervals
 */
enum
{
	INTERVAL_1MIN,
	INTERVAL_5MIN,
	INTERVAL_15MIN,
};

#define MAKE_CPU_USAGE_PARAM(interval, source)	(const TCHAR *)((((DWORD)(interval)) << 16) | ((DWORD)(source)))
#define CPU_USAGE_PARAM_INTERVAL(p)					((CAST_FROM_POINTER((p), DWORD)) >> 16)
#define CPU_USAGE_PARAM_SOURCE(p)					((CAST_FROM_POINTER((p), DWORD)) & 0x0000FFFF)

#define INFOTYPE_MIN             0
#define INFOTYPE_MAX             1
#define INFOTYPE_AVG             2
#define INFOTYPE_SUM             3

/**
 * I/O stats request types
 */
enum
{
   IOSTAT_NUM_READS,
   IOSTAT_NUM_WRITES,
   IOSTAT_NUM_RBYTES,
   IOSTAT_NUM_WBYTES,
   IOSTAT_IO_TIME,
   IOSTAT_QUEUE,
   IOSTAT_READ_WAIT_TIME,
   IOSTAT_WRITE_WAIT_TIME,
   IOSTAT_WAIT_TIME
};

int ExecSysctl(const char *param, void *buffer, size_t buffSize);
bool ReadSysctlCounter(const char *param, uint64_t *value);
bool GetUserName(uid_t uid, char *buffer, size_t size);
void ReadCPUVendorId();
void StartCpuUsageCollector();
void ShutdownCpuUsageCollector();
void StartIOStatCollector();
void ShutdownIOStatCollector();

LONG H_IOStatsTotal(const TCHAR *, const TCHAR *, TCHAR *, AbstractCommSession *);
LONG H_IOStats(const TCHAR *, const TCHAR *, TCHAR *, AbstractCommSession *);
LONG H_IODeviceList(const TCHAR *, const TCHAR *, StringList *, AbstractCommSession *);

LONG H_ProcessList(const TCHAR *, const TCHAR *, StringList *, AbstractCommSession *);
LONG H_Uptime(const TCHAR *, const TCHAR *, TCHAR *, AbstractCommSession *);
LONG H_Uname(const TCHAR *, const TCHAR *, TCHAR *, AbstractCommSession *);
LONG H_CpuInfo(const TCHAR *, const TCHAR *, TCHAR *, AbstractCommSession *);
LONG H_CpuInfoEx(const TCHAR *, const TCHAR *, TCHAR *, AbstractCommSession *);
LONG H_CpuCountOnline(const TCHAR *, const TCHAR *, TCHAR *, AbstractCommSession *);
LONG H_CpuLoad(const TCHAR *, const TCHAR *, TCHAR *, AbstractCommSession *);
LONG H_CpuUsage(const TCHAR *, const TCHAR *, TCHAR *, AbstractCommSession *);
LONG H_CpuUsageEx(const TCHAR *, const TCHAR *, TCHAR *, AbstractCommSession *);
LONG H_CpuInstanceList(const TCHAR *, const TCHAR *, StringList *, AbstractCommSession *);
LONG H_CpuCswitch(const TCHAR *param, const TCHAR *arg, TCHAR *value, AbstractCommSession *session);
LONG H_CpuInterrupts(const TCHAR *param, const TCHAR *arg, TCHAR *value, AbstractCommSession *session);
LONG H_CpuVendorId(const TCHAR *param, const TCHAR *arg, TCHAR *value, AbstractCommSession *session);
LONG H_IsVirtual(const TCHAR *param, const TCHAR *arg, TCHAR *value, AbstractCommSession *session);
LONG H_HypervisorType(const TCHAR *param, const TCHAR *arg, TCHAR *value, AbstractCommSession *session);
LONG H_HypervisorVersion(const TCHAR *param, const TCHAR *arg, TCHAR *value, AbstractCommSession *session);
LONG H_InstalledProducts(const TCHAR *cmd, const TCHAR *arg, Table *value, AbstractCommSession *session);
LONG H_ProcessCount(const TCHAR *, const TCHAR *, TCHAR *, AbstractCommSession *);
LONG H_ProcessInfo(const TCHAR *, const TCHAR *, TCHAR *, AbstractCommSession *);
LONG H_ProcessTable(const TCHAR *cmd, const TCHAR *arg, Table *value, AbstractCommSession *);
LONG H_HandleCount(const TCHAR *, const TCHAR *, TCHAR *, AbstractCommSession *);
LONG H_OpenFilesTable(const TCHAR *, const TCHAR *, Table *, AbstractCommSession *);
LONG H_ConnectedUsers(const TCHAR *, const TCHAR *, TCHAR *, AbstractCommSession *);
LONG H_UserSessionList(const TCHAR *, const TCHAR *, StringList *, AbstractCommSession *);
LONG H_UserSessionTable(const TCHAR *, const TCHAR *, Table *, AbstractCommSession *);
LONG H_ServiceList(const TCHAR *, const TCHAR *, StringList *, AbstractCommSession *);
LONG H_ServiceTable(const TCHAR *, const TCHAR *, Table *, AbstractCommSession *);
LONG H_ServiceState(const TCHAR *, const TCHAR *, TCHAR *, AbstractCommSession *);
LONG H_NetworkAdaptersTable(const TCHAR *, const TCHAR *, Table *, AbstractCommSession *);
LONG H_StorageDeviceTable(const TCHAR *, const TCHAR *, Table *, AbstractCommSession *);
uint32_t H_ServiceControl(const shared_ptr<ActionExecutionContext>& context);
uint32_t H_UninstallProduct(const shared_ptr<ActionExecutionContext>& context);
LONG H_MemoryInfo(const TCHAR *, const TCHAR *, TCHAR *, AbstractCommSession *);
LONG H_OSInfo(const TCHAR*, const TCHAR*, TCHAR*, AbstractCommSession*);
LONG H_SourcePkgSupport(const TCHAR *, const TCHAR *, TCHAR *, AbstractCommSession *);

#endif // __FREEBSD_SUBAGENT_H__
