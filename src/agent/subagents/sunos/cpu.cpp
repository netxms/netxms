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
** File: cpu.cpp
**
**/

#include "sunos_subagent.h"

/**
 * History size (in seconds)
 */
#define HISTORY_SIZE    900

/**
 * Fixed point arithmetics multiplier (usage is stored in hundredths of percent)
 */
#define FP_MULTIPLIER   100

/**
 * Full scale value (100%) in fixed point
 */
#define FP_FULL_SCALE   (100 * FP_MULTIPLIER)

/**
 * Averaging intervals
 */
static const int s_intervals[3] = { 60, 300, 900 };

/**
 * Collected CPU time counters. Idle, user, and kernel time add up to elapsed time. Interrupt time
 * is not a separate state: it is also counted in the state that was interrupted (mostly idle).
 */
enum CpuTimeCounter
{
   CPU_TIME_IDLE = 0,
   CPU_TIME_USER = 1,
   CPU_TIME_KERNEL = 2,
   CPU_TIME_INTERRUPT = 3,
   CPU_TIME_COUNTERS = 4
};

/**
 * Names of CPU time counters in cpu:<id>:sys kstat (in nanoseconds)
 */
static const char *s_cpuTimeCounterNames[CPU_TIME_COUNTERS] = { "cpu_nsec_idle", "cpu_nsec_user", "cpu_nsec_kernel", "cpu_nsec_intr" };

/**
 * CPU usage data for single CPU or for whole system
 */
struct CpuUsageData
{
   int instance;                 // CPU ID (-1 for system total)
   kstat_t *kstat;               // cpu:<id>:sys kstat in collector's chain (valid until chain changes)
   bool hasPrevious;
   uint64_t previous[CPU_TIME_COUNTERS];
   uint64_t previousContextSwitches;
   uint64_t previousInterrupts;
   uint16_t history[HISTORY_SIZE][CPU_TIME_COUNTERS];
   uint64_t sums[3][CPU_TIME_COUNTERS]; // sums of last 60, 300, and 900 history entries

   CpuUsageData(int _instance)
   {
      instance = _instance;
      kstat = nullptr;
      hasPrevious = false;
      memset(previous, 0, sizeof(previous));
      previousContextSwitches = 0;
      previousInterrupts = 0;
      memset(history, 0, sizeof(history));
      memset(sums, 0, sizeof(sums));

      // Pre-fill history with 100% idle
      for(int i = 0; i < HISTORY_SIZE; i++)
         history[i][CPU_TIME_IDLE] = FP_FULL_SCALE;
      for(int k = 0; k < 3; k++)
         sums[k][CPU_TIME_IDLE] = static_cast<uint64_t>(s_intervals[k]) * FP_FULL_SCALE;
   }

   /**
    * Add new sample at given history position
    */
   void addSample(int pos, const uint16_t *sample)
   {
      for(int state = 0; state < CPU_TIME_COUNTERS; state++)
      {
         for(int k = 0; k < 3; k++)
         {
            int leaving = (pos - s_intervals[k] + HISTORY_SIZE) % HISTORY_SIZE;
            sums[k][state] = sums[k][state] + sample[state] - history[leaving][state];
         }
         history[pos][state] = sample[state];
      }
   }

   /**
    * Get average usage for given state and interval index
    */
   double getAverage(int interval, int state) const
   {
      return static_cast<double>(sums[interval][state]) / (static_cast<double>(s_intervals[interval]) * FP_MULTIPLIER);
   }
};

/**
 * Zone CPU time sampling interval (in seconds)
 */
#define ZONE_SAMPLE_INTERVAL  5

/**
 * Zone CPU time history size (covers longest averaging interval)
 */
#define ZONE_HISTORY_SIZE     (HISTORY_SIZE / ZONE_SAMPLE_INTERVAL + 1)

/**
 * CPU time used by zone. Kernel keeps it per CPU in cpu:<cpu id>:sys_zone_<zone id> kstats, and keeps
 * time not attributed to present CPUs (such as CPUs removed from the system) in cpu:<zone id>:sys_zone_accum.
 */
struct ZoneCpuData
{
   int id;
   char name[ZONENAME_MAX];
   ObjectArray<kstat_t> kstats;              // kstats in collector's chain (valid until chain changes)
   uint64_t cpuTime[ZONE_HISTORY_SIZE];      // cumulative CPU time used by zone (in nanoseconds)
   int samples;                              // number of valid history entries

