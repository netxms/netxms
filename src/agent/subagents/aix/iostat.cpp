/* 
** NetXMS subagent for AIX
** Copyright (C) 2006 Alex Kirhenshtein
** Copyright (C) 2011-2026 Victor Kirhenshtein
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
*/

#include "aix_subagent.h"
#include <sys/systemcfg.h>

#define SAMPLE_COUNT    60

/**
 * Disk information
 */
struct DiskInfo
{
   char name[IDENTIFIER_LENGTH];
   bool present;
   uint32_t lastSample;
   int queueLen[SAMPLE_COUNT];
   uint64_t transfers[SAMPLE_COUNT];
   uint64_t reads[SAMPLE_COUNT];
   uint64_t writes[SAMPLE_COUNT];
   uint64_t bytesRead[SAMPLE_COUNT];
   uint64_t bytesWritten[SAMPLE_COUNT];
   uint64_t queueTime[SAMPLE_COUNT];      // nanoseconds
   uint64_t readServiceTime[SAMPLE_COUNT];   // nanoseconds
   uint64_t writeServiceTime[SAMPLE_COUNT];  // nanoseconds
   uint64_t ioTime[SAMPLE_COUNT];         // clock ticks
   perfstat_disk_t last;

   void clearSlot(int slot)
   {
      queueLen[slot] = 0;
      transfers[slot] = 0;
      reads[slot] = 0;
      writes[slot] = 0;
      bytesRead[slot] = 0;
      bytesWritten[slot] = 0;
      queueTime[slot] = 0;
      readServiceTime[slot] = 0;
      writeServiceTime[slot] = 0;
      ioTime[slot] = 0;
   }
};

/**
 * Static data
 */
static DiskInfo s_total;
static ObjectArray<DiskInfo> s_devices(64, 64, Ownership::True);
static int s_currSlot = 0;
static uint32_t s_sampleId = 0;
static THREAD s_collectorThread = INVALID_THREAD_HANDLE;
static Mutex s_dataLock(MutexType::FAST);
static Condition s_condShutdown(true);
static double s_timeBaseToNanoseconds = 1;
static long s_clockTicksPerSecond = 100;

/**
 * Calculate counter delta. Counter going backwards (device reset) gives 0.
 */
static inline uint64_t CounterDelta(uint64_t curr, uint64_t last)
{
   return (curr >= last) ? curr - last : 0;
}

/**
 * Convert time base delta to nanoseconds
 */
static inline uint64_t TimeBaseDelta(uint64_t curr, uint64_t last)
{
   return static_cast<uint64_t>(static_cast<double>(CounterDelta(curr, last)) * s_timeBaseToNanoseconds);
}

/**
 * Calculate total values
 */
static void CalculateTotals()
{
   s_total.clearSlot(s_currSlot);
   for(int i = 0; i < s_devices.size(); i++)
   {
      DiskInfo *d = s_devices.get(i);
      s_total.queueLen[s_currSlot] += d->queueLen[s_currSlot];
      s_total.transfers[s_currSlot] += d->transfers[s_currSlot];
      s_total.reads[s_currSlot] += d->reads[s_currSlot];
      s_total.writes[s_currSlot] += d->writes[s_currSlot];
      s_total.bytesRead[s_currSlot] += d->bytesRead[s_currSlot];
      s_total.bytesWritten[s_currSlot] += d->bytesWritten[s_currSlot];
      s_total.queueTime[s_currSlot] += d->queueTime[s_currSlot];
      s_total.readServiceTime[s_currSlot] += d->readServiceTime[s_currSlot];
      s_total.writeServiceTime[s_currSlot] += d->writeServiceTime[s_currSlot];
   }
}

/**
 * Find device by name. Index hint is checked first because perfstat returns disks in stable order.
 */
