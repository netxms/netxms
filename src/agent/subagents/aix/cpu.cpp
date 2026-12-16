/*
** NetXMS subagent for AIX
** Copyright (C) 2004-2023 Victor Kirhenshtein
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
** File: cpu.cpp
**
**/

#include "aix_subagent.h"

#define CPU_USAGE_SLOTS       900      /* 60 sec * 15 min => 900 sec */

/**
 * Collector data
 */
static THREAD s_cpuUsageCollector = INVALID_THREAD_HANDLE;
static Mutex s_cpuUsageMutex(MutexType::FAST);
static Condition s_stopCondition(true);
static uint64_t *s_lastUser;
static uint64_t *s_lastSystem;
static uint64_t *s_lastIdle;
static uint64_t *s_lastIoWait;
static bool *s_cpuOnline;
static double *s_cpuUsage;
static double *s_cpuUsageUser;
static double *s_cpuUsageSystem;
static double *s_cpuUsageIdle;
static double *s_cpuUsageIoWait;

static u_longlong_t s_lastPhysicalUser;
static u_longlong_t s_lastPhysicalSystem;
static u_longlong_t s_lastPhysicalIdle;
static u_longlong_t s_lastPhysicalIoWait;
static double *s_cpuPhysicalUsage;
static double *s_cpuPhysicalUsageUser;
static double *s_cpuPhysicalUsageSystem;
static double *s_cpuPhysicalUsageIdle;
static double *s_cpuPhysicalUsageIoWait;

static perfstat_cpu_t *s_cpuStats;

static int s_currentSlot = 0;
static int s_maxCPU = 0;

static uint64_t s_lastContextSwitches = 0;
static uint64_t s_lastInterrupts = 0;
static uint32_t s_contextSwitches = 0;   // per second
static uint32_t s_interrupts = 0;        // per second

/**
 * Calculate counter delta. Counter going backwards (CPU reconfiguration) gives 0.
 */
static inline uint64_t CounterDelta(uint64_t curr, uint64_t last)
{
   return (curr >= last) ? curr - last : 0;
}

/**
 * Update usage slots for given CPU (0 is total, 1..N are individual CPUs)
 */
static void UpdateCpuUsage(int cpu, uint64_t user, uint64_t system, uint64_t idle, uint64_t iowait)
{
   uint64_t userDelta = CounterDelta(user, s_lastUser[cpu]);
   uint64_t systemDelta = CounterDelta(system, s_lastSystem[cpu]);
   uint64_t idleDelta = CounterDelta(idle, s_lastIdle[cpu]);
   uint64_t iowaitDelta = CounterDelta(iowait, s_lastIoWait[cpu]);
   uint64_t totalDelta = userDelta + systemDelta + idleDelta + iowaitDelta;

   int slot = cpu * CPU_USAGE_SLOTS + s_currentSlot;
   if (totalDelta > 0)
   {
      double onePercent = static_cast<double>(totalDelta) / 100.0;
      s_cpuUsageUser[slot] = static_cast<double>(userDelta) / onePercent;
      s_cpuUsageSystem[slot] = static_cast<double>(systemDelta) / onePercent;
      s_cpuUsageIdle[slot] = static_cast<double>(idleDelta) / onePercent;
      s_cpuUsageIoWait[slot] = static_cast<double>(iowaitDelta) / onePercent;
      s_cpuUsage[slot] = 100.0 - static_cast<double>(idleDelta) / onePercent;
   }
   else
   {
      s_cpuUsageUser[slot] = 0;
      s_cpuUsageSystem[slot] = 0;
      s_cpuUsageIdle[slot] = 100;
      s_cpuUsageIoWait[slot] = 0;
      s_cpuUsage[slot] = 0;
   }

   s_lastUser[cpu] = user;
   s_lastSystem[cpu] = system;
   s_lastIdle[cpu] = idle;
   s_lastIoWait[cpu] = iowait;
}

/**
 * Get CPU index from perfstat CPU name (cpuN)
 */
static int CpuIndexFromName(const char *name, int defaultIndex)
{
   if (strncmp(name, "cpu", 3))
      return defaultIndex;
   char *eptr;
   int index = static_cast<int>(strtol(&name[3], &eptr, 10));
   return ((*eptr == 0) && (eptr != &name[3])) ? index : defaultIndex;
}

/**
 * Stats collector
 */
