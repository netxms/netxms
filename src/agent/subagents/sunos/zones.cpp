/*
** NetXMS subagent for SunOS/Solaris
** Copyright (C) 2026 Victor Kirhenshtein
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
** File: zones.cpp
**
**/

#include "sunos_subagent.h"
#include <sys/vm_usage.h>

/**
 * Zone information from zoneadm
 */
struct ZoneInfo
{
   int id;  // -1 if zone is not running
   String name;
   String state;
   String path;
   String uuid;
   String brand;
   String ipType;
   char nameA[ZONENAME_MAX];

   ZoneInfo(const StringList& fields) : name(fields.get(1)), state(fields.get(2)), path(fields.get(3)), uuid(fields.get(4)), brand(fields.get(5)), ipType(fields.get(6))
   {
      const TCHAR *s = fields.get(0);
      TCHAR *eptr;
      id = static_cast<int>(_tcstol(s, &eptr, 10));
      if ((*s == 0) || (*eptr != 0))
         id = -1;
      size_t bytes = tchar_to_utf8(name, -1, nameA, sizeof(nameA) - 1);
      nameA[bytes] = 0;
   }
};

/**
 * Zone memory usage
 */
struct ZoneMemoryUsage
{
   uint64_t rss;     // resident memory (pages shared between processes are counted once)
   uint64_t swap;    // reserved swap
};

/**
 * Read zones visible to this zone (all zones in global zone, only itself in non-global zone)
 */
static bool ReadZones(ObjectArray<ZoneInfo> *zones)
{
   StringList *output = ExecuteCommand(_T("['/usr/sbin/zoneadm','list','-c','-p']"));
   if (output == nullptr)
      return false;
   for(int i = 0; i < output->size(); i++)
   {
      StringList fields = SplitParseableLine(output->get(i));
      if (fields.size() >= 7)
         zones->add(new ZoneInfo(fields));
   }
   delete output;
   return true;
}

/**
 * Handler for Solaris.Zones list
 */
LONG H_ZoneList(const TCHAR *param, const TCHAR *arg, StringList *value, AbstractCommSession *session)
{
   ObjectArray<ZoneInfo> zones(16, 16, Ownership::True);
   if (!ReadZones(&zones))
      return SYSINFO_RC_ERROR;
   for(int i = 0; i < zones.size(); i++)
      value->add(zones.get(i)->name);
   return SYSINFO_RC_SUCCESS;
}

/**
 * Find zone by name. Returns nullptr if zone does not exist.
 */
static ZoneInfo *FindZone(ObjectArray<ZoneInfo> *zones, const char *name)
{
   for(int i = 0; i < zones->size(); i++)
      if (!strcmp(zones->get(i)->nameA, name))
         return zones->get(i);
   return nullptr;
}

/**
 * Get ID of running zone from metric argument. Returns -1 if zone exists but is not running.
 */
static LONG GetZoneIdFromArgument(const TCHAR *param, char *name, size_t size, zoneid_t *id)
{
   if (!AgentGetParameterArgA(param, 1, name, size) || (name[0] == 0))
      return SYSINFO_RC_UNSUPPORTED;

   *id = getzoneidbyname(name);
   if (*id != -1)
      return SYSINFO_RC_SUCCESS;

   ObjectArray<ZoneInfo> zones(16, 16, Ownership::True);
   if (!ReadZones(&zones))
      return SYSINFO_RC_ERROR;
   return (FindZone(&zones, name) != nullptr) ? SYSINFO_RC_SUCCESS : SYSINFO_RC_NO_SUCH_INSTANCE;
}

/**
 * Read memory usage of all running zones visible to this zone
 */
