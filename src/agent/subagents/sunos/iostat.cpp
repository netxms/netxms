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
** File: iostat.cpp
**
**/

#include "sunos_subagent.h"
#include <math.h>

/**
 * History size
 */
#define HISTORY_SIZE    60

/**
 * Device I/O stats
 */
struct IOStatDevice
{
   char name[KSTAT_STRLEN];
   bool isDisk;      // whole disk (included in totals); partitions are reported individually only
   bool seen;
   bool hasPrevious;

   // previous raw values
   kstat_io_t previous;
   hrtime_t previousSnapTime;

   // history - values per second
   uint64_t histBytesRead[HISTORY_SIZE];
   uint64_t histBytesWritten[HISTORY_SIZE];
   uint32_t histReadOps[HISTORY_SIZE];
   uint32_t histWriteOps[HISTORY_SIZE];
   double histQueue[HISTORY_SIZE];     // average number of requests in wait and run queues
   double histBusy[HISTORY_SIZE];      // percentage of time with requests in run queue
   double histQueueTime[HISTORY_SIZE]; // time spent by requests in wait and run queues (nanoseconds)
   uint32_t histOps[HISTORY_SIZE];     // number of completed requests

   IOStatDevice(const char *_name, bool _isDisk)
   {
      memset(this, 0, sizeof(IOStatDevice));
      strlcpy(name, _name, KSTAT_STRLEN);
      isDisk = _isDisk;
   }
};

/**
 * Collected data
 */
static ObjectArray<IOStatDevice> s_devices(64, 64, Ownership::True);
static IOStatDevice s_total("", false);
static int s_currSlot = 0;   // current history slot
static Mutex s_dataLock(MutexType::FAST);

/**
 * Sample of single device
 */
struct IOStatSample
{
   char name[KSTAT_STRLEN];
   bool isDisk;
   kstat_io_t data;
   hrtime_t snapTime;
};

/**
 * Find device by name. Search starts at given position because devices usually come in the same order.
 * Must be called with data lock held.
 */
static IOStatDevice *FindDevice(const char *name, int *hint)
{
   int count = s_devices.size();
   for(int i = 0; i < count; i++)
   {
      int index = (*hint + i) % count;
      IOStatDevice *d = s_devices.get(index);
      if (!strcmp(d->name, name))
      {
         *hint = index + 1;
         return d;
      }
   }
   return nullptr;
}

/**
 * Process sample for single device. Must be called with data lock held.
 */
static void ProcessSample(IOStatDevice *d, const IOStatSample *sample)
{
   d->seen = true;
   if (d->hasPrevious && (sample->snapTime > d->previousSnapTime))
   {
      double elapsed = static_cast<double>(sample->snapTime - d->previousSnapTime);   // nanoseconds
      double scale = 1000000000.0 / elapsed;
      const kstat_io_t *curr = &sample->data;
      const kstat_io_t *prev = &d->previous;
      d->histBytesRead[s_currSlot] = static_cast<uint64_t>(static_cast<double>(curr->nread - prev->nread) * scale + 0.5);
      d->histBytesWritten[s_currSlot] = static_cast<uint64_t>(static_cast<double>(curr->nwritten - prev->nwritten) * scale + 0.5);
      d->histReadOps[s_currSlot] = static_cast<uint32_t>(static_cast<double>(curr->reads - prev->reads) * scale + 0.5);
      d->histWriteOps[s_currSlot] = static_cast<uint32_t>(static_cast<double>(curr->writes - prev->writes) * scale + 0.5);
      d->histQueue[s_currSlot] = static_cast<double>((curr->wlentime - prev->wlentime) + (curr->rlentime - prev->rlentime)) / elapsed;
      double busy = static_cast<double>(curr->rtime - prev->rtime) * 100.0 / elapsed;
      d->histBusy[s_currSlot] = (busy > 100.0) ? 100.0 : busy;
      d->histQueueTime[s_currSlot] = static_cast<double>((curr->wlentime - prev->wlentime) + (curr->rlentime - prev->rlentime));
      d->histOps[s_currSlot] = (curr->reads - prev->reads) + (curr->writes - prev->writes);
   }
   memcpy(&d->previous, &sample->data, sizeof(kstat_io_t));
   d->previousSnapTime = sample->snapTime;
   d->hasPrevious = true;
}

/**
 * Update collected data from new samples
 */