static void CpuUsageCollector()
{
   LockGuard lockGuard(s_cpuUsageMutex);

   if (s_currentSlot == CPU_USAGE_SLOTS)
      s_currentSlot = 0;

   perfstat_cpu_total_t cpuTotals;
   if (perfstat_cpu_total(nullptr, &cpuTotals, sizeof(perfstat_cpu_total_t), 1) == 1)
   {
      UpdateCpuUsage(0, cpuTotals.user, cpuTotals.sys, cpuTotals.idle, cpuTotals.wait);

      uint64_t interrupts = cpuTotals.devintrs + cpuTotals.softintrs + cpuTotals.decrintrs;
      if (s_lastContextSwitches != 0)
      {
         s_contextSwitches = static_cast<uint32_t>(CounterDelta(cpuTotals.pswitch, s_lastContextSwitches));
         s_interrupts = static_cast<uint32_t>(CounterDelta(interrupts, s_lastInterrupts));
      }
      s_lastContextSwitches = cpuTotals.pswitch;
      s_lastInterrupts = interrupts;

      perfstat_id_t firstcpu;
      strcpy(firstcpu.name, FIRST_CPU);
      int cpuCount = perfstat_cpu(&firstcpu, s_cpuStats, sizeof(perfstat_cpu_t), s_maxCPU);
      if (cpuCount < 0)
      {
         nxlog_debug_tag(AIX_DEBUG_TAG, 6, _T("Call to perfstat_cpu failed (%s)"), _tcserror(errno));
         cpuCount = 0;
      }

      memset(s_cpuOnline, 0, sizeof(bool) * s_maxCPU);
      for(int i = 0; i < cpuCount; i++)
      {
         int cpu = CpuIndexFromName(s_cpuStats[i].name, i);
         if ((cpu < 0) || (cpu >= s_maxCPU))
            continue;
         s_cpuOnline[cpu] = true;
         UpdateCpuUsage(cpu + 1, s_cpuStats[i].user, s_cpuStats[i].sys, s_cpuStats[i].idle, s_cpuStats[i].wait);
      }

      // CPUs not reported in this sample are offline
      for(int cpu = 0; cpu < s_maxCPU; cpu++)
      {
         if (s_cpuOnline[cpu])
            continue;
         int slot = (cpu + 1) * CPU_USAGE_SLOTS + s_currentSlot;
         s_cpuUsageUser[slot] = 0;
         s_cpuUsageSystem[slot] = 0;
         s_cpuUsageIdle[slot] = 0;
         s_cpuUsageIoWait[slot] = 0;
         s_cpuUsage[slot] = 0;
      }
   }
   else
   {
      nxlog_debug_tag(AIX_DEBUG_TAG, 6, _T("Call to perfstat_cpu_total failed (%s)"), _tcserror(errno));
   }

   perfstat_partition_total_t lparstats;
   if (perfstat_partition_total(nullptr, &lparstats, sizeof(perfstat_partition_total_t), 1) == 1)
   {
      u_longlong_t deltaUser = CounterDelta(lparstats.puser, s_lastPhysicalUser);
      u_longlong_t deltaSystem = CounterDelta(lparstats.psys, s_lastPhysicalSystem);
      u_longlong_t deltaIdle = CounterDelta(lparstats.pidle, s_lastPhysicalIdle);
      u_longlong_t deltaIoWait = CounterDelta(lparstats.pwait, s_lastPhysicalIoWait);
      u_longlong_t deltaTotal = deltaUser + deltaSystem + deltaIdle + deltaIoWait;

      s_lastPhysicalUser = lparstats.puser;
      s_lastPhysicalSystem = lparstats.psys;
      s_lastPhysicalIdle = lparstats.pidle;
      s_lastPhysicalIoWait = lparstats.pwait;

      if (deltaTotal > 0)
      {
         s_cpuPhysicalUsageUser[s_currentSlot] = static_cast<double>(deltaUser) * 100.0 / static_cast<double>(deltaTotal);
         s_cpuPhysicalUsageSystem[s_currentSlot] = static_cast<double>(deltaSystem) * 100.0 / static_cast<double>(deltaTotal);
         s_cpuPhysicalUsageIdle[s_currentSlot] = static_cast<double>(deltaIdle) * 100.0 / static_cast<double>(deltaTotal);
         s_cpuPhysicalUsageIoWait[s_currentSlot] = static_cast<double>(deltaIoWait) * 100.0 / static_cast<double>(deltaTotal);
      }
      else
      {
         s_cpuPhysicalUsageUser[s_currentSlot] = 0;
         s_cpuPhysicalUsageSystem[s_currentSlot] = 0;
         s_cpuPhysicalUsageIdle[s_currentSlot] = 100;
         s_cpuPhysicalUsageIoWait[s_currentSlot] = 0;
      }
      s_cpuPhysicalUsage[s_currentSlot] = 100.0 - s_cpuPhysicalUsageIdle[s_currentSlot];
   }
   else
   {
      nxlog_debug_tag(AIX_DEBUG_TAG, 6, _T("Call to perfstat_partition_total failed (%s)"), _tcserror(errno));
   }

   // go to the next slot
   s_currentSlot++;
}