static bool ReadZoneMemoryUsage(std::map<zoneid_t, ZoneMemoryUsage> *usage)
{
   // Calculation is expensive, so results up to 30 seconds old are accepted (kernel caches them)
   for(int attempt = 0; attempt < 3; attempt++)
   {
      size_t count = 0;
      if (getvmusage(VMUSAGE_ALL_ZONES, 30, nullptr, &count) != 0)
      {
         nxlog_debug_tag(DEBUG_TAG, 5, _T("ReadZoneMemoryUsage: getvmusage failed (%s)"), _tcserror(errno));
         return false;
      }

      count += 4;  // Allow for zones booted between two calls
      Buffer<vmusage_t, 4096> results(count);
      if (getvmusage(VMUSAGE_ALL_ZONES, 30, results, &count) != 0)
      {
         if (errno == EOVERFLOW)
            continue;
         nxlog_debug_tag(DEBUG_TAG, 5, _T("ReadZoneMemoryUsage: getvmusage failed (%s)"), _tcserror(errno));
         return false;
      }

      for(size_t i = 0; i < count; i++)
      {
         ZoneMemoryUsage u;
         u.rss = results[i].vmu_rss_all;
         u.swap = results[i].vmu_swap_all;
         usage->emplace(results[i].vmu_zoneid, u);
      }
      return true;
   }
   return false;
}

/**
 * Get physical memory cap of running zone (0 if not set)
 */
static uint64_t GetZoneMemoryCap(zoneid_t id)
{
   uint64_t cap;
   return (zone_getattr(id, ZONE_ATTR_PHYS_MCAP, &cap, sizeof(cap)) == sizeof(cap)) ? cap : 0;
}

/**
 * Get CPU cap of running zone in number of CPUs (0 if not set)
 */
static double GetZoneCpuCap(zoneid_t id)
{
   char name[64];
   snprintf(name, sizeof(name), "cpucaps_zone_%d", static_cast<int>(id));
   kstat_named_t kn;
   if (ReadKStatValue("caps", id, name, "value", nullptr, &kn) != SYSINFO_RC_SUCCESS)
      return 0;
   uint64_t value = (kn.data_type == KSTAT_DATA_UINT64) ? kn.value.ui64 : kn.value.ui32;
   return static_cast<double>(value) / 100.0;  // cap is set in percents of single CPU
}

/**
 * Get physical memory size of this system or zone
 */
static uint64_t GetPhysicalMemorySize()
{
   return static_cast<uint64_t>(sysconf(_SC_PHYS_PAGES)) * static_cast<uint64_t>(sysconf(_SC_PAGESIZE));
}

/**
 * Handler for Solaris.Zones table
 */
LONG H_ZoneTable(const TCHAR *param, const TCHAR *arg, Table *value, AbstractCommSession *session)
{
   ObjectArray<ZoneInfo> zones(16, 16, Ownership::True);
   if (!ReadZones(&zones))
      return SYSINFO_RC_ERROR;

   std::map<zoneid_t, ZoneMemoryUsage> memoryUsage;
   ReadZoneMemoryUsage(&memoryUsage);

   value->addColumn(_T("NAME"), DCI_DT_STRING, _T("Name"), true);
   value->addColumn(_T("ID"), DCI_DT_INT, _T("ID"));
   value->addColumn(_T("STATE"), DCI_DT_STRING, _T("State"));
   value->addColumn(_T("BRAND"), DCI_DT_STRING, _T("Brand"));
   value->addColumn(_T("IP_TYPE"), DCI_DT_STRING, _T("IP Type"));
   value->addColumn(_T("PATH"), DCI_DT_STRING, _T("Path"));
   value->addColumn(_T("UUID"), DCI_DT_STRING, _T("UUID"));
   value->addColumn(_T("CPU_USAGE"), DCI_DT_FLOAT, _T("CPU Usage"));
   value->addColumn(_T("CPU_CAP"), DCI_DT_FLOAT, _T("CPU Cap"));
   value->addColumn(_T("MEMORY_USED"), DCI_DT_UINT64, _T("Memory Used"));
   value->addColumn(_T("MEMORY_CAP"), DCI_DT_UINT64, _T("Memory Cap"));
   value->addColumn(_T("SWAP_USED"), DCI_DT_UINT64, _T("Swap Used"));

   for(int i = 0; i < zones.size(); i++)
   {
      ZoneInfo *zone = zones.get(i);
      value->addRow();
      value->set(0, zone->name);
      value->set(1, zone->id);
      value->set(2, zone->state);
      value->set(3, zone->brand);
      value->set(4, zone->ipType);
      value->set(5, zone->path);
      value->set(6, zone->uuid);

      double cpuUsage = 0;
      double cpuCap = 0;
      uint64_t memoryUsed = 0, memoryCap = 0, swapUsed = 0;
      if (zone->id != -1)
      {
         GetZoneCpuUsage(zone->nameA, 0, &cpuUsage);
         cpuCap = GetZoneCpuCap(zone->id);
         memoryCap = GetZoneMemoryCap(zone->id);
         auto it = memoryUsage.find(zone->id);
         if (it != memoryUsage.end())
         {
            memoryUsed = it->second.rss;
            swapUsed = it->second.swap;
         }
      }
      value->set(7, cpuUsage, 2);
      value->set(8, cpuCap, 2);
      value->set(9, memoryUsed);
      value->set(10, memoryCap);
      value->set(11, swapUsed);
   }
   return SYSINFO_RC_SUCCESS;
}

