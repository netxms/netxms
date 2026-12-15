/*
** NetXMS subagent for FreeBSD
** Copyright (C) 2004-2026 Raden Solutions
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
#include <sys/resource.h>

#define CPU_USAGE_SLOTS       900 // 60 sec * 15 min => 900 sec

/**
 * Number of collected usage series (overall, user, nice, system, idle, irq)
 */
#define CPU_USAGE_SERIES      (CPU_USAGE_IRQ + 1)

/**
 * Collector data. Usage series hold (s_cpuCount + 1) * CPU_USAGE_SLOTS values: slot block 0 is the
 * total for all CPUs, slot block N + 1 is CPU N.
 */
static THREAD s_collectorThread = INVALID_THREAD_HANDLE;
static Condition s_stopCondition(true);
static Mutex s_usageLock(MutexType::FAST);
static int s_cpuCount = 0;          // Number of CPU entries reported by kern.cp_times (kern.smp.maxid + 1)
static bool *s_cpuPresent = nullptr;
static long *s_ticks = nullptr;     // Current tick counters (s_cpuCount * CPUSTATES)
static long *s_prevTicks = nullptr; // Previous tick counters
static float *s_usage[CPU_USAGE_SERIES];
static int s_currentSlot = 0;
static int s_sampleCount = 0;

/**
 * Read per-CPU tick counters into s_ticks
 */
static bool ReadCpuTicks()
{
   size_t size = sizeof(long) * CPUSTATES * s_cpuCount;
   if (sysctlbyname("kern.cp_times", s_ticks, &size, nullptr, 0) != 0)
   {
      nxlog_debug_tag(SUBAGENT_DEBUG_TAG, 5, _T("sysctl(kern.cp_times) failed (%s)"), _tcserror(errno));
      return false;
   }
   return true;
}

/**
 * Store usage values for one slot block (total or single CPU)
 */
static void StoreUsage(int block, const uint64_t *delta)
{
   uint64_t total = 0;
   for(int i = 0; i < CPUSTATES; i++)
      total += delta[i];

   float *slot[CPU_USAGE_SERIES];
   for(int i = 0; i < CPU_USAGE_SERIES; i++)
      slot[i] = s_usage[i] + block * CPU_USAGE_SLOTS + s_currentSlot;

   if (total == 0)
   {
      for(int i = 0; i < CPU_USAGE_SERIES; i++)
         *slot[i] = 0;
      return;
   }

   double onePercent = static_cast<double>(total) / 100.0;
   *slot[CPU_USAGE_OVERAL] = static_cast<float>(static_cast<double>(total - delta[CP_IDLE]) / onePercent);
   *slot[CPU_USAGE_USER] = static_cast<float>(static_cast<double>(delta[CP_USER]) / onePercent);
   *slot[CPU_USAGE_NICE] = static_cast<float>(static_cast<double>(delta[CP_NICE]) / onePercent);
   *slot[CPU_USAGE_SYSTEM] = static_cast<float>(static_cast<double>(delta[CP_SYS]) / onePercent);
   *slot[CPU_USAGE_IDLE] = static_cast<float>(static_cast<double>(delta[CP_IDLE]) / onePercent);
   *slot[CPU_USAGE_IRQ] = static_cast<float>(static_cast<double>(delta[CP_INTR]) / onePercent);
}

/**
 * Collect CPU usage sample
 */
static void CollectCpuUsage()
{
   if (!ReadCpuTicks())
      return;

   LockGuard lockGuard(s_usageLock);

   uint64_t totalDelta[CPUSTATES];
   memset(totalDelta, 0, sizeof(totalDelta));
   for(int cpu = 0; cpu < s_cpuCount; cpu++)
   {
      uint64_t delta[CPUSTATES];
      for(int i = 0; i < CPUSTATES; i++)
      {
         long curr = s_ticks[cpu * CPUSTATES + i];
         long prev = s_prevTicks[cpu * CPUSTATES + i];
         delta[i] = (curr > prev) ? static_cast<uint64_t>(curr - prev) : 0;
         totalDelta[i] += delta[i];
      }
      StoreUsage(cpu + 1, delta);
   }
   StoreUsage(0, totalDelta);

   memcpy(s_prevTicks, s_ticks, sizeof(long) * CPUSTATES * s_cpuCount);

   s_currentSlot++;
   if (s_currentSlot == CPU_USAGE_SLOTS)
      s_currentSlot = 0;
   if (s_sampleCount < CPU_USAGE_SLOTS)
      s_sampleCount++;
}