static void UpdateData(IOStatSample *samples, int count)
{
   LockGuard lockGuard(s_dataLock);

   for(int i = 0; i < s_devices.size(); i++)
      s_devices.get(i)->seen = false;

   int hint = 0;
   for(int i = 0; i < count; i++)
   {
      IOStatDevice *d = FindDevice(samples[i].name, &hint);
      if (d == nullptr)
      {
         nxlog_debug_tag(DEBUG_TAG, 5, _T("Device %hs added to I/O stat collection"), samples[i].name);
         d = new IOStatDevice(samples[i].name, samples[i].isDisk);
         s_devices.add(d);
      }
      ProcessSample(d, &samples[i]);
   }

   // Remove devices that are gone
   for(int i = 0; i < s_devices.size(); i++)
   {
      IOStatDevice *d = s_devices.get(i);
      if (!d->seen)
      {
         nxlog_debug_tag(DEBUG_TAG, 5, _T("Device %hs removed from I/O stat collection"), d->name);
         s_devices.remove(i);
         i--;
      }
   }

   // Calculate totals (whole disks only)
   uint64_t br = 0, bw = 0;
   uint32_t r = 0, w = 0, ops = 0;
   double q = 0, busy = 0, qtime = 0;
   for(int i = 0; i < s_devices.size(); i++)
   {
      IOStatDevice *d = s_devices.get(i);
      if (!d->isDisk)
         continue;
      br += d->histBytesRead[s_currSlot];
      bw += d->histBytesWritten[s_currSlot];
      r += d->histReadOps[s_currSlot];
      w += d->histWriteOps[s_currSlot];
      q += d->histQueue[s_currSlot];
      qtime += d->histQueueTime[s_currSlot];
      ops += d->histOps[s_currSlot];
      if (d->histBusy[s_currSlot] > busy)
         busy = d->histBusy[s_currSlot];
   }
   s_total.histBytesRead[s_currSlot] = br;
   s_total.histBytesWritten[s_currSlot] = bw;
   s_total.histReadOps[s_currSlot] = r;
   s_total.histWriteOps[s_currSlot] = w;
   s_total.histQueue[s_currSlot] = q;
   s_total.histBusy[s_currSlot] = busy;
   s_total.histQueueTime[s_currSlot] = qtime;
   s_total.histOps[s_currSlot] = ops;

   s_currSlot++;
   if (s_currSlot == HISTORY_SIZE)
      s_currSlot = 0;
}

/**
 * I/O stat collector
 */
void IOStatCollector()
{
   kstat_lock();
   kstat_ctl_t *kc = kstat_open();
   kstat_unlock();
   if (kc == nullptr)
   {
      nxlog_write_tag(NXLOG_ERROR, DEBUG_TAG, _T("IOStatCollector: call to kstat_open failed (%s), I/O statistic will not be collected"), _tcserror(errno));
      return;
   }

   nxlog_debug_tag(DEBUG_TAG, 1, _T("I/O stat collector thread started"));

   int sampleBufferSize = 64;
   IOStatSample *samples = MemAllocArrayNoInit<IOStatSample>(sampleBufferSize);
   do
   {
      int count = 0;
      kstat_lock();
      if (kstat_chain_update(kc) == -1)
         nxlog_debug_tag(DEBUG_TAG, 6, _T("IOStatCollector: kstat_chain_update failed (%s)"), _tcserror(errno));
      for(kstat_t *kp = kc->kc_chain; kp != nullptr; kp = kp->ks_next)
      {
         if (kp->ks_type != KSTAT_TYPE_IO)
            continue;

         // Only disks and their partitions (skip NFS mounts, USB pipes, multipath I/O paths, etc.)
         bool isDisk = !strcmp(kp->ks_class, "disk");
         if (!isDisk && strcmp(kp->ks_class, "partition"))
            continue;

         if (count == sampleBufferSize)
         {
            sampleBufferSize += 64;
            samples = MemReallocArray(samples, sampleBufferSize);
         }

         IOStatSample *s = &samples[count];
         if (kstat_read(kc, kp, &s->data) == -1)
         {
            nxlog_debug_tag(DEBUG_TAG, 7, _T("IOStatCollector: kstat_read failed for %hs (%s)"), kp->ks_name, _tcserror(errno));
            continue;
         }
         strlcpy(s->name, kp->ks_name, KSTAT_STRLEN);
         s->isDisk = isDisk;
         s->snapTime = kp->ks_snaptime;
         count++;
      }
      kstat_unlock();

      UpdateData(samples, count);
   } while(!AgentSleepAndCheckForShutdown(1000));

   MemFree(samples);
   kstat_lock();
   kstat_close(kc);
   kstat_unlock();
   nxlog_debug_tag(DEBUG_TAG, 1, _T("I/O stat collector thread stopped"));
}

/**
 * Calculate average value for series
 */
template<typename T> static double CalculateAverage(const T *series)
{
   double sum = 0;
   for(int i = 0; i < HISTORY_SIZE; i++)
      sum += static_cast<double>(series[i]);
   return sum / HISTORY_SIZE;
}

/**
 * Calculate min value for series
 */
template<typename T> static T CalculateMin(const T *series)
{
   T value = series[0];
   for(int i = 1; i < HISTORY_SIZE; i++)
      if (series[i] < value)
         value = series[i];
   return value;
}

/**
 * Calculate max value for series
 */