/**
 * Handler for Solaris.Zone.State(*)
 */
LONG H_ZoneState(const TCHAR *param, const TCHAR *arg, TCHAR *value, AbstractCommSession *session)
{
   char name[ZONENAME_MAX];
   if (!AgentGetParameterArgA(param, 1, name, sizeof(name)) || (name[0] == 0))
      return SYSINFO_RC_UNSUPPORTED;

   ObjectArray<ZoneInfo> zones(16, 16, Ownership::True);
   if (!ReadZones(&zones))
      return SYSINFO_RC_ERROR;
   ZoneInfo *zone = FindZone(&zones, name);
   if (zone == nullptr)
      return SYSINFO_RC_NO_SUCH_INSTANCE;
   ret_string(value, zone->state);
   return SYSINFO_RC_SUCCESS;
}

/**
 * Handler for Solaris.Zone.CPU.Usage(*), Solaris.Zone.CPU.Usage5(*), Solaris.Zone.CPU.Usage15(*), and Solaris.Zone.CPU.Cap(*)
 */
LONG H_ZoneCpu(const TCHAR *param, const TCHAR *arg, TCHAR *value, AbstractCommSession *session)
{
   char name[ZONENAME_MAX];
   zoneid_t id;
   LONG rc = GetZoneIdFromArgument(param, name, sizeof(name), &id);
   if (rc != SYSINFO_RC_SUCCESS)
      return rc;

   double result = 0;
   if (id != -1)
   {
      if (*arg == _T('C'))
      {
         result = GetZoneCpuCap(id);
      }
      else if (!GetZoneCpuUsage(name, *arg - _T('0'), &result))
      {
         result = 0;  // Zone has just booted and CPU time is not collected yet
      }
   }
   ret_double(value, result, 2);
   return SYSINFO_RC_SUCCESS;
}

/**
 * Handler for Solaris.Zone.Memory.* and Solaris.Zone.Swap.Used(*)
 */
LONG H_ZoneMemory(const TCHAR *param, const TCHAR *arg, TCHAR *value, AbstractCommSession *session)
{
   char name[ZONENAME_MAX];
   zoneid_t id;
   LONG rc = GetZoneIdFromArgument(param, name, sizeof(name), &id);
   if (rc != SYSINFO_RC_SUCCESS)
      return rc;

   if (id == -1)
   {
      if (*arg == _T('P'))
         ret_double(value, 0, 2);
      else
         ret_uint64(value, 0);
      return SYSINFO_RC_SUCCESS;
   }

   if (*arg == _T('C'))
   {
      ret_uint64(value, GetZoneMemoryCap(id));
      return SYSINFO_RC_SUCCESS;
   }

   std::map<zoneid_t, ZoneMemoryUsage> memoryUsage;
   if (!ReadZoneMemoryUsage(&memoryUsage))
      return SYSINFO_RC_ERROR;
   auto it = memoryUsage.find(id);
   ZoneMemoryUsage usage = (it != memoryUsage.end()) ? it->second : ZoneMemoryUsage { 0, 0 };

   switch(*arg)
   {
      case 'P':  // Percentage of memory cap, or of physical memory if zone has no memory cap
      {
         uint64_t total = GetZoneMemoryCap(id);
         if (total == 0)
            total = GetPhysicalMemorySize();
         ret_double(value, (total > 0) ? std::min(static_cast<double>(usage.rss) * 100.0 / static_cast<double>(total), 100.0) : 0, 2);
         break;
      }
      case 'S':
         ret_uint64(value, usage.swap);
         break;
      case 'U':
         ret_uint64(value, usage.rss);
         break;
      default:
         return SYSINFO_RC_UNSUPPORTED;
   }
   return SYSINFO_RC_SUCCESS;
}