/**
 * CPU usage collector thread
 */
static void CpuUsageCollector()
{
   while(!s_stopCondition.wait(1000))
      CollectCpuUsage();
}

/**
 * Start CPU usage collector
 */
void StartCpuUsageCollector()
{
   // kern.cp_times reports kern.smp.maxid + 1 entries, including absent CPUs (with all counters set to 0)
   size_t size = 0;
   if ((sysctlbyname("kern.cp_times", nullptr, &size, nullptr, 0) != 0) || (size < sizeof(long) * CPUSTATES))
   {
      nxlog_debug_tag(SUBAGENT_DEBUG_TAG, 3, _T("Cannot determine number of CPUs (%s), CPU usage collector will not start"), _tcserror(errno));
      return;
   }
   s_cpuCount = static_cast<int>(size / (sizeof(long) * CPUSTATES));

   s_ticks = MemAllocArray<long>(s_cpuCount * CPUSTATES);
   s_prevTicks = MemAllocArray<long>(s_cpuCount * CPUSTATES);
   s_cpuPresent = MemAllocArray<bool>(s_cpuCount);
   for(int i = 0; i < CPU_USAGE_SERIES; i++)
      s_usage[i] = MemAllocArray<float>((s_cpuCount + 1) * CPU_USAGE_SLOTS);

   if (ReadCpuTicks())
   {
      memcpy(s_prevTicks, s_ticks, sizeof(long) * CPUSTATES * s_cpuCount);
      for(int cpu = 0; cpu < s_cpuCount; cpu++)
      {
         for(int i = 0; i < CPUSTATES; i++)
         {
            if (s_ticks[cpu * CPUSTATES + i] != 0)
            {
               s_cpuPresent[cpu] = true;
               break;
            }
         }
      }
   }

   nxlog_debug_tag(SUBAGENT_DEBUG_TAG, 3, _T("CPU usage collector started (%d CPU entries)"), s_cpuCount);
   s_collectorThread = ThreadCreateEx(CpuUsageCollector);
}

/**
 * Shutdown CPU usage collector
 */
void ShutdownCpuUsageCollector()
{
   s_stopCondition.set();
   ThreadJoin(s_collectorThread);

   MemFree(s_ticks);
   MemFree(s_prevTicks);
   MemFree(s_cpuPresent);
   for(int i = 0; i < CPU_USAGE_SERIES; i++)
      MemFreeAndNull(s_usage[i]);
}

/**
 * Get average usage for given series and slot block over given number of last samples
 */
static LONG GetUsage(int source, int block, int count, TCHAR *value)
{
   if ((source < 0) || (source >= CPU_USAGE_SERIES))
      return SYSINFO_RC_UNSUPPORTED;

   LockGuard lockGuard(s_usageLock);

   if (s_sampleCount == 0)
      return SYSINFO_RC_ERROR;
   if (count > s_sampleCount)
      count = s_sampleCount;

   const float *table = s_usage[source] + block * CPU_USAGE_SLOTS;
   int slot = s_currentSlot;
   double usage = 0;
   for(int i = 0; i < count; i++)
   {
      if (slot == 0)
         slot = CPU_USAGE_SLOTS;
      slot--;
      usage += table[slot];
   }

   ret_double(value, usage / count);
   return SYSINFO_RC_SUCCESS;
}

/**
 * Get number of samples for averaging interval
 */
static int SampleCountFromInterval(int interval)
{
   switch(interval)
   {
      case INTERVAL_5MIN:
         return 5 * 60;
      case INTERVAL_15MIN:
         return 15 * 60;
      default:
         return 60;
   }
}

/**
 * Handler for global CPU usage parameters
 */
LONG H_CpuUsage(const TCHAR *param, const TCHAR *arg, TCHAR *value, AbstractCommSession *session)
{
   if (s_cpuCount == 0)
      return SYSINFO_RC_UNSUPPORTED;
   return GetUsage(CPU_USAGE_PARAM_SOURCE(arg), 0, SampleCountFromInterval(CPU_USAGE_PARAM_INTERVAL(arg)), value);
}

/**
 * Handler for per-CPU usage parameters
 */