   ZoneCpuData(int _id) : kstats(64, 64, Ownership::False)
   {
      id = _id;
      if (getzonenamebyid(id, name, sizeof(name)) < 0)
         snprintf(name, sizeof(name), "%d", id);
      memset(cpuTime, 0, sizeof(cpuTime));
      samples = 0;
   }
};

/**
 * Collected statistic
 */
static ObjectArray<ZoneCpuData> s_zones(16, 16, Ownership::True);
static uint64_t s_zoneCapacity[ZONE_HISTORY_SIZE];  // cumulative CPU time available on all CPUs (in nanoseconds)
static int s_zoneHistoryPos = 0;                    // position of last zone CPU time sample
static hrtime_t s_lastZoneSampleTime = 0;
static ObjectArray<CpuUsageData> s_cpus(64, 64, Ownership::True);
static CpuUsageData *s_total = nullptr;
static int s_historyPos = 0;
static uint32_t s_contextSwitches = 0;   // context switches during last second
static uint32_t s_interrupts = 0;        // interrupts during last second
static Mutex s_dataLock(MutexType::FAST);

/**
 * Compare CPU data by instance
 */
static int CompareCpuInstance(const CpuUsageData **e1, const CpuUsageData **e2)
{
   return (*e1)->instance - (*e2)->instance;
}

/**
 * Rebuild list of zone CPU time kstats from kstat chain. Zone gets new ID and new kstats on each boot,
 * so CPU usage history of zone starts anew after zone reboot. Must be called with kstat lock and data
 * lock held.
 */
static void UpdateZoneList(kstat_ctl_t *kc)
{
   for(int i = 0; i < s_zones.size(); i++)
      s_zones.get(i)->kstats.clear();

   for(kstat_t *kp = kc->kc_chain; kp != nullptr; kp = kp->ks_next)
   {
      if ((kp->ks_type != KSTAT_TYPE_NAMED) || strcmp(kp->ks_module, "cpu") || strncmp(kp->ks_name, "sys_zone_", 9))
         continue;

      int id;
      const char *suffix = &kp->ks_name[9];
      if (!strcmp(suffix, "accum"))
      {
         id = kp->ks_instance;
      }
      else
      {
         char *eptr;
         id = static_cast<int>(strtol(suffix, &eptr, 10));
         if ((*suffix == 0) || (*eptr != 0))
            continue;   // per processor set totals (sys_zone_pset_<pset>_accum)
      }

      ZoneCpuData *zone = nullptr;
      for(int i = 0; i < s_zones.size(); i++)
         if (s_zones.get(i)->id == id)
         {
            zone = s_zones.get(i);
            break;
         }
      if (zone == nullptr)
      {
         zone = new ZoneCpuData(id);
         s_zones.add(zone);
         nxlog_debug_tag(DEBUG_TAG, 4, _T("Zone %hs (ID %d) added to CPU usage collection"), zone->name, id);
      }
      zone->kstats.add(kp);
   }

   for(int i = 0; i < s_zones.size(); i++)
   {
      ZoneCpuData *zone = s_zones.get(i);
      if (zone->kstats.isEmpty())
      {
         nxlog_debug_tag(DEBUG_TAG, 4, _T("Zone %hs (ID %d) removed from CPU usage collection"), zone->name, zone->id);
         s_zones.remove(i);
         i--;
      }
   }
}

/**
 * Rebuild CPU list from kstat chain (called at start and when kstat chain changes, for example after
 * dynamic reconfiguration of logical domain). Collected history of existing CPUs is preserved. Must be
 * called with kstat lock held.
 */