static DiskInfo *FindDevice(const char *name, int hint)
{
   if ((hint >= 0) && (hint < s_devices.size()) && !strcmp(s_devices.get(hint)->name, name))
      return s_devices.get(hint);
   for(int i = 0; i < s_devices.size(); i++)
   {
      DiskInfo *d = s_devices.get(i);
      if (!strcmp(d->name, name))
         return d;
   }
   return nullptr;
}

/**
 * Process stats for single disk
 */
static void ProcessDiskStats(perfstat_disk_t *di, int index)
{
   DiskInfo *dev = FindDevice(di->name, index);
   if (dev == nullptr)
   {
      dev = new DiskInfo();
      strlcpy(dev->name, di->name, IDENTIFIER_LENGTH);
      s_devices.add(dev);
      nxlog_debug_tag(AIX_DEBUG_TAG, 4, _T("Device %hs on adapter %hs added to I/O stat collection"), dev->name, di->adapter);
   }

   dev->lastSample = s_sampleId;
   if (!dev->present)
   {
      // New or reappeared device - no previous data, ignore this sample
      dev->present = true;
      dev->clearSlot(s_currSlot);
      memcpy(&dev->last, di, sizeof(perfstat_disk_t));
      return;
   }

   dev->queueLen[s_currSlot] = static_cast<int>(di->qdepth);
   dev->transfers[s_currSlot] = CounterDelta(di->xfers, dev->last.xfers);
   dev->reads[s_currSlot] = CounterDelta(di->__rxfers, dev->last.__rxfers);
   dev->writes[s_currSlot] = CounterDelta(di->xfers - di->__rxfers, dev->last.xfers - dev->last.__rxfers);
   dev->bytesRead[s_currSlot] = CounterDelta(di->rblks, dev->last.rblks) * di->bsize;
   dev->bytesWritten[s_currSlot] = CounterDelta(di->wblks, dev->last.wblks) * di->bsize;
   dev->queueTime[s_currSlot] = TimeBaseDelta(di->wq_time, dev->last.wq_time);
   dev->readServiceTime[s_currSlot] = TimeBaseDelta(di->rserv, dev->last.rserv);
   dev->writeServiceTime[s_currSlot] = TimeBaseDelta(di->wserv, dev->last.wserv);
   dev->ioTime[s_currSlot] = CounterDelta(di->time, dev->last.time);

   memcpy(&dev->last, di, sizeof(perfstat_disk_t));
}

/**
 * Collect one sample. Returns false if data cannot be read.
 */
static bool CollectSample()
{
   int diskCount = perfstat_disk(nullptr, nullptr, sizeof(perfstat_disk_t), 0);
   if (diskCount < 0)
   {
      nxlog_debug_tag(AIX_DEBUG_TAG, 6, _T("Call to perfstat_disk failed (%s)"), _tcserror(errno));
      return false;
   }

   perfstat_disk_t *data = MemAllocArrayNoInit<perfstat_disk_t>(diskCount + 1);
   perfstat_id_t firstdisk;
   strcpy(firstdisk.name, FIRST_DISK);
   diskCount = perfstat_disk(&firstdisk, data, sizeof(perfstat_disk_t), diskCount);
   if (diskCount < 0)
   {
      nxlog_debug_tag(AIX_DEBUG_TAG, 6, _T("Call to perfstat_disk failed (%s)"), _tcserror(errno));
      MemFree(data);
      return false;
   }

   for(int i = 0; i < s_devices.size(); i++)
      s_devices.get(i)->clearSlot(s_currSlot);

   s_sampleId++;
   for(int i = 0; i < diskCount; i++)
      ProcessDiskStats(&data[i], i);
   MemFree(data);

   for(int i = 0; i < s_devices.size(); i++)
   {
      DiskInfo *dev = s_devices.get(i);
      if (dev->present && (dev->lastSample != s_sampleId))
      {
         nxlog_debug_tag(AIX_DEBUG_TAG, 4, _T("Device %hs is no longer reported by perfstat"), dev->name);
         dev->present = false;
      }
   }
   return true;
}