template<typename T> static T CalculateMax(const T *series)
{
   T value = series[0];
   for(int i = 1; i < HISTORY_SIZE; i++)
      if (series[i] > value)
         value = series[i];
   return value;
}

/**
 * Get I/O stat value for device. Must be called with data lock held.
 */
static LONG GetDeviceValue(const IOStatDevice *d, int type, TCHAR *value)
{
   switch(type)
   {
      case IOSTAT_NUM_READS:
         ret_double(value, CalculateAverage(d->histReadOps));
         break;
      case IOSTAT_NUM_READS_MIN:
         ret_uint(value, CalculateMin(d->histReadOps));
         break;
      case IOSTAT_NUM_READS_MAX:
         ret_uint(value, CalculateMax(d->histReadOps));
         break;
      case IOSTAT_NUM_WRITES:
         ret_double(value, CalculateAverage(d->histWriteOps));
         break;
      case IOSTAT_NUM_WRITES_MIN:
         ret_uint(value, CalculateMin(d->histWriteOps));
         break;
      case IOSTAT_NUM_WRITES_MAX:
         ret_uint(value, CalculateMax(d->histWriteOps));
         break;
      case IOSTAT_QUEUE:
         ret_double(value, CalculateAverage(d->histQueue));
         break;
      case IOSTAT_QUEUE_MIN:
         ret_uint(value, static_cast<uint32_t>(round(CalculateMin(d->histQueue))));
         break;
      case IOSTAT_QUEUE_MAX:
         ret_uint(value, static_cast<uint32_t>(round(CalculateMax(d->histQueue))));
         break;
      case IOSTAT_NUM_RBYTES:
         ret_uint64(value, static_cast<uint64_t>(CalculateAverage(d->histBytesRead)));
         break;
      case IOSTAT_NUM_RBYTES_MIN:
         ret_uint64(value, CalculateMin(d->histBytesRead));
         break;
      case IOSTAT_NUM_RBYTES_MAX:
         ret_uint64(value, CalculateMax(d->histBytesRead));
         break;
      case IOSTAT_NUM_WBYTES:
         ret_uint64(value, static_cast<uint64_t>(CalculateAverage(d->histBytesWritten)));
         break;
      case IOSTAT_NUM_WBYTES_MIN:
         ret_uint64(value, CalculateMin(d->histBytesWritten));
         break;
      case IOSTAT_NUM_WBYTES_MAX:
         ret_uint64(value, CalculateMax(d->histBytesWritten));
         break;
      case IOSTAT_IO_TIME:
         ret_double(value, CalculateAverage(d->histBusy));
         break;
      case IOSTAT_WAIT_TIME:
      {
         // Average time of request in wait and run queues during last minute (milliseconds)
         double queueTime = 0, ops = 0;
         for(int i = 0; i < HISTORY_SIZE; i++)
         {
            queueTime += d->histQueueTime[i];
            ops += d->histOps[i];
         }
         ret_uint(value, (ops > 0) ? static_cast<uint32_t>(queueTime / ops / 1000000.0 + 0.5) : 0);
         break;
      }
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
   int type = CAST_FROM_POINTER(arg, int);
   LockGuard lockGuard(s_dataLock);
   if (type == IOSTAT_IO_TIME)
   {
      // Report maximum disk utilization across all disks
      double maxValue = 0;
      for(int i = 0; i < s_devices.size(); i++)
      {
         IOStatDevice *d = s_devices.get(i);
         if (!d->isDisk)
            continue;
         double v = CalculateAverage(d->histBusy);
         if (v > maxValue)
            maxValue = v;
      }
      ret_double(value, maxValue);
      return SYSINFO_RC_SUCCESS;
   }
   return GetDeviceValue(&s_total, type, value);
}

/**
 * Get I/O stat for specific device
 */
LONG H_IOStats(const TCHAR *cmd, const TCHAR *arg, TCHAR *value, AbstractCommSession *session)
{
   char device[KSTAT_STRLEN];
   if (!AgentGetParameterArgA(cmd, 1, device, KSTAT_STRLEN))
      return SYSINFO_RC_UNSUPPORTED;

   LockGuard lockGuard(s_dataLock);
   int hint = 0;
   IOStatDevice *d = FindDevice(device, &hint);
   if (d == nullptr)
      return SYSINFO_RC_NO_SUCH_INSTANCE;
   return GetDeviceValue(d, CAST_FROM_POINTER(arg, int), value);
}

/**
 * Handler for System.IO.Devices (disks) and System.IO.LogicalDevices (partitions) lists
 */
LONG H_IODevices(const TCHAR *cmd, const TCHAR *arg, StringList *value, AbstractCommSession *session)
{
   bool disks = (*arg == _T('D'));
   LockGuard lockGuard(s_dataLock);
   for(int i = 0; i < s_devices.size(); i++)
   {
      IOStatDevice *d = s_devices.get(i);
      if (d->isDisk == disks)
         value->addMBString(d->name);
   }
   return SYSINFO_RC_SUCCESS;
}