LONG H_CpuUsageEx(const TCHAR *param, const TCHAR *arg, TCHAR *value, AbstractCommSession *session)
{
   if (s_cpuCount == 0)
      return SYSINFO_RC_UNSUPPORTED;

   TCHAR buffer[64];
   if (!AgentGetParameterArg(param, 1, buffer, 64))
      return SYSINFO_RC_UNSUPPORTED;

   TCHAR *eptr;
   long cpu = _tcstol(buffer, &eptr, 0);
   if ((*eptr != 0) || (buffer[0] == 0))
      return SYSINFO_RC_UNSUPPORTED;
   if ((cpu < 0) || (cpu >= s_cpuCount) || !s_cpuPresent[cpu])
      return SYSINFO_RC_NO_SUCH_INSTANCE;

   return GetUsage(CPU_USAGE_PARAM_SOURCE(arg), static_cast<int>(cpu) + 1, SampleCountFromInterval(CPU_USAGE_PARAM_INTERVAL(arg)), value);
}

/**
 * Handler for CPU info parameters
 */
LONG H_CpuInfo(const TCHAR *param, const TCHAR *arg, TCHAR *value, AbstractCommSession *session)
{
   int ret;
   switch(*arg)
   {
      case 'C':   // CPU count
      {
         int count;
         ret = ExecSysctl("hw.ncpu", &count, sizeof(count));
         if (ret == SYSINFO_RC_SUCCESS)
            ret_int(value, count);
         break;
      }
      case 'F':   // Frequency
      {
         int freq;
         ret = ExecSysctl("hw.clockrate", &freq, sizeof(freq));
         if (ret == SYSINFO_RC_SUCCESS)
            ret_int(value, freq);
         break;
      }
      case 'M':   // Model
      {
         char buffer[256];
         ret = ExecSysctl("hw.model", buffer, sizeof(buffer));
         if (ret == SYSINFO_RC_SUCCESS)
         {
            buffer[sizeof(buffer) - 1] = 0;
            ret_mbstring(value, buffer);
         }
         break;
      }
      default:
         return SYSINFO_RC_UNSUPPORTED;
   }
   return ret;
}

/**
 * Handler for System.CPU.LoadAvg parameters
 */
LONG H_CpuLoad(const TCHAR *pszParam, const TCHAR *pArg, TCHAR *pValue, AbstractCommSession *session)
{
   struct loadavg sysload;
   if (ExecSysctl("vm.loadavg", &sysload, sizeof(sysload)) != SYSINFO_RC_SUCCESS)
      return SYSINFO_RC_ERROR;

   switch (pszParam[18])
   {
      case '1': // 15 min
         ret_double(pValue, static_cast<double>(sysload.ldavg[2]) / sysload.fscale);
         break;
      case '5': // 5 min
         ret_double(pValue, static_cast<double>(sysload.ldavg[1]) / sysload.fscale);
         break;
      default: // 1 min
         ret_double(pValue, static_cast<double>(sysload.ldavg[0]) / sysload.fscale);
         break;
   }
   return SYSINFO_RC_SUCCESS;
}

/**
 * Handler for System.CPU.Instances list
 */
LONG H_CpuInstanceList(const TCHAR *param, const TCHAR *arg, StringList *value, AbstractCommSession *session)
{
   for(int i = 0; i < s_cpuCount; i++)
   {
      if (s_cpuPresent[i])
         value->add(i);
   }
   return SYSINFO_RC_SUCCESS;
}

/**
 * Handler for System.CPU.ContextSwitches parameter
 */
LONG H_CpuCswitch(const TCHAR *param, const TCHAR *arg, TCHAR *value, AbstractCommSession *session)
{
   uint64_t count;
   if (!ReadSysctlCounter("vm.stats.sys.v_swtch", &count))
      return SYSINFO_RC_ERROR;
   ret_uint(value, static_cast<uint32_t>(count));
   return SYSINFO_RC_SUCCESS;
}

/**
 * Handler for System.CPU.Interrupts parameter
 */
LONG H_CpuInterrupts(const TCHAR *param, const TCHAR *arg, TCHAR *value, AbstractCommSession *session)
{
   uint64_t count;
   if (!ReadSysctlCounter("vm.stats.sys.v_intr", &count))
      return SYSINFO_RC_ERROR;
   ret_uint(value, static_cast<uint32_t>(count));
   return SYSINFO_RC_SUCCESS;
}