/**
 * I/O stat collector
 */
static void IOStatCollector()
{
   nxlog_debug_tag(AIX_DEBUG_TAG, 1, _T("I/O stat collector thread started"));

   while(!s_condShutdown.wait(1000))
   {
      LockGuard lockGuard(s_dataLock);
      if (CollectSample())
      {
         CalculateTotals();
         s_currSlot++;
         if (s_currSlot == SAMPLE_COUNT)
            s_currSlot = 0;
      }
   }

   nxlog_debug_tag(AIX_DEBUG_TAG, 1, _T("I/O stat collector thread stopped"));
}

/**
 * Initialize I/O stat collector
 */
void StartIOStatCollector()
{
   memset(&s_total, 0, sizeof(s_total));
   if ((_system_configuration.Xint != 0) && (_system_configuration.Xfrac != 0))
      s_timeBaseToNanoseconds = static_cast<double>(_system_configuration.Xint) / static_cast<double>(_system_configuration.Xfrac);
   s_clockTicksPerSecond = sysconf(_SC_CLK_TCK);
   if (s_clockTicksPerSecond <= 0)
      s_clockTicksPerSecond = 100;
   s_collectorThread = ThreadCreateEx(IOStatCollector);
}

/**
 * Shutdown I/O stat collector
 */
void ShutdownIOStatCollector()
{
   s_condShutdown.set();
   ThreadJoin(s_collectorThread);
   s_devices.clear();
}

/**
 * Calculate average value for 32bit series
 */
static double CalculateAverage(const int *series)
{
   double sum = 0;
   for(int i = 0; i < SAMPLE_COUNT; i++)
      sum += series[i];
   return sum / SAMPLE_COUNT;
}

/**
 * Calculate average value for 64bit series
 */
static double CalculateAverage(const uint64_t *series)
{
   double sum = 0;
   for(int i = 0; i < SAMPLE_COUNT; i++)
      sum += static_cast<double>(series[i]);
   return sum / SAMPLE_COUNT;
}

/**
 * Calculate average time per operation in milliseconds
 */
static uint32_t CalculateAverageTime(const uint64_t *opcount, const uint64_t *times, const uint64_t *times2 = nullptr, const uint64_t *times3 = nullptr)
{
   uint64_t totalOps = 0;
   uint64_t totalTime = 0;
   for(int i = 0; i < SAMPLE_COUNT; i++)
   {
      totalOps += opcount[i];
      totalTime += times[i];
      if (times2 != nullptr)
         totalTime += times2[i];
      if (times3 != nullptr)
         totalTime += times3[i];
   }
   return (totalOps == 0) ? 0 : static_cast<uint32_t>(totalTime / totalOps / 1000000);
}

/**
 * Calculate average wait time for reads or writes in milliseconds: average service time of operations of
 * given type plus average queue time (queue time is not tracked separately for reads and writes)
 */
static uint32_t CalculateAverageWaitTime(const uint64_t *opcount, const uint64_t *serviceTime, const uint64_t *transfers, const uint64_t *queueTime)
{
   uint64_t ops = 0, svcTime = 0, xfers = 0, qTime = 0;
   for(int i = 0; i < SAMPLE_COUNT; i++)
   {
      ops += opcount[i];
      svcTime += serviceTime[i];
      xfers += transfers[i];
      qTime += queueTime[i];
   }
   if (ops == 0)
      return 0;
   uint64_t ns = svcTime / ops + ((xfers > 0) ? qTime / xfers : 0);
   return static_cast<uint32_t>(ns / 1000000);
}

/**
 * Get disk busy percentage
 */
static double GetDiskBusyPercentage(const DiskInfo *dev)
{
   double v = CalculateAverage(dev->ioTime) * 100.0 / s_clockTicksPerSecond;
   return (v > 100.0) ? 100.0 : v;
}