/**
 * Collector thread
 */
static void CpuUsageCollectorThread()
{
   nxlog_debug_tag(AIX_DEBUG_TAG, 1, _T("CPU usage collector thread started"));
   while(!s_stopCondition.wait(1000))
   {
      CpuUsageCollector();
   }
   nxlog_debug_tag(AIX_DEBUG_TAG, 1, _T("CPU usage collector thread stopped"));
}

/**
 * Start CPU usage collector
 */
void StartCpuUsageCollector()
{
   perfstat_cpu_total_t cpuTotals;
   if (perfstat_cpu_total(nullptr, &cpuTotals, sizeof(perfstat_cpu_total_t), 1) == 1)
   {
      s_maxCPU = std::max(cpuTotals.ncpus_cfg, cpuTotals.ncpus);
   }
   else
   {
      s_maxCPU = 1;
   }
   nxlog_debug_tag(AIX_DEBUG_TAG, 2, _T("Maximum CPU count set to %d"), s_maxCPU);

   s_cpuStats = MemAllocArray<perfstat_cpu_t>(s_maxCPU);
   s_cpuOnline = MemAllocArray<bool>(s_maxCPU);

   s_lastUser = MemAllocArray<uint64_t>(s_maxCPU + 1);
   s_lastSystem = MemAllocArray<uint64_t>(s_maxCPU + 1);
   s_lastIdle = MemAllocArray<uint64_t>(s_maxCPU + 1);
   s_lastIoWait = MemAllocArray<uint64_t>(s_maxCPU + 1);

   s_cpuUsage = MemAllocArray<double>(CPU_USAGE_SLOTS * (s_maxCPU + 1));
   s_cpuUsageUser = MemAllocArray<double>(CPU_USAGE_SLOTS * (s_maxCPU + 1));
   s_cpuUsageSystem = MemAllocArray<double>(CPU_USAGE_SLOTS * (s_maxCPU + 1));
   s_cpuUsageIdle = MemAllocArray<double>(CPU_USAGE_SLOTS * (s_maxCPU + 1));
   s_cpuUsageIoWait = MemAllocArray<double>(CPU_USAGE_SLOTS * (s_maxCPU + 1));

   s_cpuPhysicalUsage = MemAllocArray<double>(CPU_USAGE_SLOTS);
   s_cpuPhysicalUsageUser = MemAllocArray<double>(CPU_USAGE_SLOTS);
   s_cpuPhysicalUsageSystem = MemAllocArray<double>(CPU_USAGE_SLOTS);
   s_cpuPhysicalUsageIdle = MemAllocArray<double>(CPU_USAGE_SLOTS);
   s_cpuPhysicalUsageIoWait = MemAllocArray<double>(CPU_USAGE_SLOTS);

   // get initial count of user/system/idle time
   s_currentSlot = 0;
   CpuUsageCollector();

   ThreadSleepMs(1000);

   // fill first slot with u/s/i delta
   s_currentSlot = 0;
   CpuUsageCollector();

   // fill all slots of each CPU with its current usage
   for(int cpu = 0; cpu <= s_maxCPU; cpu++)
   {
      int base = cpu * CPU_USAGE_SLOTS;
      for(int i = 1; i < CPU_USAGE_SLOTS; i++)
      {
         s_cpuUsage[base + i] = s_cpuUsage[base];
         s_cpuUsageUser[base + i] = s_cpuUsageUser[base];
         s_cpuUsageSystem[base + i] = s_cpuUsageSystem[base];
         s_cpuUsageIdle[base + i] = s_cpuUsageIdle[base];
         s_cpuUsageIoWait[base + i] = s_cpuUsageIoWait[base];
      }
   }
   for(int i = 1; i < CPU_USAGE_SLOTS; i++)
   {
      s_cpuPhysicalUsage[i] = s_cpuPhysicalUsage[0];
      s_cpuPhysicalUsageUser[i] = s_cpuPhysicalUsageUser[0];
      s_cpuPhysicalUsageSystem[i] = s_cpuPhysicalUsageSystem[0];
      s_cpuPhysicalUsageIdle[i] = s_cpuPhysicalUsageIdle[0];
      s_cpuPhysicalUsageIoWait[i] = s_cpuPhysicalUsageIoWait[0];
   }

   // start collector
   s_cpuUsageCollector = ThreadCreateEx(CpuUsageCollectorThread);
}