static void UpdateCpuList(kstat_ctl_t *kc)
{
   LockGuard lockGuard(s_dataLock);

   for(int i = 0; i < s_cpus.size(); i++)
      s_cpus.get(i)->kstat = nullptr;

   bool changed = false;
   for(kstat_t *kp = kc->kc_chain; kp != nullptr; kp = kp->ks_next)
   {
      if ((kp->ks_type != KSTAT_TYPE_NAMED) || strcmp(kp->ks_module, "cpu") || strcmp(kp->ks_name, "sys"))
         continue;

      CpuUsageData *cpu = nullptr;
      for(int i = 0; i < s_cpus.size(); i++)
         if (s_cpus.get(i)->instance == kp->ks_instance)
         {
            cpu = s_cpus.get(i);
            break;
         }
      if (cpu == nullptr)
      {
         cpu = new CpuUsageData(kp->ks_instance);
         s_cpus.add(cpu);
         changed = true;
         nxlog_debug_tag(DEBUG_TAG, 4, _T("CPU %d added to CPU usage collection"), kp->ks_instance);
      }
      cpu->kstat = kp;
   }

   for(int i = 0; i < s_cpus.size(); i++)
   {
      CpuUsageData *cpu = s_cpus.get(i);
      if (cpu->kstat == nullptr)
      {
         nxlog_debug_tag(DEBUG_TAG, 4, _T("CPU %d removed from CPU usage collection"), cpu->instance);
         s_cpus.remove(i);
         i--;
         changed = true;
      }
   }

   if (changed)
      s_cpus.sort(CompareCpuInstance);

   UpdateZoneList(kc);
}

/**
 * Read counter from named kstat
 */
static bool ReadCounter(kstat_t *kp, const char *name, uint64_t *value)
{
   const kstat_named_t *kn = static_cast<kstat_named_t*>(kstat_data_lookup(kp, const_cast<char*>(name)));
   if (kn == nullptr)
      return false;
   switch(kn->data_type)
   {
      case KSTAT_DATA_UINT64:
         *value = kn->value.ui64;
         return true;
      case KSTAT_DATA_INT64:
         *value = static_cast<uint64_t>(kn->value.i64);
         return true;
      case KSTAT_DATA_UINT32:
         *value = kn->value.ui32;
         return true;
      case KSTAT_DATA_INT32:
         *value = static_cast<uint64_t>(kn->value.i32);
         return true;
      default:
         return false;
   }
}

/**
 * Sample CPU time used by zones (every ZONE_SAMPLE_INTERVAL seconds). Must be called with kstat lock
 * and data lock held.
 */
static void CollectZoneUsage(kstat_ctl_t *kc, int cpuCount)
{
   hrtime_t now = gethrtime();
   if ((s_lastZoneSampleTime != 0) && (now - s_lastZoneSampleTime < static_cast<hrtime_t>(ZONE_SAMPLE_INTERVAL) * NANOSEC - NANOSEC / 2))
      return;

   uint64_t capacity = s_zoneCapacity[s_zoneHistoryPos];
   if (s_lastZoneSampleTime != 0)
      capacity += static_cast<uint64_t>(now - s_lastZoneSampleTime) * cpuCount;
   s_lastZoneSampleTime = now;
   s_zoneHistoryPos = (s_zoneHistoryPos + 1) % ZONE_HISTORY_SIZE;
   s_zoneCapacity[s_zoneHistoryPos] = capacity;

   for(int i = 0; i < s_zones.size(); i++)
   {
      ZoneCpuData *zone = s_zones.get(i);
      uint64_t cpuTime = 0;
      bool success = true;
      for(int j = 0; (j < zone->kstats.size()) && success; j++)
      {
         kstat_t *kp = zone->kstats.get(j);
         uint64_t user, kernel;
         success = (kstat_read(kc, kp, nullptr) != -1) && ReadCounter(kp, "cpu_nsec_user", &user) && ReadCounter(kp, "cpu_nsec_kernel", &kernel);
         if (success)
            cpuTime += user + kernel;
      }

      if (success)
      {
         zone->cpuTime[s_zoneHistoryPos] = cpuTime;
         if (zone->samples < ZONE_HISTORY_SIZE)
            zone->samples++;
      }
      else
      {
         nxlog_debug_tag(DEBUG_TAG, 8, _T("CPUStatCollector: cannot read CPU time for zone %hs"), zone->name);
         zone->samples = 0;
      }
   }
}

/**
 * Read CPU times for all CPUs and update usage data
 */