/**
 * Get I/O stat value
 */
static LONG GetIOStatValue(const DiskInfo *dev, int metric, TCHAR *value)
{
   switch(metric)
   {
      case IOSTAT_NUM_READS:
         ret_double(value, CalculateAverage(dev->reads));
         break;
      case IOSTAT_NUM_WRITES:
         ret_double(value, CalculateAverage(dev->writes));
         break;
      case IOSTAT_NUM_XFERS:
         ret_double(value, CalculateAverage(dev->transfers));
         break;
      case IOSTAT_QUEUE:
         ret_double(value, CalculateAverage(dev->queueLen));
         break;
      case IOSTAT_NUM_RBYTES:
         ret_uint64(value, static_cast<uint64_t>(CalculateAverage(dev->bytesRead)));
         break;
      case IOSTAT_NUM_WBYTES:
         ret_uint64(value, static_cast<uint64_t>(CalculateAverage(dev->bytesWritten)));
         break;
      case IOSTAT_WAIT_TIME:
         ret_uint(value, CalculateAverageTime(dev->transfers, dev->queueTime, dev->readServiceTime, dev->writeServiceTime));
         break;
      case IOSTAT_READ_WAIT_TIME:
         ret_uint(value, CalculateAverageWaitTime(dev->reads, dev->readServiceTime, dev->transfers, dev->queueTime));
         break;
      case IOSTAT_WRITE_WAIT_TIME:
         ret_uint(value, CalculateAverageWaitTime(dev->writes, dev->writeServiceTime, dev->transfers, dev->queueTime));
         break;
      default:
         return SYSINFO_RC_UNSUPPORTED;
   }
   return SYSINFO_RC_SUCCESS;
}

/**
 * Get total I/O stat value
 */
LONG H_IOStatsTotal(const TCHAR *cmd, const TCHAR *arg, TCHAR *value, AbstractCommSession *session)
{
   LockGuard lockGuard(s_dataLock);
   int metric = CAST_FROM_POINTER(arg, int);
   if (metric == IOSTAT_IO_TIME)
   {
      // Report maximum disk utilization across all devices
      double maxValue = 0;
      for(int i = 0; i < s_devices.size(); i++)
      {
         double v = GetDiskBusyPercentage(s_devices.get(i));
         if (v > maxValue)
            maxValue = v;
      }
      ret_double(value, maxValue);
      return SYSINFO_RC_SUCCESS;
   }
   return GetIOStatValue(&s_total, metric, value);
}

/**
 * Get I/O stat for specific device
 */
LONG H_IOStats(const TCHAR *cmd, const TCHAR *arg, TCHAR *value, AbstractCommSession *session)
{
   char device[MAX_PATH];
   if (!AgentGetParameterArgA(cmd, 1, device, MAX_PATH))
      return SYSINFO_RC_UNSUPPORTED;

   LockGuard lockGuard(s_dataLock);
   const DiskInfo *dev = FindDevice(device, -1);
   if ((dev == nullptr) || !dev->present)
      return SYSINFO_RC_NO_SUCH_INSTANCE;

   int metric = CAST_FROM_POINTER(arg, int);
   if (metric == IOSTAT_IO_TIME)
   {
      ret_double(value, GetDiskBusyPercentage(dev));
      return SYSINFO_RC_SUCCESS;
   }
   return GetIOStatValue(dev, metric, value);
}

/**
 * Handler for System.IO.Devices list
 */
LONG H_IODevices(const TCHAR *cmd, const TCHAR *arg, StringList *value, AbstractCommSession *session)
{
   LockGuard lockGuard(s_dataLock);
   for(int i = 0; i < s_devices.size(); i++)
   {
      DiskInfo *d = s_devices.get(i);
      if (d->present)
         value->addMBString(d->name);
   }
   return SYSINFO_RC_SUCCESS;
}