/**
 * Shutdown CPU usage collector
 */
void ShutdownCpuUsageCollector()
{
   s_stopCondition.set();
   ThreadJoin(s_cpuUsageCollector);

   MemFree(s_cpuStats);
   MemFree(s_cpuOnline);

   MemFree(s_cpuUsage);
   MemFree(s_cpuUsageUser);
   MemFree(s_cpuUsageSystem);
   MemFree(s_cpuUsageIdle);
   MemFree(s_cpuUsageIoWait);

   MemFree(s_cpuPhysicalUsage);
   MemFree(s_cpuPhysicalUsageUser);
   MemFree(s_cpuPhysicalUsageSystem);
   MemFree(s_cpuPhysicalUsageIoWait);
   MemFree(s_cpuPhysicalUsageIdle);

   MemFree(s_lastUser);
   MemFree(s_lastSystem);
   MemFree(s_lastIdle);
   MemFree(s_lastIoWait);
}

/**
 * Get usage value for given CPU, metric, and interval
 */
static void GetUsage(int source, int cpu, int count, TCHAR *value)
{
   double *table;
   switch (source)
   {
      case CPU_USAGE_OVERALL:
         table = s_cpuUsage;
         break;
      case CPU_USAGE_USER:
         table = s_cpuUsageUser;
         break;
		case CPU_USAGE_SYSTEM:
			table = s_cpuUsageSystem;
			break;
		case CPU_USAGE_IDLE:
			table = s_cpuUsageIdle;
			break;
		case CPU_USAGE_IOWAIT:
			table = s_cpuUsageIoWait;
			break;
      case CPU_PA_OVERALL:
         table = s_cpuPhysicalUsage;
         break;
      case CPU_PA_USER:
         table = s_cpuPhysicalUsageUser;
         break;
      case CPU_PA_SYSTEM:
         table = s_cpuPhysicalUsageSystem;
         break;
      case CPU_PA_IDLE:
         table = s_cpuPhysicalUsageIdle;
         break;
      case CPU_PA_IOWAIT:
         table = s_cpuPhysicalUsageIoWait;
         break;
      default:
         table = s_cpuUsage;
         break;
   }

   table += cpu * CPU_USAGE_SLOTS;

   double usage = 0;

   s_cpuUsageMutex.lock();

   // s_currentSlot points to next slot to be filled
   // it is never zero because collector thread always increment it
   // before releasing mutex
   double *p = table + s_currentSlot - 1;
	for (int i = 0; i < count; i++)
	{
		usage += *p;
		if (p == table)
		{
			p += CPU_USAGE_SLOTS;
		}
		p--;
	}

   s_cpuUsageMutex.unlock();

   usage /= count;
   ret_double(value, usage);
}

/**
 * Handler for System.CPU.Usage.* parameters
 */
LONG H_CpuUsage(const TCHAR *pszParam, const TCHAR *pArg, TCHAR *pValue, AbstractCommSession *session)
{
	int count;

	switch(CPU_USAGE_PARAM_INTERVAL(pArg))
	{
		case INTERVAL_5MIN:
			count = 5 * 60;
			break;
		case INTERVAL_15MIN:
			count = 15 * 60;
			break;
		default:
			count = 60;
			break;
	}

	GetUsage(CPU_USAGE_PARAM_SOURCE(pArg), 0, count, pValue);
	return SYSINFO_RC_SUCCESS;
}

/**
 * Handler for System.CPU.Usage.*(*) parameters (CPU-specific versions)
 */