static void CollectUsage(kstat_ctl_t *kc)
{
   kstat_lock();
   int chainState = kstat_chain_update(kc);
   if (chainState == -1)
   {
      nxlog_debug_tag(DEBUG_TAG, 6, _T("CPUStatCollector: kstat_chain_update failed (%s)"), _tcserror(errno));
   }
   else if (chainState != 0)
   {
      UpdateCpuList(kc);
   }

   LockGuard lockGuard(s_dataLock);

   uint64_t totalDelta[CPU_TIME_COUNTERS];
   memset(totalDelta, 0, sizeof(totalDelta));
   uint64_t totalSum = 0;
   uint64_t contextSwitches = 0, interrupts = 0;
   int onlineCpus = 0;

   uint16_t sample[CPU_TIME_COUNTERS];
   for(int i = 0; i < s_cpus.size(); i++)
   {
      CpuUsageData *cpu = s_cpus.get(i);

      bool success = false;
      uint64_t curr[CPU_TIME_COUNTERS], currContextSwitches = 0, currInterrupts = 0;
      if ((cpu->kstat != nullptr) && (kstat_read(kc, cpu->kstat, nullptr) != -1))
      {
         success = ReadCounter(cpu->kstat, "pswitch", &currContextSwitches) && ReadCounter(cpu->kstat, "intr", &currInterrupts);
         for(int counter = 0; success && (counter < CPU_TIME_COUNTERS); counter++)
            success = ReadCounter(cpu->kstat, s_cpuTimeCounterNames[counter], &curr[counter]);
         if (success)
            onlineCpus++;
         else
            nxlog_debug_tag(DEBUG_TAG, 8, _T("CPUStatCollector: missing counters in kstat for CPU %d"), cpu->instance);
      }
      else
      {
         nxlog_debug_tag(DEBUG_TAG, 8, _T("CPUStatCollector: cannot read data for CPU %d (%s)"), cpu->instance, _tcserror(errno));
      }

      uint64_t sum = 0;
      uint64_t delta[CPU_TIME_COUNTERS];
      if (success && cpu->hasPrevious)
      {
         for(int counter = 0; counter < CPU_TIME_COUNTERS; counter++)
            delta[counter] = curr[counter] - cpu->previous[counter];
         sum = delta[CPU_TIME_IDLE] + delta[CPU_TIME_USER] + delta[CPU_TIME_KERNEL];
         contextSwitches += currContextSwitches - cpu->previousContextSwitches;
         interrupts += currInterrupts - cpu->previousInterrupts;
      }

      if (sum > 0)
      {
         for(int counter = 0; counter < CPU_TIME_COUNTERS; counter++)
         {
            sample[counter] = static_cast<uint16_t>(std::min(delta[counter], sum) * FP_FULL_SCALE / sum);
            totalDelta[counter] += delta[counter];
         }
         totalSum += sum;
      }
      else
      {
         // No data (CPU is offline or this is first reading) - count CPU as idle
         memset(sample, 0, sizeof(sample));
         sample[CPU_TIME_IDLE] = FP_FULL_SCALE;
      }
      cpu->addSample(s_historyPos, sample);

      if (success)
      {
         memcpy(cpu->previous, curr, sizeof(curr));
         cpu->previousContextSwitches = currContextSwitches;
         cpu->previousInterrupts = currInterrupts;
         cpu->hasPrevious = true;
      }
      else
      {
         cpu->hasPrevious = false;
      }
   }

   if (totalSum > 0)
   {
      for(int counter = 0; counter < CPU_TIME_COUNTERS; counter++)
         sample[counter] = static_cast<uint16_t>(std::min(totalDelta[counter], totalSum) * FP_FULL_SCALE / totalSum);
   }
   else
   {
      memset(sample, 0, sizeof(sample));
      sample[CPU_TIME_IDLE] = FP_FULL_SCALE;
   }
   s_total->addSample(s_historyPos, sample);
   s_contextSwitches = static_cast<uint32_t>(contextSwitches);
   s_interrupts = static_cast<uint32_t>(interrupts);

   s_historyPos++;
   if (s_historyPos == HISTORY_SIZE)
      s_historyPos = 0;

   CollectZoneUsage(kc, onlineCpus);

   kstat_unlock();
}

/**
 * CPU usage statistics collector thread
 */
void CPUStatCollector()
{
   kstat_lock();
   kstat_ctl_t *kc = kstat_open();
   if (kc == nullptr)
   {
      kstat_unlock();
      nxlog_write_tag(NXLOG_ERROR, DEBUG_TAG, _T("Unable to open kstat() context (%s), CPU statistics will not be collected"), _tcserror(errno));
      return;
   }
   UpdateCpuList(kc);
   kstat_unlock();

   nxlog_debug_tag(DEBUG_TAG, 1, _T("CPU stat collector thread started"));

   do
   {
      CollectUsage(kc);
   } while(!AgentSleepAndCheckForShutdown(1000));

   kstat_lock();
   kstat_close(kc);
   kstat_unlock();
   nxlog_debug_tag(DEBUG_TAG, 1, _T("CPU stat collector thread stopped"));
}

/**
 * Initialize CPU usage data (called before collector thread starts)
 */
void InitCPUUsageData()
{
   s_total = new CpuUsageData(-1);
}

/**
 * Release CPU usage data (called after collector thread stops)
 */
void ReleaseCPUUsageData()
{
   delete s_total;
   s_total = nullptr;
   s_cpus.clear();
   s_zones.clear();
}

/**
 * Get average CPU usage by zone for given averaging interval (0 - 1 minute, 1 - 5 minutes, 2 - 15 minutes)
 * as percentage of CPU time of all CPUs. Returns false if CPU usage is not collected for given zone.
 */
bool GetZoneCpuUsage(const char *name, int interval, double *usage)
{
   LockGuard lockGuard(s_dataLock);

   const ZoneCpuData *zone = nullptr;
   for(int i = 0; i < s_zones.size(); i++)
      if (!strcmp(s_zones.get(i)->name, name))
      {
         zone = s_zones.get(i);
         break;
      }
   if (zone == nullptr)
      return false;

   int steps = std::min(s_intervals[interval] / ZONE_SAMPLE_INTERVAL, zone->samples - 1);
   if (steps <= 0)
   {
      *usage = 0;
      return true;
   }

   int prev = (s_zoneHistoryPos - steps + ZONE_HISTORY_SIZE) % ZONE_HISTORY_SIZE;
   uint64_t capacity = s_zoneCapacity[s_zoneHistoryPos] - s_zoneCapacity[prev];
   uint64_t used = zone->cpuTime[s_zoneHistoryPos] - zone->cpuTime[prev];
   *usage = (capacity > 0) ? std::min(static_cast<double>(used) * 100.0 / static_cast<double>(capacity), 100.0) : 0;
   return true;
}

/**
 * Handler for System.CPU.Instances list
 */
LONG H_CpuInstanceList(const TCHAR *param, const TCHAR *arg, StringList *value, AbstractCommSession *session)
{
   LockGuard lockGuard(s_dataLock);
   for (int i = 0; i < s_cpus.size(); i++)
      value->add(s_cpus.get(i)->instance);
   return SYSINFO_RC_SUCCESS;
}

/**
 * Handlers for System.CPU.Usage parameters
 */
LONG H_CPUUsage(const TCHAR *param, const TCHAR *arg, TCHAR *value, AbstractCommSession *session)
{
   int interval;
   switch(arg[1])
   {
      case '0':
         interval = 0;
         break;
      case '1':
         interval = 1;
         break;
      case '2':
         interval = 2;
         break;
      default:
         return SYSINFO_RC_UNSUPPORTED;
   }

   int counter;
   bool invert = false;
   switch(arg[2])
   {
      case 'I':
         counter = CPU_TIME_IDLE;
         break;
      case 'Q':
         counter = CPU_TIME_INTERRUPT;
         break;
      case 'S':
         counter = CPU_TIME_KERNEL;
         break;
      case 'T':
         counter = CPU_TIME_IDLE;
         invert = true;
         break;
      case 'U':
         counter = CPU_TIME_USER;
         break;
      case 'W':
         counter = -1;  // Solaris does not account I/O wait time since Solaris 10
         break;
      default:
         return SYSINFO_RC_UNSUPPORTED;
   }

   int instance = -1;
   if (arg[0] != 'T')
   {
      char buffer[32] = "";
      AgentGetParameterArgA(param, 1, buffer, sizeof(buffer));
      char *eptr;
      instance = static_cast<int>(strtol(buffer, &eptr, 10));
      if ((buffer[0] == 0) || (*eptr != 0) || (instance < 0))
         return SYSINFO_RC_UNSUPPORTED;
   }

   double usage;
   {
      LockGuard lockGuard(s_dataLock);
      const CpuUsageData *data = nullptr;
      if (instance == -1)
      {
         data = s_total;
      }
      else
      {
         for(int i = 0; i < s_cpus.size(); i++)
            if (s_cpus.get(i)->instance == instance)
            {
               data = s_cpus.get(i);
               break;
            }
      }
      if (data == nullptr)
         return (instance == -1) ? SYSINFO_RC_ERROR : SYSINFO_RC_NO_SUCH_INSTANCE;
      usage = (counter != -1) ? data->getAverage(interval, counter) : 0;
   }

   if (invert)
      usage = 100.0 - usage;
   if (usage < 0)
      usage = 0;
   _sntprintf(value, MAX_RESULT_LENGTH, _T("%.2f"), usage);
   return SYSINFO_RC_SUCCESS;
}