LONG H_CpuUsageEx(const TCHAR *pszParam, const TCHAR *pArg, TCHAR *pValue, AbstractCommSession *session)
{
	int count, cpu;
	TCHAR buffer[256], *eptr;

	if (!AgentGetParameterArg(pszParam, 1, buffer, 256))
		return SYSINFO_RC_UNSUPPORTED;

	cpu = _tcstol(buffer, &eptr, 0);
	if ((*eptr != 0) || (cpu < 0))
		return SYSINFO_RC_UNSUPPORTED;
	if (cpu >= s_maxCPU)
		return SYSINFO_RC_NO_SUCH_INSTANCE;

	switch(CPU_USAGE_PARAM_INTERVAL(pArg))
	{
		case INTERVAL_5MIN:
			count = 5 * 60;
			break;
		case INTERVAL_15MIN:
			count = 15 * 60;
			break;
		default:
			count = 60;
			break;
	}

	GetUsage(CPU_USAGE_PARAM_SOURCE(pArg), cpu + 1, count, pValue);
	return SYSINFO_RC_SUCCESS;
}

/**
 * Handler for System.CPU.Instances list
 */
LONG H_CpuInstanceList(const TCHAR *param, const TCHAR *arg, StringList *value, AbstractCommSession *session)
{
   LockGuard lockGuard(s_cpuUsageMutex);
   for (int i = 0; i < s_maxCPU; i++)
   {
      if (s_cpuOnline[i])
         value->add(i);
   }
   return SYSINFO_RC_SUCCESS;
}

/**
 * Handler for System.CPU.Count parameter
 */
LONG H_CpuCount(const TCHAR *pszParam, const TCHAR *pArg, TCHAR *pValue, AbstractCommSession *session)
{
   perfstat_cpu_total_t cpuTotals;
   if (perfstat_cpu_total(nullptr, &cpuTotals, sizeof(perfstat_cpu_total_t), 1) != 1)
      return SYSINFO_RC_ERROR;
   ret_uint(pValue, cpuTotals.ncpus);
   return SYSINFO_RC_SUCCESS;
}

/**
 * Handler for System.CPU.CountOnline and System.CPU.CountOffline parameters
 */
LONG H_CpuCountOnlineOffline(const TCHAR *param, const TCHAR *arg, TCHAR *value, AbstractCommSession *session)
{
   perfstat_cpu_total_t cpuTotals;
   if (perfstat_cpu_total(nullptr, &cpuTotals, sizeof(perfstat_cpu_total_t), 1) != 1)
      return SYSINFO_RC_ERROR;
   if (*arg == _T('N'))   // online
      ret_uint(value, cpuTotals.ncpus);
   else
      ret_uint(value, (cpuTotals.ncpus_cfg > cpuTotals.ncpus) ? cpuTotals.ncpus_cfg - cpuTotals.ncpus : 0);
   return SYSINFO_RC_SUCCESS;
}

/**
 * Handler for System.CPU.ContextSwitches and System.CPU.Interrupts parameters (per second)
 */
LONG H_CpuEventRate(const TCHAR *param, const TCHAR *arg, TCHAR *value, AbstractCommSession *session)
{
   LockGuard lockGuard(s_cpuUsageMutex);
   ret_uint(value, (*arg == _T('C')) ? s_contextSwitches : s_interrupts);
   return SYSINFO_RC_SUCCESS;
}

/**
 * Handler for System.CPU.Model(*) and System.CPU.Frequency(*) parameters. All logical CPUs share same processor type and speed.
 */
LONG H_CpuInfo(const TCHAR *param, const TCHAR *arg, TCHAR *value, AbstractCommSession *session)
{
   TCHAR buffer[64], *eptr;
   if (!AgentGetParameterArg(param, 1, buffer, 64))
      return SYSINFO_RC_UNSUPPORTED;
   int cpu = _tcstol(buffer, &eptr, 0);
   if ((*eptr != 0) || (cpu < 0))
      return SYSINFO_RC_UNSUPPORTED;

   {
      LockGuard lockGuard(s_cpuUsageMutex);
      if ((cpu >= s_maxCPU) || !s_cpuOnline[cpu])
         return SYSINFO_RC_NO_SUCH_INSTANCE;
   }

   perfstat_cpu_total_t cpuTotals;
   if (perfstat_cpu_total(nullptr, &cpuTotals, sizeof(perfstat_cpu_total_t), 1) != 1)
      return SYSINFO_RC_ERROR;

   if (*arg == _T('F'))
   {
      // Frequency in MHz
      uint64_t khz = cpuTotals.processorHZ / 1000;
      _sntprintf(value, MAX_RESULT_LENGTH, _T("%u.%03u"), static_cast<uint32_t>(khz / 1000), static_cast<uint32_t>(khz % 1000));
   }
   else
   {
      ret_mbstring(value, cpuTotals.description);
   }
   return SYSINFO_RC_SUCCESS;
}