/**
 * Handler for System.CPU.ContextSwitches and System.CPU.Interrupts (events during last second)
 */
LONG H_CpuEventRate(const TCHAR *param, const TCHAR *arg, TCHAR *value, AbstractCommSession *session)
{
   LockGuard lockGuard(s_dataLock);
   ret_uint(value, (*arg == _T('C')) ? s_contextSwitches : s_interrupts);
   return SYSINFO_RC_SUCCESS;
}

/**
 * Handler for System.CPU.CountOnline and System.CPU.CountOffline
 */
LONG H_CpuCountOnlineOffline(const TCHAR *param, const TCHAR *arg, TCHAR *value, AbstractCommSession *session)
{
   long online = sysconf(_SC_NPROCESSORS_ONLN);
   long configured = sysconf(_SC_NPROCESSORS_CONF);
   if ((online < 0) || (configured < 0))
      return SYSINFO_RC_ERROR;
   ret_uint(value, static_cast<uint32_t>((*arg == _T('N')) ? online : std::max(configured - online, 0L)));
   return SYSINFO_RC_SUCCESS;
}

/**
 * Handler for System.CPU.Model(*), System.CPU.Frequency(*), System.CPU.CoreId(*), System.CPU.PhysicalId(*)
 * (from cpu_info kstat)
 */
LONG H_CpuInfo(const TCHAR *param, const TCHAR *arg, TCHAR *value, AbstractCommSession *session)
{
   char buffer[32] = "";
   AgentGetParameterArgA(param, 1, buffer, sizeof(buffer));
   char *eptr;
   int instance = static_cast<int>(strtol(buffer, &eptr, 10));
   if ((buffer[0] == 0) || (*eptr != 0) || (instance < 0))
      return SYSINFO_RC_UNSUPPORTED;

   char name[32];
   snprintf(name, sizeof(name), "cpu_info%d", instance);
   switch(*arg)
   {
      case 'C':
         return ReadKStatValue("cpu_info", instance, name, "core_id", value, nullptr);
      case 'F':
      {
         kstat_named_t kn;
         LONG rc = ReadKStatValue("cpu_info", instance, name, "current_clock_Hz", nullptr, &kn);
         if (rc != SYSINFO_RC_SUCCESS)
            return rc;
         uint64_t hz = (kn.data_type == KSTAT_DATA_UINT64) ? kn.value.ui64 : ((kn.data_type == KSTAT_DATA_INT64) ? kn.value.i64 : kn.value.ui32);
         _sntprintf(value, MAX_RESULT_LENGTH, _T("%u.%03u"), static_cast<uint32_t>(hz / 1000000), static_cast<uint32_t>((hz / 1000) % 1000));
         return SYSINFO_RC_SUCCESS;
      }
      case 'M':
         return ReadKStatValue("cpu_info", instance, name, "brand", value, nullptr);
      case 'P':
         return ReadKStatValue("cpu_info", instance, name, "chip_id", value, nullptr);
      default:
         return SYSINFO_RC_UNSUPPORTED;
   }
}

/**
 * Handler for System.CPU.VendorId (reported on x86 only)
 */
LONG H_CpuVendorId(const TCHAR *param, const TCHAR *arg, TCHAR *value, AbstractCommSession *session)
{
   // Collector locks kstat before data lock, so kstat cannot be read while data lock is held
   int instance;
   {
      LockGuard lockGuard(s_dataLock);
      if (s_cpus.isEmpty())
         return SYSINFO_RC_ERROR;
      instance = s_cpus.get(0)->instance;
   }
   char name[32];
   snprintf(name, sizeof(name), "cpu_info%d", instance);
   LONG rc = ReadKStatValue("cpu_info", instance, name, "vendor_id", value, nullptr);
   return (rc == SYSINFO_RC_NO_SUCH_INSTANCE) ? SYSINFO_RC_UNSUPPORTED : rc;
}
